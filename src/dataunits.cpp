// unitron data extract: a game's data tables as editable C++ (docs/data.md), from the user's ROM
// and a data manifest (made once from a disassembly by the project's own generator).
//
//   unitron data extract --rom ROM --manifest M --out DIR [--namespace NS] [--unit-macro NAME] [--no-unit-file] [--force] [--only PATH...]
//
// The manifest holds the structure of every data unit (address, size, records, fields, text spans,
// label references, comments) and no ROM bytes. This reads each unit's bytes from the ROM and
// prints them in that structure, as C++ calls of the project's data writer. It writes only the
// files that are missing, so hand edits are never overwritten (labels.hpp, charmap.hpp and
// macros.hpp are derived from the manifest and are rewritten when they no longer match it):
// --force rewrites every file, and --only rewrites the files or folders given (relative to --out).
#include "dataunits.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include "hash.hpp"
#include "util.hpp"

namespace fs = std::filesystem;
using Json = nlohmann::json;

namespace unitron::data {
namespace {

using u32 = uint32_t;
using u8 = uint8_t;

std::string NS = "data";               // --namespace: the generated code's namespace
std::string UNIT_MACRO = "DATA_UNIT";  // --unit-macro: registers one unit
bool UNIT_FILE = true;                 // --no-unit-file: omit the "file" argument

const Json* F(const Json& o, const char* key) {
    if (!o.is_object()) return nullptr;
    auto it = o.find(key);
    return it == o.end() ? nullptr : &*it;
}

u32 U(const Json& v) {
    if (!v.is_number_integer() && !v.is_number_unsigned()) throw std::runtime_error("JSON: not a whole number: " + v.dump());
    int64_t x = v.get<int64_t>();
    if (x < 0 || x > 0xFFFFFFFFLL) throw std::runtime_error("JSON: not a u32: " + v.dump());
    return u32(x);
}

[[noreturn]] void fail(const std::string& what) { throw std::runtime_error(what); }

std::string hex(u32 v, int digits = 0) {
    char b[16];
    std::snprintf(b, sizeof b, "%0*X", digits, unsigned(v));
    return b;
}

// ------------------------------------------------------------------ names (C++ identifiers)

const std::set<std::string> kCppKeywords = {
    "new", "delete", "class", "default", "case", "char", "int", "long", "short", "float", "double", "do",
    "if", "else", "for", "while", "switch", "return", "this", "true", "false", "union", "struct", "enum",
    "auto", "const", "static", "register", "signed", "unsigned", "void", "volatile", "goto", "break",
    "continue", "operator", "template", "typename", "public", "private", "protected", "friend", "virtual",
    "inline", "and", "or", "not", "xor", "bool", "try", "catch", "throw", "export", "extern", "sizeof"};

bool word_char(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

std::string ident(const std::string& name) {
    std::string s = name;
    for (char& c : s)
        if (!word_char(c)) c = '_';
    return kCppKeywords.count(s) ? s + "_" : s;
}

std::string camel(const std::string& s) {
    std::string out, part;
    auto flush = [&] {
        if (!part.empty()) {
            if (part[0] >= 'a' && part[0] <= 'z') part[0] = char(part[0] - 'a' + 'A');
            out += part;
        }
        part.clear();
    };
    for (char c : s) {
        if (word_char(c) && c != '_') part += c;
        else flush();
    }
    flush();
    return out;
}

// a C++ string literal: \ and " escaped, ?? kept from being a trigraph
std::string cpp_string(const std::string& s) {
    std::string out = "\"";
    for (size_t i = 0; i < s.size(); i++) {
        char c = s[i];
        if (c == '\\' || c == '"') out += '\\', out += c;
        else if (c == '?' && i > 0 && s[i - 1] == '?') out += "\\?";
        else out += c;
    }
    return out + "\"";
}

// ------------------------------------------------------------------ the manifest

const std::string& str_or(const Json& o, const char* key, const std::string& dflt) {
    const Json* v = F(o, key);
    return v && v->is_string() ? v->get_ref<const std::string&>() : dflt;
}
u32 u_or(const Json& o, const char* key, u32 dflt) {
    const Json* v = F(o, key);
    return v ? U(*v) : dflt;
}
bool flag(const Json& o, const char* key) {
    const Json* v = F(o, key);
    return v && v->is_boolean() && v->get<bool>();
}
const std::string kEmpty;

struct Macro {
    std::vector<std::string> params;
    struct Part {
        std::string param;   // empty: a fixed value
        u32 width;
        u32 value;           // the fixed value (checked against the ROM)
    };
    std::vector<Part> body;   // in ROM order
    std::string call;         // the program's function to print (none: the generated one, the macro's name)
};

struct Context {
    std::vector<u8> rom;
    u32 base = 0;
    std::map<u8, std::string> decode;              // charmap: code -> key
    std::map<std::string, std::map<u8, std::string>> named;   // charmaps: name -> code -> key
    std::map<std::string, int> command_codes;      // text command -> code (-1: none)
    std::map<std::string, Macro> macros;
    std::map<std::string, u32> symbols;
};

// ------------------------------------------------------------------ reading the ROM

struct Reader {
    const Context& ctx;
    u32 addr;
    u32 end;
    u32 take(u32 width) {
        if (addr + width > end) fail("unit read past its end at 0x" + hex(addr, 6));
        u32 v = 0;
        for (u32 i = 0; i < width; i++) v |= u32(ctx.rom[addr - ctx.base + i]) << (8 * i);
        addr += width;
        return v;
    }
};

// k:EXPR: a constant's name, or an expression of constants and numbers (BS_PROGRAM+3,
// UNIT_A|FLAG_B): every name gets k::, numbers and operators stay as they are
std::string constant_expr(const std::string& e) {
    std::string out;
    for (size_t i = 0; i < e.size();) {
        char c = e[i];
        if (word_char(c)) {
            size_t j = i;
            while (j < e.size() && word_char(e[j])) j++;
            std::string w = e.substr(i, j - i);
            out += (c >= '0' && c <= '9') ? w : "k::" + w;
            i = j;
        } else if (c == ' ') {
            i++;
        } else if (c == '(' || c == ')') {
            out += c;
            i++;
        } else {   // an operator (<<, >>, +, ...): spaced when binary
            size_t j = i;
            while (j < e.size() && !word_char(e[j]) && e[j] != ' ' && e[j] != '(' && e[j] != ')') j++;
            std::string op = e.substr(i, j - i);
            bool binary = !out.empty() && (word_char(out.back()) || out.back() == ')');
            out += binary ? " " + op + " " : op;
            i = j;
        }
    }
    return out;
}

// a label expression of at:/label: (NAME, NAME-NAME, either + or - a number): its labels and number
struct LabelExpr {
    std::string plus, minus;
    long long add = 0;
};
LabelExpr parse_label_expr(const std::string& e) {
    LabelExpr x;
    size_t i = 0;
    auto name = [&]() {
        size_t j = i;
        while (j < e.size() && (word_char(e[j]) || e[j] == '.')) j++;
        std::string n = e.substr(i, j - i);
        i = j;
        return n;
    };
    x.plus = name();
    if (x.plus.empty() || (x.plus[0] >= '0' && x.plus[0] <= '9')) fail("label expression " + e + ": it starts with a label");
    while (i < e.size()) {
        char sign = e[i++];
        if (sign != '+' && sign != '-') fail("label expression " + e + ": + or - expected");
        if (i < e.size() && e[i] >= '0' && e[i] <= '9') {
            size_t used = 0;
            long long v = std::stoll(e.substr(i), &used, 0);
            x.add += sign == '-' ? -v : v;
            i += used;
        } else if (sign == '-' && x.minus.empty() && x.add == 0) {
            x.minus = name();
            if (x.minus.empty()) fail("label expression " + e + ": a label expected after -");
        } else {
            fail("label expression " + e + ": only LABEL, LABEL-LABEL and a number added are allowed");
        }
    }
    return x;
}

// the value of a label expression from the manifest's symbols, checked against the ROM's raw value
void check_label_expr(const Context& ctx, const std::string& f, const LabelExpr& x, u32 raw, u32 width) {
    auto sym = [&](const std::string& n) -> long long {
        auto it = ctx.symbols.find(n);
        if (it == ctx.symbols.end()) fail("format " + f + ": unknown symbol " + n);
        return it->second;
    };
    long long v = sym(x.plus) - (x.minus.empty() ? 0 : sym(x.minus)) + x.add;
    unsigned long long mask = width >= 4 ? 0xFFFFFFFFull : (1ull << (8 * width)) - 1;
    if ((static_cast<unsigned long long>(v) & mask) != raw)
        fail("format " + f + ": the labels give 0x" + hex(u32(v)) + ", the ROM has 0x" + hex(raw));
}

std::string quoted_at(const std::string& n) { return "at(\"" + n + "\")"; }

// a value in a manifest format (docs/data.md, "Value formats"), from the ROM's raw value
std::string print_value(const Context& ctx, const std::string& f, u32 raw, u32 width) {
    long long sgn = raw;
    if (raw >> (8 * width - 1)) sgn = (long long)raw - (1LL << (8 * width));
    auto rest = [&](size_t n) { return f.substr(n); };
    if (f == "bcd") {
        std::string h = hex(raw);
        for (char c : h)
            if (c < '0' || c > '9') fail("not BCD: 0x" + h);
        return std::to_string(std::stoull(h));
    }
    if (f == "d") return std::to_string(raw);
    if (f == "sd") return std::to_string(sgn);
    if (f == "sdc") return std::to_string(sgn) + " /* " + std::to_string(sgn) + " */";
    if (f.rfind("k:", 0) == 0) return constant_expr(rest(2));
    if (f.rfind("cpp:", 0) == 0) return rest(4);
    if (f.rfind("at:", 0) == 0) {   // a label's address or a difference of two: a fixup in the writer
        LabelExpr x = parse_label_expr(rest(3));
        check_label_expr(ctx, f, x, raw, width);
        std::string out = quoted_at(x.plus);
        if (!x.minus.empty()) out += " - " + quoted_at(x.minus);
        if (x.add) out += (x.add < 0 ? " - " : " + ") + std::to_string(x.add < 0 ? -x.add : x.add);
        return out;
    }
    if (f.rfind("label:", 0) == 0) {   // a label operand of a call: the function computes the value
        LabelExpr x = parse_label_expr(rest(6));
        if (x.add) fail("format " + f + ": label: takes LABEL or LABEL-BASE");
        check_label_expr(ctx, f, x, raw, width);
        return cpp_string(x.plus);
    }
    if (f.rfind("ref:", 0) == 0) {
        std::string lab = rest(4);
        size_t p = lab.find_first_of("+-");
        if (p == std::string::npos) return "ref(lbl::" + ident(lab) + ")";
        return "ref(lbl::" + ident(lab.substr(0, p)) + ", " + std::to_string(std::stoll(lab.substr(p))) + ")";
    }
    if (f.rfind("c:", 0) == 0) return "0x" + hex(raw) + " /* " + rest(2) + " */";
    if (f.rfind("nc:", 0) == 0) return std::to_string(sgn) + " /* " + rest(3) + " */";
    if (f.rfind("lo:", 0) == 0) {
        size_t a = f.find(':', 3), b = f.find(':', a + 1);
        auto it = ctx.symbols.find(f.substr(3, a - 3));
        if (it == ctx.symbols.end()) fail("format " + f + ": unknown symbol");
        return "0x" + hex(u32((long long)it->second + std::stoll(f.substr(a + 1, b - a - 1)))) + " /* " +
               f.substr(b + 1) + " */";
    }
    if (f.rfind("hc", 0) == 0) return "0x" + hex(raw) + " /* " + hex(raw, std::stoi(rest(2))) + "h */";
    if (f[0] == 'd') {
        std::string s = std::to_string(raw);
        size_t n = std::stoul(rest(1));
        return std::string(s.size() < n ? n - s.size() : 0, '0') + s;
    }
    if (f[0] == 'x') return "0x" + hex(raw, std::stoi(rest(1)));
    fail("unknown format " + f);
}

std::string tail(const Json& it) {
    const std::string& c = str_or(it, "c", kEmpty);
    return c.empty() ? "" : "  // " + c;
}

// a named charmap's decoder (the manifest's charmaps), or the charmap's
const std::map<u8, std::string>& decoder(const Context& ctx, const std::string& name) {
    if (name.empty()) return ctx.decode;
    auto it = ctx.named.find(name);
    if (it == ctx.named.end()) fail("unknown charmap " + name);
    return it->second;
}

// `len` bytes as a string in a charmap ({XX}: a byte with no key)
std::string decode_text(const std::map<u8, std::string>& dec, Reader& r, u32 len) {
    std::string s;
    for (; len; len--) {
        u8 c = u8(r.take(1));
        auto k = dec.find(c);
        s += k != dec.end() ? k->second : "{" + hex(c, 2) + "}";
    }
    return s;
}

// the first argument of a text call in a named charmap
std::string charmap_arg(const std::string& name) { return name.empty() ? "" : "charmap::" + ident(name) + ", "; }

std::vector<std::string> record_cpp(const Context& ctx, const Json& rec, Reader& r);

// C++ statements of a unit's items, reading their bytes; a `records` item puts its struct and rows
// in defs (before the unit)
std::vector<std::string> items_cpp(const Context& ctx, const Json& items, Reader& r, std::vector<std::string>& defs) {
    std::vector<std::string> out;
    u32 slot_width = 0, slot_pad = 0, start = r.addr;
    auto close = [&] {
        if (slot_width && r.addr > start) {
            u32 len = r.addr - start;
            if (len > slot_width) fail("slot string too long at 0x" + hex(r.addr, 6));
            for (u32 i = len; i < slot_width; i++)
                if (r.take(1) != slot_pad) fail("slot padding differs at 0x" + hex(r.addr - 1, 6));
        }
        start = r.addr;
    };
    for (const Json& it : items) {
        const std::string& t = it.at("t").get_ref<const std::string&>();
        if (t == "label") {
            close();
            out.push_back("w.label(\"" + it.at("name").get_ref<const std::string&>() + "\");");
        } else if (t == "comment") {
            out.push_back("//" + it.at("c").get_ref<const std::string&>());
        } else if (t == "slot") {
            close();
            slot_width = U(it.at("width"));
            slot_pad = U(it.at("pad"));
            start = r.addr;
            out.push_back((slot_width ? "w.slot(" + std::to_string(slot_width) + ", 0x" + hex(slot_pad, 2) + ");"
                                      : std::string("w.slot(0, 0);")) +
                          tail(it));
        } else if (t == "text") {
            const std::string& kind = it.at("kind").get_ref<const std::string&>();
            if (kind == "text") close();
            auto cmd = ctx.command_codes.find(kind);
            if (cmd == ctx.command_codes.end()) fail("unknown text command " + kind);
            if (cmd->second >= 0 && r.take(1) != u32(cmd->second)) fail("text command byte differs");
            const std::string& cm = str_or(it, "charmap", kEmpty);
            if (!F(it, "len")) {
                out.push_back("w." + kind + "(" + (cm.empty() ? "" : "charmap::" + ident(cm)) + ");" + tail(it));
                continue;
            }
            std::string s = decode_text(decoder(ctx, cm), r, U(it.at("len")));
            out.push_back("w." + kind + "(" + charmap_arg(cm) + cpp_string(s) + ");" + tail(it));
        } else if (t == "records") {
            close();
            std::vector<std::string> d = record_cpp(ctx, it, r);
            defs.insert(defs.end(), d.begin(), d.end());
            out.push_back("w.rows(" + it.at("array").get_ref<const std::string&>() + ");" + tail(it));
        } else if (t == "stmt") {
            const std::string& op = it.at("op").get_ref<const std::string&>();
            const auto& v = it.at("v");
            std::string args;
            auto add = [&](const std::string& a) { args += (args.empty() ? "" : ", ") + a; };
            if (op == "db" || op == "dw" || op == "dd" || op == "dl") {
                u32 w = op == "db" ? 1 : op == "dw" ? 2 : 4;
                for (const Json& f : v) add(print_value(ctx, f.get_ref<const std::string&>(), r.take(w), w));
                out.push_back("w." + op + "(" + args + ");" + tail(it));
            } else if (op == "dfb" || op == "dfw") {
                u32 w = op == "dfb" ? 1 : 2, count = U(it.at("count"));
                u32 first = r.take(w);
                for (u32 i = 1; i < count; i++)
                    if (r.take(w) != first) fail("fill differs at 0x" + hex(r.addr - w, 6));
                out.push_back("w." + op + "(" + std::to_string(count) + ", " + print_value(ctx, v[0].get_ref<const std::string&>(), first, w) +
                              ");" + tail(it));
            } else {
                auto m = ctx.macros.find(op);
                if (m == ctx.macros.end()) fail("unknown statement " + op);
                std::map<std::string, std::pair<u32, u32>> got;   // param -> raw, width
                for (const auto& part : m->second.body) {
                    u32 raw = r.take(part.width);
                    if (part.param.empty()) {
                        if (raw != part.value)
                            fail(op + ": fixed value 0x" + hex(part.value) + " differs from the ROM's 0x" + hex(raw) + " at 0x" +
                                 hex(r.addr - part.width, 6));
                    } else {
                        got[part.param] = {raw, part.width};
                    }
                }
                if (v.size() != m->second.params.size()) fail(op + ": " + std::to_string(v.size()) + " formats for " +
                                                               std::to_string(m->second.params.size()) + " parameters");
                for (size_t i = 0; i < m->second.params.size(); i++) {
                    auto [raw, w] = got.at(m->second.params[i]);
                    add(print_value(ctx, v.at(i).get_ref<const std::string&>(), raw, w));
                }
                const std::string& fn = m->second.call.empty() ? op : m->second.call;
                out.push_back(fn + "(w" + (args.empty() ? "" : ", " + args) + ");" + tail(it));
            }
        } else {
            fail("unknown item " + t);
        }
    }
    close();
    return out;
}

// a record table's struct and rows
std::vector<std::string> record_cpp(const Context& ctx, const Json& rec, Reader& r) {
    std::vector<std::string> d;
    const std::string& sname = rec.at("struct").get_ref<const std::string&>();
    const Json* macro = F(rec, "macro");
    std::string what = macro && macro->is_string() ? macro->get_ref<const std::string&>() + " record" : "record";
    u32 size = U(rec.at("size"));
    d.push_back("// one " + what + ": " + std::to_string(size) + " bytes");
    d.push_back("struct " + sname + " {");
    const auto& fields = rec.at("fields");
    for (const Json& f : fields) {
        u32 w = U(f.at("width")), n = u_or(f, "count", 1);
        bool bcd = flag(f, "bcd");
        if (F(f, "text")) {
            d.push_back("    const char* " + ident(f.at("name").get_ref<const std::string&>()) + ";  // text in " +
                        std::to_string(w) + " bytes, padded with 0x" + hex(u_or(f, "pad", 0), 2));
            continue;
        }
        std::string t = bcd ? "u32" : std::string(flag(f, "signed") ? "s" : "u") + std::to_string(8 * w);
        std::string id = ident(f.at("name").get_ref<const std::string&>());
        if (n > 1) d.push_back("    std::array<" + t + ", " + std::to_string(n) + "> " + id + ";");
        else
            d.push_back("    " + t + " " + id + ";" +
                        (bcd ? "  // BCD in the ROM (" + std::to_string(w) + " bytes); write the plain number" : ""));
    }
    d.push_back("    constexpr void put(Writer& out) const {");
    for (const Json& f : fields) {
        u32 w = U(f.at("width")), n = u_or(f, "count", 1);
        std::string call = flag(f, "bcd") ? "bcd(" + std::to_string(w) + ", " : w == 1 ? "b(" : w == 2 ? "w(" : "l(";
        std::string id = ident(f.at("name").get_ref<const std::string&>());
        if (const Json* cm = F(f, "text")) {
            d.push_back("        out.slot(" + std::to_string(w) + ", 0x" + hex(u_or(f, "pad", 0), 2) + ");");
            d.push_back("        out.text(" + charmap_arg(cm->get<std::string>()) + id + ");");
            d.push_back("        out.slot(0, 0);");
            continue;
        }
        d.push_back(n > 1 ? "        for (auto v : " + id + ") out." + call + "v);" : "        out." + call + id + ");");
    }
    d.insert(d.end(), {"    }", "};", ""});
    d.push_back("constexpr " + sname + " " + rec.at("array").get_ref<const std::string&>() + "[] = {");
    for (const Json& row : rec.at("rows")) {
        std::string parts;
        auto add = [&](const std::string& a) { parts += (parts.empty() ? "" : ", ") + a; };
        if (flag(row, "fill")) {
            u32 v = r.take(1);
            for (u32 i = 1; i < size; i++)
                if (r.take(1) != v) fail("fill row differs");
            for (const Json& f : fields) {
                u32 w = U(f.at("width")), n = u_or(f, "count", 1), x = 0;
                for (u32 i = 0; i < w; i++) x |= v << (8 * i);
                std::string s = "0x" + hex(x), all;
                for (u32 i = 0; i < n; i++) all += (i ? ", " : "") + s;
                add("." + ident(f.at("name").get_ref<const std::string&>()) + " = " + (n > 1 ? "{" + all + "}" : all));
            }
        } else {
            const auto& vals = row.at("v");
            for (size_t fi = 0; fi < fields.size(); fi++) {
                const Json& f = fields[fi];
                u32 w = U(f.at("width"));
                if (const Json* cm = F(f, "text")) {   // the string up to the first pad byte; the rest pad
                    u32 pad = u_or(f, "pad", 0), len = 0;
                    while (len < w && ctx.rom[r.addr + len - ctx.base] != pad) len++;
                    std::string s = decode_text(decoder(ctx, cm->get<std::string>()), r, len);
                    for (u32 i = len; i < w; i++)
                        if (r.take(1) != pad) fail("text field padding differs at 0x" + hex(r.addr - 1, 6));
                    add("." + ident(f.at("name").get_ref<const std::string&>()) + " = " + cpp_string(s));
                    continue;
                }
                std::string all;
                for (const Json& fmt : vals.at(fi))
                    all += (all.empty() ? "" : ", ") + print_value(ctx, fmt.get_ref<const std::string&>(), r.take(w), w);
                add("." + ident(f.at("name").get_ref<const std::string&>()) + " = " + (u_or(f, "count", 1) > 1 ? "{" + all + "}" : all));
            }
        }
        d.push_back("    {" + parts + "}," + tail(row));
    }
    d.insert(d.end(), {"};", ""});
    return d;
}

std::string source_short(const std::string& rel) {
    return rel.rfind("src/data/", 0) == 0 ? rel.substr(9) : rel.substr(4);
}

std::vector<std::string> reg(const Json& u, const std::string& shortname, const std::vector<std::string>& body) {
    std::vector<std::string> out;
    out.push_back(UNIT_MACRO + "(" + u.at("var").get_ref<const std::string&>() + (UNIT_FILE ? ", \"" + shortname + "\"" : std::string()) + ", 0x" + hex(U(u.at("address")), 6) +
                  ", " + std::to_string(U(u.at("size"))) + ", [](Writer& w) {");
    for (const Json& l : u.at("start_labels")) out.push_back("    w.label(\"" + l.get_ref<const std::string&>() + "\");");
    for (const std::string& b : body) out.push_back(b.empty() ? "" : "    " + b);
    out.insert(out.end(), {"});", ""});
    return out;
}

Reader reader_for(const Context& ctx, const Json& u) {
    u32 a = U(u.at("address")), n = U(u.at("size"));
    if (a < ctx.base || a + n > ctx.base + ctx.rom.size()) fail("unit " + u.at("name").get_ref<const std::string&>() + " is outside the ROM");
    return Reader{ctx, a, a + n};
}

void check_end(const Reader& r, const Json& u) {
    if (r.addr != r.end)
        fail("unit " + u.at("name").get_ref<const std::string&>() + ": the manifest covers " + std::to_string(r.addr - (r.end - U(u.at("size")))) +
             " of its " + std::to_string(U(u.at("size"))) + " bytes");
}

// one data file
std::string file_cpp(const Context& ctx, const Json& f, const std::vector<const Json*>& units) {
    const std::string& rel = f.at("source").get_ref<const std::string&>();
    std::string shortname = source_short(rel);
    std::vector<std::string> defs, regs;
    auto add_reg = [&](const Json& u, const std::vector<std::string>& body) {
        auto r = reg(u, shortname, body);
        regs.insert(regs.end(), r.begin(), r.end());
    };
    if (const Json* rec = F(f, "record")) {
        Reader r = reader_for(ctx, *units.at(0));
        defs = record_cpp(ctx, *rec, r);
        check_end(r, *units[0]);
        for (const Json* u : units) add_reg(*u, {"w.rows(" + rec->at("array").get_ref<const std::string&>() + ");"});
    } else if (const Json* sh = F(f, "shared")) {
        Reader r = reader_for(ctx, *units.at(0));
        const std::string& fn = sh->at("function").get_ref<const std::string&>();
        std::vector<std::string> body = items_cpp(ctx, sh->at("items"), r, defs);
        defs.push_back("constexpr void " + fn + "(Writer& w) {");
        for (const std::string& s : body) defs.push_back("    " + s);
        check_end(r, *units[0]);
        defs.insert(defs.end(), {"}", ""});
        for (const Json* u : units) add_reg(*u, {fn + "(w);"});
    } else {
        for (const Json* u : units) {
            Reader r = reader_for(ctx, *u);
            add_reg(*u, items_cpp(ctx, u->at("items"), r, defs));
            check_end(r, *u);
        }
    }
    std::ostringstream o;
    o << "// Game data extracted from the ROM by unitron data extract (layout from the disassembly's\n"
      << "// " << rel << "). Edit freely: it is rewritten only by data extract --only or --force.\n"
      << "// Each " << UNIT_MACRO << " is one named table: its bytes are built at\n"
      << "// compile time, and the program places it at its default address (the original ROM's)\n"
      << "// at load. Addresses of other tables are written as ref(lbl::Label), never as numbers.\n";
    const auto& hdr = f.at("header");
    if (!hdr.empty()) {
        o << "//\n";
        for (const Json& h : hdr) o << "//" << h.get_ref<const std::string&>() << "\n";
    }
    o << "#include \"data/encode.hpp\"\n\nnamespace " << NS << " {\nnamespace {\n\n";
    for (const auto& l : defs) o << l << "\n";
    for (const auto& l : regs) o << l << "\n";
    o << "}  // namespace\n}  // namespace " << NS << "\n";
    return o.str();
}

// ------------------------------------------------------------------ headers (no ROM bytes needed)

std::string labels_hpp(const Json& m) {
    std::ostringstream o;
    o << "// data/labels.hpp: the ROM labels of the data tables, at their default addresses (the\n"
         "// original ROM's layout), generated by unitron data extract. A data table names another\n"
         "// table's address as ref(lbl::Label) or ref(lbl::Label, offset), never as a number; the\n"
         "// planned layout linker will generate this file from the layout it chooses.\n"
         "#pragma once\n#include \"core/types.hpp\"\n\nnamespace " << NS << "::lbl {\n\n";
    std::vector<std::string> defined;
    for (const Json& s : m.at("symbols")) {
        o << "inline constexpr u32 " << ident(s.at("name").get_ref<const std::string&>()) << " = 0x" << hex(U(s.at("address")), 6) << ";\n";
        if (flag(s, "defined")) defined.push_back(s.at("name").get_ref<const std::string&>());
    }
    std::sort(defined.begin(), defined.end());
    o << "\n// every label a unit defines (w.label), by name: where the code expects it\n"
         "struct Default {\n    const char* name;\n    u32 addr;\n};\ninline constexpr Default kDefaults[] = {\n";
    for (const auto& n : defined) o << "    {\"" << n << "\", " << ident(n) << "},\n";
    o << "};\n";
    // the labels no unit defines (code, and others that stay where they are), for label expressions
    // (at("A") - at("B")) of the writer: sorted by name (bytes), so it can search them
    std::vector<std::string> fixed;
    for (const Json& s : m.at("symbols"))
        if (!flag(s, "defined")) fixed.push_back(s.at("name").get_ref<const std::string&>());
    std::sort(fixed.begin(), fixed.end());
    if (!fixed.empty()) {
        o << "\n// the labels no unit defines (code, ...): they do not move; by name (byte order), for at(\"Label\")\n"
             "inline constexpr Default kFixed[] = {\n";
        for (const auto& n : fixed) o << "    {\"" << n << "\", " << ident(n) << "},\n";
        o << "};\n";
    }
    o << "\n}  // namespace " << NS << "::lbl\n";
    return o.str();
}

// a charmap's kEntries and kAscii tables
void charmap_tables(std::ostringstream& o, const Json& cm, bool comments) {
    std::vector<std::pair<std::string, u32>> chars;
    for (const Json& c : cm.at("chars")) chars.push_back({c.at("key").get_ref<const std::string&>(), U(c.at("code"))});
    auto sorted = chars;
    // longest UTF-8 first, then by code point (byte order of UTF-8 is code point order)
    std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) {
        if (a.first.size() != b.first.size()) return a.first.size() > b.first.size();
        return a.first < b.first;
    });
    o << (comments ? "// longest keys first, so <NUM10> wins over <NUM1>\n" : "") << "inline constexpr Entry kEntries[] = {\n";
    for (const auto& [k, c] : sorted) o << "    {" << cpp_string(k) << ", 0x" << hex(c, 2) << "},\n";
    o << "};\n" << (comments ? "\n// one-character ASCII keys, by character (-1: none)\n" : "") << "inline constexpr int kAscii[128] = {\n";
    int lut[128];
    std::fill(std::begin(lut), std::end(lut), -1);
    for (const auto& [k, c] : chars)
        if (k.size() == 1 && u8(k[0]) < 0x80 && lut[u8(k[0])] < 0) lut[u8(k[0])] = int(c);
    for (int i = 0; i < 128; i += 16) {
        o << "    ";
        for (int j = 0; j < 16; j++) o << lut[i + j] << (j < 15 ? ", " : ",\n");
    }
    o << "};\n";
}

std::string charmap_hpp(const Json& m) {
    const Json& cm = m.at("charmap");
    std::ostringstream o;
    o << "// data/charmap.hpp: the game's character map (the manifest's charmap), generated by\n"
         "// unitron data extract. Text in the data files is written in these characters;\n"
         "// {XX} is a raw byte, and <NAME> spells a control code.\n"
         "#pragma once\n#include \"core/types.hpp\"\n\nnamespace " << NS << "::charmap {\n\n"
         "struct Entry {\n    const char* key;   // UTF-8\n    u8 code;\n};\n\n";
    charmap_tables(o, cm, true);
    o << "\n";
    for (const Json& c : cm.at("commands")) {
        const Json& code = c.at("code");
        if (code.is_number())
            o << "inline constexpr u8 k" << camel(c.at("name").get_ref<const std::string&>()) << " = 0x" << hex(U(code), 2) << ";\n";
    }
    // the named charmaps: text written as w.text(charmap::NAME, "...")
    if (const Json* named = F(m, "charmaps"); named && !named->empty()) {
        o << "\n// a character map as a value: the charmap above (kDefault) or a named one, for text\n"
             "// written in it (w.text(charmap::NAME, \"...\"))\n"
             "struct Charset {\n    const Entry* entries;   // longest keys first\n    int count;\n    const int* ascii;\n};\n"
             "inline constexpr Charset kDefault{kEntries, int(sizeof kEntries / sizeof kEntries[0]), kAscii};\n";
        for (const auto& [name, c] : named->items()) {
            o << "\n";
            if (const Json* src = F(c, "source")) o << "// " << src->get<std::string>() << "\n";
            o << "namespace detail_" << ident(name) << " {\n";
            charmap_tables(o, c, false);
            o << "}  // namespace detail_" << ident(name) << "\ninline constexpr Charset " << ident(name) << "{detail_" << ident(name)
              << "::kEntries, int(sizeof detail_" << ident(name) << "::kEntries / sizeof detail_" << ident(name)
              << "::kEntries[0]), detail_" << ident(name) << "::kAscii};\n";
        }
    }
    o << "\n}  // namespace " << NS << "::charmap\n";
    return o.str();
}

std::string macros_hpp(const Json& m) {
    std::ostringstream o;
    o << "// data/macros.hpp: the record macros of the disassembly (the manifest's macros), as\n"
         "// writer calls, generated by unitron data extract. Fields in ROM order.\n"
         "#pragma once\n#include \"data/writer.hpp\"\n\nnamespace " << NS << " {\n\n";
    for (const Json& mac : m.at("macros")) {
        if (F(mac, "call")) continue;   // the program's own function
        u32 size = 0;
        for (const Json& b : mac.at("body")) size += U(b.at("width"));
        std::string args;
        for (const Json& p : mac.at("params")) args += ", " + std::string("long long ") + p.get_ref<const std::string&>();
        const std::string& n = mac.at("name").get_ref<const std::string&>();
        o << "// " << n << ": " << size << " bytes\n";
        o << "constexpr void " << n << "(Writer& out" << args << ") {\n";
        for (const Json& b : mac.at("body")) {
            u32 w = U(b.at("width"));
            o << "    out." << (w == 1 ? "db" : w == 2 ? "dw" : "dd") << "("
              << (F(b, "param") ? b.at("param").get<std::string>() : "0x" + hex(U(b.at("value")))) << ");\n";
        }
        o << "}\n\n";
    }
    o << "}  // namespace " << NS << "\n";
    return o.str();
}

// ------------------------------------------------------------------ main

std::string read_file(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    if (!in) fail("cannot read " + p.string());
    std::ostringstream s;
    s << in.rdbuf();
    return s.str();
}

void write_file(const fs::path& p, const std::string& text) {
    fs::create_directories(p.parent_path());
    std::ofstream out(p, std::ios::binary);
    out << text;
    if (!out) fail("cannot write " + p.string());
}

const char* const USAGE =
    "usage: unitron data extract --rom ROM --manifest M --out DIR [--namespace NS] [--unit-macro NAME] [--no-unit-file] [--force]\n"
    "                            [--only PATH...]\n"
    "(docs/data.md)\n";

int run(const std::vector<std::string>& argv) {
    if (argv.empty() || argv[0] == "-h" || argv[0] == "--help") {
        std::fputs(USAGE, argv.empty() ? stderr : stdout);
        return argv.empty() ? 2 : 0;
    }
    if (argv[0] != "extract") {
        std::fprintf(stderr, "%sunitron data: error: unknown command %s\n", USAGE, argv[0].c_str());
        return 2;
    }
    const size_t argc = argv.size();
    fs::path rom_path, manifest_path, out_dir;
    bool force = false;
    std::vector<std::string> only;
    for (size_t i = 1; i < argc; i++) {
        std::string a = argv[i];
        auto next = [&]() -> std::string {
            if (i + 1 >= argc) fail(a + " needs a value");
            return argv[++i];
        };
        if (a == "--rom") rom_path = next();
        else if (a == "--manifest") manifest_path = next();
        else if (a == "--out") out_dir = next();
        else if (a == "--namespace") NS = next();
        else if (a == "--unit-macro") UNIT_MACRO = next();
        else if (a == "--no-unit-file") UNIT_FILE = false;
        else if (a == "--force") force = true;
        else if (a == "--only") {
            while (i + 1 < argc && argv[i + 1].substr(0, 2) != "--") only.push_back(argv[++i]);
            if (only.empty()) fail("--only needs at least one path");
        } else {
            std::fprintf(stderr, "%sunitron data extract: error: unknown argument %s\n", USAGE, a.c_str());
            return 2;
        }
    }
    if (rom_path.empty() || manifest_path.empty() || out_dir.empty()) {
        std::fprintf(stderr, "%sunitron data extract: error: --rom, --manifest and --out are needed\n", USAGE);
        return 2;
    }
    // --only paths are relative to --out; src/data/x and x both work, and a folder takes its files
    std::string out_prefix = out_dir.lexically_normal().generic_string();
    if (!out_prefix.empty() && out_prefix.back() != '/') out_prefix += '/';
    for (auto& p : only) {
        p = fs::path(p).lexically_normal().generic_string();
        if (p.rfind(out_prefix, 0) == 0) p = p.substr(out_prefix.size());
    }
    auto selected = [&](const std::string& path) {
        for (const auto& p : only)
            if (path == p || (path.rfind(p, 0) == 0 && (p.back() == '/' || path[p.size()] == '/'))) return true;
        return false;
    };

    Json m;
    try {
        m = Json::parse(read_file(manifest_path));
    } catch (const Json::exception& e) {
        fail(manifest_path.string() + ": invalid JSON (" + e.what() + ")");
    }
    if (!ends_with(str_or(m, "format", kEmpty), "-data-manifest")) fail(manifest_path.string() + " is not a data manifest (its \"format\" must end in -data-manifest)");

    // what to write: the missing files, --force and --only
    std::vector<std::string> files;
    for (const Json& f : m.at("files")) files.push_back(f.at("path").get_ref<const std::string&>());
    const std::vector<std::string> headers = {"labels.hpp", "charmap.hpp", "macros.hpp"};
    auto wanted = [&](const std::string& path) {
        if (!only.empty()) return selected(path);
        return force || !fs::exists(out_dir / path);
    };
    // The three headers are derived from the manifest alone (nobody edits them), so a manifest that
    // gained a label or a table rewrites a stale copy: an old checkout then still compiles the new files.
    auto header_text = [&](const std::string& h) {
        return h == "labels.hpp" ? labels_hpp(m) : h == "charmap.hpp" ? charmap_hpp(m) : macros_hpp(m);
    };
    auto stale = [&](const std::string& h) {
        std::ifstream in(out_dir / h, std::ios::binary);
        if (!in) return true;
        const std::string have((std::istreambuf_iterator<char>(in)), {});
        return have != header_text(h);
    };
    std::vector<std::string> todo;
    for (const auto& h : headers)
        if (wanted(h) || (only.empty() && stale(h))) todo.push_back(h);
    for (const auto& f : files)
        if (wanted(f)) todo.push_back(f);
    if (!only.empty())
        for (const auto& p : only) {
            bool any = std::any_of(files.begin(), files.end(), [&](const std::string& f) {
                return f == p || (f.rfind(p, 0) == 0 && (p.back() == '/' || f[p.size()] == '/'));
            }) || std::find(headers.begin(), headers.end(), p) != headers.end();
            if (!any) fail("--only " + p + ": no such data file in the manifest");
        }
    if (todo.empty()) return 0;

    Context ctx;
    const Json& rom = m.at("rom");
    const std::string game = str_or(rom, "name", kEmpty).empty() ? std::string("the game's ROM") : str_or(rom, "name", kEmpty);
    ctx.base = U(rom.at("base"));
    {
        std::ifstream in(rom_path, std::ios::binary);
        if (!in)
            fail("cannot read the ROM " + rom_path.string() + ": put " + game + " there");
        ctx.rom.assign(std::istreambuf_iterator<char>(in), {});
    }
    std::string sha = sha1_hex(ctx.rom);
    if (sha != rom.at("sha1").get_ref<const std::string&>())
        fail(rom_path.string() + " has SHA-1 " + sha + ", not " + rom.at("sha1").get_ref<const std::string&>() + " (" + game + ")");
    for (const Json& c : m.at("charmap").at("chars")) ctx.decode[u8(U(c.at("code")))] = c.at("key").get_ref<const std::string&>();
    if (const Json* named = F(m, "charmaps"))
        for (const auto& [name, c] : named->items())
            for (const Json& ch : c.at("chars")) ctx.named[name][u8(U(ch.at("code")))] = ch.at("key").get_ref<const std::string&>();
    for (const Json& c : m.at("charmap").at("commands")) {
        const Json& code = c.at("code");
        ctx.command_codes[c.at("name").get_ref<const std::string&>()] = code.is_number() ? int(U(code)) : -1;
    }
    for (const Json& mac : m.at("macros")) {
        Macro x;
        for (const Json& p : mac.at("params")) x.params.push_back(p.get_ref<const std::string&>());
        for (const Json& b : mac.at("body")) {
            if (F(b, "param")) x.body.push_back({b.at("param").get<std::string>(), U(b.at("width")), 0});
            else x.body.push_back({"", U(b.at("width")), U(b.at("value"))});
        }
        x.call = str_or(mac, "call", kEmpty);
        ctx.macros[mac.at("name").get_ref<const std::string&>()] = x;
    }
    for (const char* key : {"symbols", "format_symbols"})
        if (const Json* s = F(m, key))
            for (const Json& e : *s) ctx.symbols[e.at("name").get_ref<const std::string&>()] = U(e.at("address"));

    std::map<std::string, std::vector<const Json*>> units_of;
    for (const Json& u : m.at("units")) units_of[u.at("file").get_ref<const std::string&>()].push_back(&u);
    std::set<std::string> todo_set(todo.begin(), todo.end());
    size_t n = 0;
    if (todo_set.count("labels.hpp")) write_file(out_dir / "labels.hpp", labels_hpp(m)), n++;
    if (todo_set.count("charmap.hpp")) write_file(out_dir / "charmap.hpp", charmap_hpp(m)), n++;
    if (todo_set.count("macros.hpp")) write_file(out_dir / "macros.hpp", macros_hpp(m)), n++;
    for (const Json& f : m.at("files")) {
        const std::string& path = f.at("path").get_ref<const std::string&>();
        if (!todo_set.count(path)) continue;
        try {
            write_file(out_dir / path, file_cpp(ctx, f, units_of[path]));
        } catch (const std::exception& e) {
            fail(path + ": " + e.what());
        }
        n++;
    }
    std::printf("data extract: wrote %zu of %zu files to %s\n", n, files.size() + headers.size(),
                out_dir.string().c_str());
    return 0;
}

}  // namespace

int cli(const std::vector<std::string>& args) {
    try {
        return run(args);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "unitron data: %s\n", e.what());
        return 1;
    }
}

}  // namespace unitron::data
