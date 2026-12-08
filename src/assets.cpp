#include "assets.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <set>
#include <sstream>

#include "hash.hpp"
#include "util.hpp"

namespace fs = std::filesystem;
using nlohmann::json;

namespace unitron::assets {

// ---------------------------------------------------------------- manifest

uint32_t number(const json& j, const std::string& what) {
    if (j.is_number_unsigned() || j.is_number_integer()) {
        int64_t v = j.get<int64_t>();
        if (v < 0 || v > 0xFFFFFFFFLL) throw Error(what + ": number out of range");
        return uint32_t(v);
    }
    if (!j.is_string()) throw Error(what + ": expected a number");
    const std::string s = j.get<std::string>();
    size_t used = 0;
    unsigned long long v = 0;
    try {
        v = std::stoull(s, &used, 0);
    } catch (const std::exception&) {
        used = 0;
    }
    if (s.empty() || used != s.size() || v > 0xFFFFFFFFULL) throw Error(what + ": bad number '" + s + "'");
    return uint32_t(v);
}

namespace {

std::string str_of(const json& o, const char* key, const std::string& what) {
    auto it = o.find(key);
    if (it == o.end()) throw Error(what + ": no \"" + key + "\"");
    if (!it->is_string()) throw Error(what + ": \"" + key + "\" is not a string");
    return it->get<std::string>();
}

std::string str_or(const json& o, const char* key) {
    auto it = o.find(key);
    return it != o.end() && it->is_string() ? it->get<std::string>() : "";
}

int int_of(const json& j, const std::string& what) { return int(number(j, what)); }

Layout read_layout(const json& l, const std::string& what) {
    Layout L;
    L.json = l;
    if (!l.is_object()) throw Error(what + ": layout is not an object");
    if (l.contains("pos")) {
        L.kind = "pos";
        L.width = int_of(l.at("width"), what + ": layout width");
        L.height = int_of(l.at("height"), what + ": layout height");
        for (const json& p : l.at("pos")) {
            if (!p.is_array() || p.size() != 2) throw Error(what + ": layout pos: expected [x, y] pairs");
            L.pos.push_back({p[0].get<int64_t>(), p[1].get<int64_t>()});
        }
    } else {
        // the map kind is the key that names an asset: {"map": "TitleMap"}, {"blockset": ...}
        for (auto it = l.begin(); it != l.end(); ++it)
            if (it->is_string()) {
                if (!L.kind.empty()) throw Error(what + ": layout names two maps (" + L.kind + ", " + it.key() + ")");
                L.kind = it.key();
                L.label = it->get<std::string>();
            }
        if (L.kind.empty()) throw Error(what + ": layout has neither pos nor a map");
        if (l.contains("width")) L.width = int_of(l.at("width"), what + ": layout width");
    }
    if (l.contains("tile_palettes"))
        for (const json& x : l.at("tile_palettes")) L.tile_palettes.push_back(x.get<int64_t>());
    return L;
}

}  // namespace

const Asset* Manifest::find(const std::string& name) const {
    auto it = by_name.find(name);
    return it == by_name.end() ? nullptr : &assets[it->second];
}

uint32_t Manifest::resolve(const std::string& ref) const {
    if (starts_with(ref, "0x") || starts_with(ref, "0X")) return number(json(ref), ref);
    std::string name = ref;
    uint32_t off = 0;
    if (size_t plus = ref.find('+'); plus != std::string::npos) {
        name = ref.substr(0, plus);
        off = number(json(ref.substr(plus + 1)), ref);
    }
    const Asset* a = find(name);
    if (!a) throw Error("manifest: no asset named " + name + " (in '" + ref + "')");
    return a->address + off;
}

Manifest parse_manifest(const std::string& text, const std::string& what) {
    json root;
    try {
        root = json::parse(text);
    } catch (const json::exception& e) {
        throw Error(what + ": invalid JSON (" + e.what() + ")");
    }
    Manifest m;
    try {
        if (auto r = root.find("rom"); r != root.end()) {
            m.rom_sha1 = str_or(*r, "sha1");
            m.rom_name = str_or(*r, "name");
            if (r->contains("base")) m.rom_base = number(r->at("base"), what + ": rom base");
            if (r->contains("size")) m.rom_size = number(r->at("size"), what + ": rom size");
        }
        auto in_rom = [&](uint32_t addr, uint32_t size) {
            if (addr < m.rom_base) return false;
            return !m.rom_size || (size <= m.rom_size && addr - m.rom_base <= m.rom_size - size);
        };
        for (const json& j : root.at("assets")) {
            Asset a;
            a.json = j;
            a.name = str_of(j, "name", what + ": an asset");
            std::string w = what + ": " + a.name;
            a.address = number(j.at("address"), w + ": address");
            a.size = number(j.at("size"), w + ": size");
            a.format = str_of(j, "format", w);
            a.path = str_or(j, "path");
            a.section = str_or(j, "section");
            a.source = str_or(j, "source");
            if (j.contains("aliases"))
                for (const json& x : j.at("aliases")) a.aliases.push_back(x.get<std::string>());
            if (j.contains("palette"))
                for (const json& x : j.at("palette")) {
                    PaletteRef r;
                    if (x.is_object()) {
                        r.kind = PaletteRef::Rgb;
                        for (const json& c : x.at("rgb")) r.rgb.push_back(c.get<std::string>());
                    } else if (x.get<std::string>() == "grey") {
                        r.kind = PaletteRef::Grey;
                    } else {
                        r.kind = PaletteRef::Rom;
                        r.ref = x.get<std::string>();
                    }
                    a.palette.push_back(r);
                }
            if (j.contains("width")) a.width = int_of(j.at("width"), w + ": width");
            if (j.contains("height")) a.height = int_of(j.at("height"), w + ": height");
            if (j.contains("layout")) a.layout = read_layout(j.at("layout"), w);
            if (j.contains("from"))
                for (const json& x : j.at("from")) a.from.push_back(x.get<std::string>());
            if (!in_rom(a.address, a.size)) throw Error(w + ": outside the ROM");
            m.assets.push_back(std::move(a));
        }
        if (root.contains("moved"))
            for (const json& j : root.at("moved")) {
                Moved x;
                x.name = str_of(j, "name", what + ": a moved entry");
                x.path = str_of(j, "path", what + ": " + x.name);
                x.to = str_or(j, "to");
                x.address = number(j.at("address"), what + ": " + x.name);
                x.size = number(j.at("size"), what + ": " + x.name);
                if (!in_rom(x.address, x.size)) throw Error(what + ": moved " + x.name + ": outside the ROM");
                m.moved.push_back(std::move(x));
            }
    } catch (const json::exception& e) {
        throw Error(what + ": " + e.what());
    }
    for (size_t i = 0; i < m.assets.size(); i++) {
        if (!m.by_name.emplace(m.assets[i].name, i).second) throw Error(what + ": asset " + m.assets[i].name + " twice");
        for (const std::string& al : m.assets[i].aliases) m.by_name.emplace(al, i);
    }
    return m;
}

Manifest load_manifest(const std::string& path) {
    Bytes b;
    if (!read_bytes_opt(path, b)) throw Error(path + ": cannot read the manifest");
    return parse_manifest(std::string(b.begin(), b.end()), path);
}

Bytes RomView::at(uint32_t addr, uint32_t len) const {
    if (addr < m.rom_base || uint64_t(addr - m.rom_base) + len > rom.size())
        throw Error("ROM read outside the image at 0x" + hexs(addr, 6));
    return Bytes(rom.begin() + long(addr - m.rom_base), rom.begin() + long(addr - m.rom_base + len));
}

// ---------------------------------------------------------------- helpers

namespace {

Rgb parse_rgb(const std::string& s) {
    bool ok = s.size() == 7 && s[0] == '#';
    for (size_t i = 1; ok && i < 7; i++) ok = std::isxdigit(static_cast<unsigned char>(s[i])) != 0;
    if (!ok) throw Error("bad colour '" + s + "' (expected #RRGGBB)");
    unsigned long v = std::stoul(s.substr(1), nullptr, 16);
    return {uint8_t(v >> 16), uint8_t(v >> 8), uint8_t(v)};
}

uint16_t u16_at(const Bytes& d, size_t o) { return uint16_t(d.at(o) | d.at(o + 1) << 8); }

}  // namespace

std::vector<Rgb> png_colors(const Asset& a, const RomView& rom) {
    std::vector<Rgb> out;
    for (const PaletteRef& r : a.palette) {
        if (r.kind == PaletteRef::Grey) {
            out.insert(out.end(), GREYS.begin(), GREYS.end());
        } else if (r.kind == PaletteRef::Rgb) {
            for (const std::string& c : r.rgb) out.push_back(parse_rgb(c));
        } else {
            Bytes w = rom.at(rom.m.resolve(r.ref), 8);
            for (size_t k = 0; k < 4; k++) out.push_back(color(u16_at(w, 2 * k)));
        }
    }
    if (out.empty()) out.assign(GREYS.begin(), GREYS.end());
    return out;
}

Bytes indexed_png(const Asset& a, const RomView& rom, uint32_t w, uint32_t h, const Bytes& pixels) {
    std::vector<Rgb> pal = png_colors(a, rom);
    unsigned maxv = 0;
    for (uint8_t v : pixels) maxv = std::max<unsigned>(maxv, v);
    while (pal.size() < maxv + 1) pal.push_back({0, 0, 0});
    if (pal.size() > 256) throw Error(a.name + ": more than 256 colours");
    return png_write_indexed(w, h, pixels, pal);
}

Bytes sheet_png(const Asset& a, const RomView& rom, const Bytes& data) {
    std::vector<Tile> tiles = tiles_to_indices(data);
    const int64_t n = int64_t(tiles.size());
    std::vector<std::pair<int64_t, int64_t>> pos;
    std::vector<int64_t> pal(size_t(n), 0);
    int64_t wt = 0, ht = 0;
    const Layout& L = a.layout;
    if (L.kind == "pos") {
        pos = L.pos;
        if (int64_t(pos.size()) != n)
            throw Error(a.name + ": the layout has " + dec(int64_t(pos.size())) + " tiles, the ROM " + dec(n));
        wt = L.width;
        ht = L.height;
    } else if (!L.kind.empty()) {
        const MapReader* reader = rom.reg.layout(L.kind);
        if (!reader) throw Error(a.name + ": unknown layout kind \"" + L.kind + "\"");
        const Asset* src = rom.m.find(L.label);
        if (!src) throw Error(a.name + ": layout: no asset " + L.label);
        TileMap tm;
        try {
            tm = (*reader)(a, *src, rom.of(*src));
        } catch (const std::out_of_range&) {
            throw Error(src->name + ": short tile map");
        }
        if (tm.w <= 0) throw Error(src->name + ": a tile map of width 0");
        unitron::Layout P = layout(n, tm.w, tm.h, tm.entries);
        pos = P.pos;
        if (a.palette.size() > 1) pal = P.pal;
        wt = tm.w;
        ht = P.rows;
    } else {
        wt = a.width ? a.width : std::max<int64_t>(1, std::min<int64_t>(16, n));   // 16 to a row
        ht = a.height ? a.height : std::max<int64_t>(1, (n + wt - 1) / wt);
        for (int64_t i = 0; i < n; i++) pos.push_back({i % wt, i / wt});
    }
    if (!L.tile_palettes.empty()) {
        if (int64_t(L.tile_palettes.size()) != n) throw Error(a.name + ": tile_palettes has " + dec(int64_t(L.tile_palettes.size())) + " entries, the sheet " + dec(n) + " tiles");
        pal = L.tile_palettes;
    }
    if (wt <= 0 || ht <= 0) throw Error(a.name + ": an empty sheet");
    const uint32_t W = uint32_t(wt * 8), H = uint32_t(ht * 8);
    Bytes px(size_t(W) * H, 0);
    for (size_t i = 0; i < size_t(n); i++)
        for (size_t k = 0; k < 64; k++) {
            int64_t x = pos[i].first * 8 + int64_t(k % 8), y = pos[i].second * 8 + int64_t(k / 8);
            if (x < 0 || y < 0 || x >= W || y >= H) throw Error(a.name + ": a tile outside the PNG");
            int64_t v = 4 * pal[i] + tiles[i][k];
            if (v > 255) throw Error(a.name + ": palette " + dec(pal[i]) + " is past 64 palettes");
            px[size_t(y) * W + size_t(x)] = uint8_t(v);
        }
    std::vector<Rgb> colors = png_colors(a, rom);
    unsigned maxv = 0;
    for (uint8_t v : px) maxv = std::max<unsigned>(maxv, v);
    while (colors.size() < maxv + 1) colors.push_back({0, 0, 0});
    std::vector<std::pair<std::string, std::string>> text;
    if (!L.kind.empty()) text.emplace_back(LAYOUT_KEY, layout_json(wt, ht, pos));
    return png_write_indexed(W, H, px, colors, text);
}

Bytes sheet_tiles(const Bytes& png, const std::string& what, int64_t count, bool trim) {
    try {
        PngImage head = png_read(png, false);
        bool laid_out = false;
        for (const PngText& t : head.text)
            if (t.before_idat && t.key == LAYOUT_KEY) laid_out = true;
        int64_t have = from_png_count(png, what, trim && !laid_out);
        if (count < 0) count = have;
        else if (count > have)
            throw Error(what + ": " + dec(have) + " tiles in the PNG" + (laid_out ? " (its layout chunk)" : "") + ", " +
                        dec(count) + " are needed");
        return from_png_bytes(png, what, count);
    } catch (const Error&) {
        throw;
    } catch (const std::exception& e) {
        std::string m = e.what();
        throw Error(m.find(what) == std::string::npos ? what + ": " + m : m);
    }
}

std::string pal_text(const Asset& a, const Bytes& d) {
    std::string s = "; " + a.name + ": " + dec(int64_t(d.size() / 8)) +
                    " palette(s) extracted from the ROM, one per line, 4 colours 0x0BGR (4 bits per channel)\n";
    char buf[16];
    for (size_t i = 0; i + 1 < d.size(); i += 2) {
        std::snprintf(buf, sizeof buf, "0x%03X", unsigned(d[i] | d[i + 1] << 8));
        s += buf;
        s += (i / 2) % 4 == 3 || i + 2 >= d.size() ? "\n" : ", ";
    }
    return s;
}

Bytes pal_parse(const std::string& text, const std::string& what) {
    Bytes out;
    std::istringstream in(text);
    std::string line;
    int ln = 0;
    while (std::getline(in, line)) {
        ln++;
        if (size_t c = line.find(';'); c != std::string::npos) line.resize(c);
        for (char& ch : line)
            if (ch == ',') ch = ' ';
        std::istringstream ws(line);
        for (std::string t; ws >> t;) {
            size_t used = 0;
            unsigned long v = 0;
            try {
                v = std::stoul(t, &used, 0);
            } catch (const std::exception&) {
                used = 0;
            }
            if (used != t.size() || v > 0xFFFF) throw Error(what + ":" + dec(ln) + ": bad colour '" + t + "'");
            out.push_back(uint8_t(v));
            out.push_back(uint8_t(v >> 8));
        }
    }
    return out;
}

unsigned color_word(const Rgb& c) {
    auto level = [](uint8_t v) { return unsigned((v + 8) / 17); };
    return level(c[0]) | level(c[1]) << 4 | level(c[2]) << 8;
}

void check_size(const Asset& a, const Bytes& out) {
    if (out.size() > a.size)
        throw Error(a.path + ": encodes to " + dec(int64_t(out.size())) + " bytes, but " + a.name + " has " +
                    dec(a.size) + " in the ROM's layout: it must fit the room it had there");
}

// ---------------------------------------------------------------- the registry

const Codec& Registry::get(const Asset& a) const {
    auto it = codecs_.find(a.format);
    if (it == codecs_.end()) throw Error(a.name + ": unknown format \"" + a.format + "\" (known: " + join(formats(), ", ") + ")");
    return it->second;
}

const MapReader* Registry::layout(const std::string& key) const {
    auto it = layouts_.find(key);
    return it == layouts_.end() ? nullptr : &it->second;
}

std::vector<std::string> Registry::inputs(const Asset& a) const {
    const Codec& c = get(a);
    return c.inputs ? c.inputs(a) : std::vector<std::string>{a.path};
}

Bytes Registry::encode(const Asset& a, const Manifest& m, const FileReader& read) const {
    return get(a).encode(a, m, read);   // its size is checked only where it must fit its slot (encode --out .bin)
}

std::vector<std::string> Registry::formats() const {
    std::vector<std::string> v;
    for (auto& kv : codecs_) v.push_back(kv.first);
    return v;
}

namespace {

// a tile map asset's "map_format": wh8 (width byte, height byte, entries; the default) or raw
// (entries only, "map_width" entries to a row), as unitron gfx --map-format
TileMap map_of(const Asset& map, const Bytes& d) {
    std::string fmt = map.json.value("map_format", std::string("wh8"));
    int64_t w = map.json.contains("map_width") ? number(map.json.at("map_width"), map.name + ": map_width") : 0;
    if (fmt != "wh8" && fmt != "raw") throw Error(map.name + ": map_format is wh8 or raw, not " + fmt);
    return read_map(d, fmt, w);
}

}  // namespace

Registry Registry::builtin() {
    Registry r;
    Codec bin;
    bin.decode = [](const Asset& a, const RomView& rom) { return rom.of(a); };
    bin.encode = [](const Asset& a, const Manifest&, const FileReader& read) { return read(a.path); };
    r.add("bin", bin);

    Codec map = bin;   // the bytes as they are, checked to be a whole map
    map.encode = [](const Asset& a, const Manifest&, const FileReader& read) {
        Bytes b = read(a.path);
        try {
            map_of(a, b);
        } catch (const std::out_of_range&) {
            throw Error(a.path + ": short tile map");
        }
        return b;
    };
    r.add("map", map);

    Codec pal;
    pal.decode = [](const Asset& a, const RomView& rom) {
        std::string t = pal_text(a, rom.of(a));
        return Bytes(t.begin(), t.end());
    };
    pal.encode = [](const Asset& a, const Manifest&, const FileReader& read) {
        Bytes b = read(a.path);
        return pal_parse(std::string(b.begin(), b.end()), a.path);
    };
    r.add("palette", pal);

    // 2bpp tiles filling the slot; "count16": true puts a little-endian u16 tile count first
    Codec tiles;
    tiles.decode = [](const Asset& a, const RomView& rom) {
        Bytes d = rom.of(a);
        if (a.json.value("count16", false)) {
            if (d.size() < 2) throw Error(a.name + ": no room for the count");
            size_t count = u16_at(d, 0);
            if (2 + 16 * count > d.size()) throw Error(a.name + ": count past the slot");
            return sheet_png(a, rom, Bytes(d.begin() + 2, d.begin() + long(2 + 16 * count)));
        }
        return sheet_png(a, rom, Bytes(d.begin(), d.begin() + long(d.size() / 16 * 16)));
    };
    tiles.encode = [](const Asset& a, const Manifest&, const FileReader& read) {
        bool c16 = a.json.value("count16", false);
        int64_t count = (int64_t(a.size) - (c16 ? 2 : 0)) / 16;
        Bytes t = sheet_tiles(read(a.path), a.path, count, false);
        Bytes out;
        if (c16) out = {uint8_t(count), uint8_t(count >> 8)};
        out.insert(out.end(), t.begin(), t.end());
        return out;
    };
    r.add("tiles", tiles);

    r.add_layout("map", [](const Asset&, const Asset& m, const Bytes& d) { return map_of(m, d); });
    return r;
}

// ---------------------------------------------------------------- the commands

namespace {

struct Args {
    std::string cmd, manifest, rom, root = ".", out, depfile, ns = "assets", include;
    bool force = false, root_given = false;
    std::vector<std::string> only;
};

std::string norm(const std::string& p) {
    std::string s = fs::path(p).lexically_normal().generic_string();
    if (starts_with(s, "./")) s = s.substr(2);
    while (!s.empty() && s.back() == '/') s.pop_back();
    return s;
}

std::string game(const Manifest& m) { return m.rom_name.empty() ? "the game's ROM" : "the " + m.rom_name + " ROM"; }

Bytes load_rom(const std::string& path, const Manifest& m) {
    if (path.empty()) throw Error("--rom is needed");
    Bytes rom;
    if (!read_bytes_opt(path, rom))
        throw Error(path + ": no ROM there. Put " + game(m) + " there" + (m.rom_sha1.empty() ? "" : " (SHA-1 " + m.rom_sha1 + ")") +
                    " to extract the assets");
    if (m.rom_size && rom.size() != m.rom_size) throw Error(path + ": not " + game(m) + " (its size is not " + dec(m.rom_size) + " bytes)");
    if (!m.rom_sha1.empty() && sha1_hex(rom) != m.rom_sha1) throw Error(path + ": not " + game(m) + " (its SHA-1 is not " + m.rom_sha1 + ")");
    return rom;
}

Bytes read_file(const fs::path& p) {
    Bytes b;
    if (!read_bytes_opt(p.u8string(), b)) throw Error(p.u8string() + ": cannot read");
    return b;
}

void write_file(const fs::path& p, const Bytes& b) {
    if (p.has_parent_path()) fs::create_directories(p.parent_path());
    write_bytes(p.u8string(), b);
}

struct Run {
    const Args& a;
    const Manifest& m;
    const Registry& reg;
    const CliOptions& opt;

    std::string restore_hint(const std::string& path) const {
        return opt.restore_hint.empty() ? opt.prog + " restore " + path : opt.restore_hint + path;
    }

    std::vector<const Moved*> orphans() const {
        std::set<std::string> used;
        for (const Asset& x : m.assets)
            if (reg.has_file(x)) used.insert(norm(x.path));
        std::vector<const Moved*> out;
        for (const Moved& x : m.moved)
            if (!used.count(norm(x.path)) && fs::exists(fs::path(a.root) / x.path)) out.push_back(&x);
        return out;
    }

    void notice_orphans() const {
        std::vector<const Moved*> o = orphans();
        if (o.empty()) return;
        std::fprintf(stderr, "%s: %zu file(s) are no longer used by the manifest:\n", opt.prog.c_str(), o.size());
        std::map<std::string, std::vector<const Moved*>> by_to;
        for (const Moved* x : o) by_to[x->to].push_back(x);
        for (const auto& [to, list] : by_to) {
            const size_t shown = list.size() > 8 ? 3 : list.size();
            for (size_t i = 0; i < shown; i++)
                std::fprintf(stderr, "  %s is no longer used%s\n", list[i]->path.c_str(), to.empty() ? "" : (": now " + to).c_str());
            if (shown < list.size())
                std::fprintf(stderr, "  ... and %zu more in %s/%s\n", list.size() - shown,
                             fs::path(list[0]->path).parent_path().generic_string().c_str(), to.empty() ? "" : (": now " + to).c_str());
        }
        std::fprintf(stderr, "  Nothing was deleted, since a file may hold your edits. `%s prune` deletes the ones that are\n"
                             "  still the original and lists the ones it keeps.\n", opt.prog.c_str());
    }

    int prune() const {
        std::vector<const Moved*> o = orphans();
        if (o.empty()) {
            std::printf("prune: no unused files\n");
            return 0;
        }
        Bytes rom = load_rom(a.rom, m);
        RomView view{rom, m, reg};
        int removed = 0, kept = 0;
        const std::string top = norm(a.root);
        for (const Moved* x : o) {
            fs::path p = fs::path(a.root) / x->path;
            if (read_file(p) == view.at(x->address, x->size)) {
                fs::remove(p);
                for (fs::path d = p.parent_path(); !d.empty() && norm(d.generic_string()) != top && fs::is_empty(d); d = d.parent_path())
                    fs::remove(d);
                removed++;
            } else {
                std::printf("  kept %s: it differs from the original (edited?)%s\n", x->path.c_str(),
                            x->to.empty() ? "" : (", the data is now " + x->to).c_str());
                kept++;
            }
        }
        std::printf("prune: removed %d unused file(s), kept %d that differ from the original\n", removed, kept);
        return 0;
    }

    // extract (restore: force with only)
    int extract() const {
        notice_orphans();
        std::vector<std::string> only;
        for (const std::string& o : a.only) only.push_back(norm(o));
        bool any_missing = false;
        for (const Asset& x : m.assets)
            if (reg.has_file(x) && !fs::exists(fs::path(a.root) / x.path)) any_missing = true;
        if (!any_missing && only.empty()) return 0;
        Bytes rom = load_rom(a.rom, m);
        RomView view{rom, m, reg};
        int written = 0;
        std::set<std::string> matched;
        for (const Asset& x : m.assets) {
            if (!reg.has_file(x)) continue;
            if (!only.empty()) {
                bool hit = false;
                for (const std::string& o : only)
                    if (o.empty() || o == "." || norm(x.path) == o || starts_with(norm(x.path), o + "/")) {
                        hit = true;
                        matched.insert(o);
                    }
                if (!hit) continue;
            }
            fs::path p = fs::path(a.root) / x.path;
            if (fs::exists(p) && !(a.force && !only.empty())) continue;
            write_file(p, reg.decode(x, view));
            written++;
        }
        for (const std::string& o : only)
            if (!matched.count(o)) throw Error(o + ": no asset file there (give a path as the manifest has it, or a folder of them)");
        std::fprintf(stderr, "%s: wrote %d file(s) under %s\n", opt.prog.c_str(), written, a.root.c_str());
        return 0;
    }

    FileReader disk_reader() const {
        return [this](const std::string& p) {
            fs::path f = fs::path(a.root) / p;
            if (!fs::exists(f)) throw Error(p + ": missing (extract it again: " + restore_hint(p) + ")");
            return read_file(f);
        };
    }

    void write_cpp(const std::vector<std::pair<const Asset*, Bytes>>& enc) const {
        std::string s = "// The encoded assets: generated by " + opt.prog + " encode from " + fs::path(a.manifest).filename().u8string() +
                        ". Do not edit.\n";
        if (!a.include.empty()) s += "#include \"" + a.include + "\"\n";
        s += "\nnamespace " + a.ns + " {\nnamespace {\nconst unsigned char kBytes[] = {\n";
        size_t total = 0;
        char buf[16];
        for (const auto& [x, b] : enc)
            for (uint8_t v : b) {
                std::snprintf(buf, sizeof buf, "%u,", unsigned(v));
                s += buf;
                if (++total % 40 == 0) s += '\n';
            }
        if (total == 0) s += "0";
        s += "};\nconst AssetChunk kChunks[] = {\n";
        size_t off = 0;
        for (const auto& [x, b] : enc) {
            std::snprintf(buf, sizeof buf, "0x%06X", unsigned(x->address));
            s += "    {\"" + x->name + "\", " + buf + ", " + dec(int64_t(off)) + ", " + dec(int64_t(b.size())) + ", " + dec(x->size) + "},\n";
            off += b.size();
        }
        s += "};\n}  // namespace\n\nAssetImage embedded_assets() {\n"
             "    return {std::span<const u8>(kBytes, " + dec(int64_t(total)) + "), std::span<const AssetChunk>(kChunks)};\n}\n\n"
             "}  // namespace " + a.ns + "\n";
        Bytes have;
        if (read_bytes_opt(a.out, have) && have == Bytes(s.begin(), s.end())) return;   // unchanged: no relink
        write_file(a.out, Bytes(s.begin(), s.end()));
    }

    int encode() const {
        if (a.out.empty()) throw Error("encode needs --out FILE (.cpp, or .bin for the bytes alone)");
        std::vector<std::pair<const Asset*, Bytes>> enc;
        std::vector<std::string> deps;
        int errors = 0;
        FileReader read = disk_reader();
        for (const Asset& x : m.assets) {
            for (const std::string& p : reg.inputs(x)) deps.push_back((fs::path(a.root) / p).generic_string());
            try {
                enc.emplace_back(&x, reg.encode(x, m, read));
                // a .bin puts each asset back in its slot, so it must fit there; the C++ output
                // leaves the placing to the program, so an asset may grow (docs/assets.md)
                if (ends_with(a.out, ".bin")) check_size(x, enc.back().second);
            } catch (const std::exception& e) {
                std::fprintf(stderr, "%s: %s\n", opt.prog.c_str(), e.what());
                errors++;
            }
        }
        if (errors) return 1;
        if (ends_with(a.out, ".bin")) {
            // the ROM's span with each asset's bytes in place (the rest 0xFF)
            uint32_t lo = 0xFFFFFFFF, hi = 0;
            for (auto& [x, b] : enc) lo = std::min(lo, x->address), hi = std::max(hi, x->address + x->size);
            Bytes img(enc.empty() ? 0 : hi - lo, 0xFF);
            for (auto& [x, b] : enc) std::copy(b.begin(), b.end(), img.begin() + long(x->address - lo));
            write_file(a.out, img);
        } else {
            write_cpp(enc);
        }
        if (!a.depfile.empty()) {
            std::string d = a.out + ":";
            for (const std::string& p : deps) d += " \\\n " + p;
            d += "\n";
            write_file(a.depfile, Bytes(d.begin(), d.end()));
        }
        return 0;
    }

    int check() const {
        Bytes rom = load_rom(a.rom, m);
        RomView view{rom, m, reg};
        std::map<std::string, Bytes> mem;
        std::map<std::string, std::pair<int, int>> by_fmt;   // format -> exact, differ
        int bad = 0, short_ = 0;
        for (const Asset& x : m.assets) {
            if (!reg.has_file(x)) continue;
            try {
                mem[x.path] = reg.decode(x, view);
            } catch (const std::exception& e) {
                std::printf("  decode %s: %s\n", x.name.c_str(), e.what());
            }
        }
        auto same = [&](const Asset& x, const Bytes& e) {
            Bytes orig = view.of(x);
            return e.size() <= orig.size() && std::equal(e.begin(), e.end(), orig.begin());
        };
        for (const Asset& x : m.assets) {
            bool ok = false;
            try {
                Bytes e = reg.encode(x, m, [&](const std::string& p) {
                    auto it = mem.find(p);
                    if (it == mem.end()) throw Error(p + ": not decoded");
                    return it->second;
                });
                ok = same(x, e);
                if (ok && e.size() < x.size) {
                    short_++;
                    std::printf("  round trip %s: encodes %zu of its %u bytes (the rest is not part of it)\n", x.name.c_str(),
                                e.size(), unsigned(x.size));
                } else if (!ok) {
                    Bytes orig = view.of(x);
                    size_t i = 0;
                    while (i < e.size() && i < orig.size() && e[i] == orig[i]) i++;
                    std::printf("  round trip %s (%s): differs from the ROM at +0x%zX (%zu bytes encoded, %u in the ROM)\n",
                                x.name.c_str(), x.format.c_str(), i, e.size(), unsigned(x.size));
                }
            } catch (const std::exception& e) {
                std::printf("  round trip %s: %s\n", x.name.c_str(), e.what());
            }
            if (!ok) bad++;
            (ok ? by_fmt[x.format].first : by_fmt[x.format].second)++;
        }
        std::printf("round trip (decode, encode, compare with the ROM):\n");
        for (const auto& [f, c] : by_fmt) std::printf("  %-17s %5d exact, %d differ\n", f.c_str(), c.first, c.second);
        if (a.root_given) {
            int disk_bad = 0, n = 0;
            for (const Asset& x : m.assets) {
                bool present = true;
                for (const std::string& p : reg.inputs(x)) present = present && fs::exists(fs::path(a.root) / p);
                if (!present) continue;
                try {
                    Bytes e = reg.encode(x, m, disk_reader());
                    n++;
                    if (!same(x, e)) {
                        disk_bad++;
                        std::printf("  on disk %s: differs from the ROM (edited?)\n", x.path.c_str());
                    }
                } catch (const std::exception& e) {
                    disk_bad++;
                    std::printf("  on disk %s: %s\n", x.name.c_str(), e.what());
                }
            }
            std::printf("files on disk: %d encoded, %d differ from the ROM\n", n, disk_bad);
        }
        std::printf("%s (%d short)\n", bad ? "FAILED" : "all assets round-trip exactly", short_);
        return bad ? 1 : 0;
    }
};

}  // namespace

int cli(const std::vector<std::string>& args, const Registry& reg, const CliOptions& opt) {
    const std::string usage =
        "usage: " + opt.prog + " extract --manifest M --rom ROM [--root DIR] [--force] [--only PATH]...\n"
        "       " + opt.prog + " restore --manifest M --rom ROM [--root DIR] PATH...\n"
        "       " + opt.prog + " encode  --manifest M [--root DIR] --out FILE.cpp|FILE.bin [--depfile FILE.d]\n"
        "                       [--namespace NS] [--include HEADER]\n"
        "       " + opt.prog + " check   --manifest M --rom ROM [--root DIR]\n"
        "       " + opt.prog + " missing --manifest M [--root DIR]\n"
        "       " + opt.prog + " prune   --manifest M --rom ROM [--root DIR]\n"
        "       " + opt.prog + " formats\n"
        "(docs/assets.md)\n";
    if (args.empty() || args[0] == "-h" || args[0] == "--help") {
        (args.empty() ? std::cerr : std::cout) << usage;
        return args.empty() ? 2 : 0;
    }
    Args a;
    a.cmd = args[0];
    std::vector<std::string> positional;
    for (size_t i = 1; i < args.size(); i++) {
        const std::string& s = args[i];
        auto next = [&]() -> std::string {
            if (i + 1 >= args.size()) throw Error(s + " needs a value");
            return args[++i];
        };
        try {
            if (s == "--manifest") a.manifest = next();
            else if (s == "--rom") a.rom = next();
            else if (s == "--root") a.root = next(), a.root_given = true;
            else if (s == "--out" || s == "-o") a.out = next();
            else if (s == "--depfile") a.depfile = next();
            else if (s == "--namespace") a.ns = next();
            else if (s == "--include") a.include = next();
            else if (s == "--only") a.only.push_back(next());
            else if (s == "--force") a.force = true;
            else if (s == "-h" || s == "--help") {
                std::cout << usage;
                return 0;
            } else if (!starts_with(s, "-")) positional.push_back(s);
            else {
                std::cerr << usage << opt.prog << ": error: unknown option " << s << "\n";
                return 2;
            }
        } catch (const std::exception& e) {
            std::cerr << usage << opt.prog << ": error: " << e.what() << "\n";
            return 2;
        }
    }
    if (a.cmd == "formats") {
        for (const std::string& f : reg.formats()) std::cout << f << "\n";
        return 0;
    }
    static const std::set<std::string> cmds = {"extract", "restore", "encode", "check", "missing", "prune"};
    if (!cmds.count(a.cmd)) {
        std::cerr << usage << opt.prog << ": error: unknown command " << a.cmd << "\n";
        return 2;
    }
    if (a.cmd == "restore") {
        if (positional.empty()) {
            std::cerr << usage << opt.prog << ": error: restore needs the paths to put back\n";
            return 2;
        }
        a.only.insert(a.only.end(), positional.begin(), positional.end());
        a.force = true;
    } else if (!positional.empty()) {
        std::cerr << usage << opt.prog << ": error: unexpected argument " << positional[0] << "\n";
        return 2;
    }
    if (a.manifest.empty()) {
        std::cerr << usage << opt.prog << ": error: --manifest is needed\n";
        return 2;
    }
    try {
        Manifest m = load_manifest(a.manifest);
        Run r{a, m, reg, opt};
        if (a.cmd == "extract" || a.cmd == "restore") return r.extract();
        if (a.cmd == "encode") return r.encode();
        if (a.cmd == "check") return r.check();
        if (a.cmd == "prune") return r.prune();
        for (const Asset& x : m.assets)   // missing
            if (reg.has_file(x) && !fs::exists(fs::path(a.root) / x.path)) return 1;
        return 0;
    } catch (const std::exception& e) {
        std::cerr << opt.prog << ": " << e.what() << "\n";
        return 1;
    }
}

}  // namespace unitron::assets
