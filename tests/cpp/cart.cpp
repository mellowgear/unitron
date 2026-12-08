// The test cartridge (tests/cart/): a small NGPC program of our own in asm900, with a Z80 program
// of our own, so the trace / dis / round-trip paths run without any commercial ROM.
//   unitron_tests cart CART_DIR UNITRON_EXE [--write]
// In a fresh directory with the cartridge's files it:
// 1. builds it: z80 asm (with --equ/--db), bin2db of a tile file the test writes, text, then asm
//    of the three modules with cart.lcf;
// 2. checks that every `code ADDR NAME` line of hints.txt and sound.hints still names that
//    label's address in the symbol files (so the hints follow the source);
// 3. runs dis (listings), dis -o with the sweep, with --hints, with --no-sweep and with --hints
//    and the assembler's symbol file as --names, and assembles
//    each source back: each must give the image byte for byte, and no branch or call in it may be
//    written as a bare number (every target is labelled); roundtrip with and without hints;
// 4. runs z80 dis (listings, -o with and without hints, assembled back), z80 roundtrip, and the
//    z80shift check (tests/cpp/z80.cpp) on the Z80 image;
// 5. plays it with play capture, tick PC Main, its frame counter (Frame, a byte with LastFrame after
//    it) read as a long and as a byte: the long gives lag flags, the byte none; every record's XSP
//    is STACK_TOP (the main loop runs at the top of the stack); with sparse dumps, --psg (the DAC
//    write in SoundCommand) and --lines;
//    reads the files back with play bmtrace (info, ticks, diff, bytes);
// 6. records the calls of SoundCommand and ReadKeys with play calls;
// 7. extracts its palette and tiles with assets (a manifest made from the symbol file), checks the
//    round trip, encodes them back, restores them, and checks asm --line-map on the tiles include.
// Then it compares with tests/cart/expected/: commands.txt (every command with its exit code,
// stdout and stderr), files.txt (size and sha256 of the image, the Z80 image and the other
// generated files, and the z80shift result) and, as full text, every source dis and z80 dis wrote
// `--write` rewrites expected/ from this build; review `git diff tests/` after.
// On a difference the work directory is kept and its path printed.
#include <cstring>
#include <filesystem>
#include <iostream>
#include <map>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "hash.hpp"
#include "testutil.hpp"
#include "util.hpp"

using namespace unitron;
namespace fs = std::filesystem;

std::string z80_shift_check(const Bytes& img, const std::string& name, const std::string& workdir, std::string& info);   // z80.cpp

namespace {

// The tiles gfx.asm includes (through bin2db): 37 tiles of 16 bytes; byte k of tile n is
// (n * 37 + k * 11) & 0xFF, tile 0 (the space) is all zeros. A pattern, not a font.
Bytes make_tiles() {
    Bytes b;
    for (int n = 0; n < 37; n++)
        for (int k = 0; k < 16; k++) b.push_back(n == 0 ? 0 : uint8_t((n * 37 + k * 11) & 0xFF));
    return b;
}

std::string text_of(const Bytes& b) { return std::string(b.begin(), b.end()); }

// "ADDR NAME" lines (asm --sym, z80 asm --sym) -> name -> address
std::map<std::string, int64_t> read_sym(const fs::path& p) {
    std::map<std::string, int64_t> m;
    Bytes b;
    if (!read_bytes_opt(p.u8string(), b)) return m;
    for (auto& line : split_on(text_of(b), "\n")) {
        auto w = split_ws(line);
        if (w.size() == 2) m[w[1]] = int64_t(std::stoll(w[0], nullptr, 16));
    }
    return m;
}

// every `code ADDR NAME` line of a hints file must be NAME's address in the symbol file
int check_hints(const fs::path& hints, const std::map<std::string, int64_t>& sym, std::string& log) {
    Bytes b = read_bytes(hints.u8string());
    int bad = 0, n = 0;
    for (auto& line0 : split_on(text_of(b), "\n")) {
        std::string line = line0.substr(0, std::min(line0.find('#'), line0.find(';')));
        auto w = split_ws(line);
        if (w.size() != 3 || w[0] != "code") continue;
        n++;
        int64_t a = int64_t(std::stoll(w[1], nullptr, 16));
        auto it = sym.find(w[2]);
        if (it == sym.end() || it->second != a) {
            std::cerr << hints.filename().u8string() << ": code " << w[1] << " " << w[2] << ": the source has "
                      << (it == sym.end() ? "no such label" : w[2] + " at " + hexs(it->second)) << "\n";
            bad++;
        }
    }
    log += "hints " + hints.filename().u8string() + ": " + dec(n) + " code lines, " + dec(bad) + " stale\n";
    return bad;
}

// branch and call lines whose target is a bare number (`jr Z,0x200085`, `call 0x2005AA`). dis gives
// every target that is an instruction start a label, and the cartridge has no branch into data, so
// there must be none.
std::vector<std::string> bare_branches(const std::string& text) {
    std::vector<std::string> out;
    for (auto& line : split_on(text, "\n")) {
        auto w = split_on(line, "\t");
        if (w.size() != 3 || !w[0].empty()) continue;
        if (w[1] != "jr" && w[1] != "jrl" && w[1] != "jp" && w[1] != "call" && w[1] != "calr" && w[1] != "djnz") continue;
        auto ops = split_on(w[2], ",");
        if (starts_with(ops.back(), "0x")) out.push_back(line);
    }
    return out;
}

// the first line where two texts differ, for the error message
std::string first_diff(const std::string& want, const std::string& got) {
    auto w = split_on(want, "\n"), g = split_on(got, "\n");
    for (size_t i = 0; i < std::max(w.size(), g.size()); i++) {
        std::string a = i < w.size() ? w[i] : "(end)", b = i < g.size() ? g[i] : "(end)";
        if (a != b) return "line " + dec(int64_t(i) + 1) + ":\n  want: " + a + "\n  got:  " + b;
    }
    return "";
}

// a .bmtrace (docs/play.md, "Capture"): the header and, per record, flags and XSP
struct TraceSummary {
    std::string err;
    int version = 0, counter_width = 0;
    size_t records = 0, lag = 0, runs = 0, state_starts = 0;
    std::map<uint32_t, size_t> xsp;   // XSP -> records
    std::string fields;               // the header's `fields`, as JSON
    std::string raw = "none";         // version 3: the header's `raw`, as JSON
    size_t raw_ok = 0;                // records whose two raw bytes equal the counter and lever fields
};
// A .bmdump's version (the magic's last byte), header ticks, and whether the size matches them.
std::string dump_info(const fs::path& p) {
    Bytes b;
    if (!read_bytes_opt(p.u8string(), b) || b.size() < 12 || std::memcmp(b.data(), "BMDUMP", 7) != 0) return "not a .bmdump";
    uint32_t n = uint32_t(b[8] | b[9] << 8 | b[10] << 16 | uint32_t(b[11]) << 24);
    auto h = nlohmann::json::parse(b.begin() + 12, b.begin() + 12 + n);
    std::string s = "version " + dec(b[7]) + ", run " + dec(h.value("run", int64_t(0))) + ", ticks";
    for (auto& t : h["ticks"]) s += " " + dec(t.get<int64_t>());
    size_t count = h["count"].get<size_t>();
    s += b.size() - 12 - n == count * 0x8000 && h["xsp"].size() == count ? ", size ok" : ", SIZE WRONG";
    return s;
}

// A --psg log: how many writes of each kind, and each DAC write (kind 2) as tick:address=value.
std::string psg_info(const fs::path& p) {
    Bytes b;
    if (!read_bytes_opt(p.u8string(), b)) return "missing";
    std::map<std::string, int> kinds;
    std::string dac;
    for (auto& line : split_on(text_of(b), "\n")) {
        auto w = split_ws(line);
        if (w.size() != 6 || w[0][0] == '#') continue;
        kinds[w[3]]++;
        if (w[3] == "2") dac += " " + w[1] + ":" + w[4] + "=" + w[5];
    }
    std::string s;
    for (auto& k : kinds) s += "kind " + k.first + " x" + dec(k.second) + ", ";
    return s + "dac" + dac;
}

// A --lines log: writes per address (frame tick line cycle pc address value), and the raster lines seen.
std::string lines_info(const fs::path& p) {
    Bytes b;
    if (!read_bytes_opt(p.u8string(), b)) return "missing";
    std::map<std::string, int> per;
    int lo = 9999, hi = -1, n = 0;
    for (auto& line : split_on(text_of(b), "\n")) {
        auto w = split_ws(line);
        if (w.size() != 7 || w[0][0] == '#') continue;
        n++;
        per[w[5]]++;
        lo = std::min(lo, std::stoi(w[2]));
        hi = std::max(hi, std::stoi(w[2]));
    }
    std::string s = dec(n) + " writes, lines " + dec(lo) + "-" + dec(hi) + ",";
    for (auto& k : per) s += " " + k.first + " x" + dec(k.second);
    return s;
}

// A .bmcalls file: per call, flags, return PC, XWA and XSP at entry and at return, the stack bytes,
// and whether the size matches the header.
std::string calls_info(const fs::path& p) {
    Bytes b;
    if (!read_bytes_opt(p.u8string(), b) || b.size() < 12 || std::memcmp(b.data(), "BMCALLS", 7) != 0) return "not a .bmcalls";
    auto u32 = [&](size_t at) { return uint32_t(b[at] | b[at + 1] << 8 | b[at + 2] << 16 | uint32_t(b[at + 3]) << 24); };
    uint32_t n = u32(8);
    auto h = nlohmann::json::parse(b.begin() + 12, b.begin() + 12 + n);
    size_t count = h["count"], stack = h["stack_bytes"], mem = size_t(h["mem_end"].get<int64_t>() - h["mem_start"].get<int64_t>() + 1);
    std::string s = "version " + dec(b[7]) + ", " + dec(int64_t(count)) + " calls:";
    size_t at = 12 + n;
    for (size_t i = 0; i < count && at + 92 + stack + 2 * mem <= b.size(); i++) {
        s += " [flags " + dec(u32(at + 4)) + " ret " + hexs(u32(at + 16)) + " in XWA " + hexs(u32(at + 20)) + " XSP " +
             hexs(u32(at + 48)) + " out XWA " + hexs(u32(at + 56)) + " XSP " + hexs(u32(at + 84)) + " stack ";
        for (size_t k = 0; k < stack; k++) s += hexs(b[at + 92 + k]);
        s += "]";
        at += 92 + stack + 2 * mem;
    }
    return s + (at == b.size() ? ", size ok" : ", SIZE WRONG");
}

TraceSummary read_trace(const fs::path& p) {
    TraceSummary t;
    Bytes b;
    if (!read_bytes_opt(p.u8string(), b) || b.size() < 12 || std::memcmp(b.data(), "BMTRACE", 7) != 0) {
        t.err = "not a .bmtrace";
        return t;
    }
    t.version = b[7];
    auto u32 = [&](size_t at) { return uint32_t(b[at] | b[at + 1] << 8 | b[at + 2] << 16 | uint32_t(b[at + 3]) << 24); };
    uint32_t n = u32(8);
    auto h = nlohmann::json::parse(b.begin() + 12, b.begin() + 12 + n);
    t.counter_width = h.value("counter_width", 4);
    t.fields = h.contains("fields") ? h["fields"].dump() : "none";
    if (h.value("version", 1) != t.version) t.err = "header version is not the magic's";
    size_t nreg = h["regions"].size(), fixed = t.version >= 2 ? 32 : 28, nraw = 0;
    if (h.contains("raw")) {
        t.raw = h["raw"].dump();
        for (auto& x : h["raw"]) nraw += x[1].get<size_t>() - x[0].get<size_t>() + 1;
    }
    for (size_t at = 12 + n; at < b.size();) {
        if (b.size() - at < fixed + 4 * nreg) {
            t.err = "truncated record";
            break;
        }
        uint8_t flags = b[at + 9], nsound = b[at + 27];
        t.records++;
        if (flags & 5) t.runs++;   // a reset or a state start
        if (flags & 4) t.state_starts++;
        if (flags & 2) t.lag++;
        if (t.version >= 2) t.xsp[u32(at + 28)]++;
        if (nraw == 2 && b.size() - at >= fixed + 4 * nreg + 2) {
            const size_t r = at + fixed + 4 * nreg;
            if (b[r] == b[at + 23] && b[r + 1] == b[at + 8]) t.raw_ok++;
        }
        at += fixed + 4 * nreg + nraw + 2 * size_t(nsound);
    }
    return t;
}

}  // namespace

int test_cart(const std::string& cart_dir, const std::string& exe0, bool write) {
    std::string exe = fs::absolute(fs::u8path(exe0)).u8string();
    fs::path src = fs::weakly_canonical(fs::absolute(fs::u8path(cart_dir)));
    fs::path exp = src / "expected", data = src.parent_path().parent_path() / "data";
    fs::path d = fresh_dir("cart"), scratch = fresh_dir("cartscratch");
    for (auto& e : fs::directory_iterator(src))
        if (e.is_regular_file()) fs::copy_file(e.path(), d / e.path().filename());
    write_bytes((d / "tiles.bin").u8string(), make_tiles());

    int bad = 0;
    std::string log;   // commands.txt
    auto run = [&](const std::vector<std::string>& args) {
        Run r = run_in(d, exe, args, scratch);
        std::string shown;
        for (auto& a : args) shown += (shown.empty() ? "" : " ") + (a == data.u8string() ? std::string("DATA") : a);
        std::string out = text_of(r.out), err = text_of(r.err);
        log += "$ " + shown + "\nexit " + dec(r.code) + "\nstdout\n" + out + (out.empty() || out.back() == '\n' ? "" : "\n") + "stderr\n" + err +
               (err.empty() || err.back() == '\n' ? "" : "\n");
        if (r.code != 0) {
            std::cerr << "cart: `" << shown << "` exited " << r.code << ": " << err;
            bad++;
        }
    };
    auto same = [&](const std::string& a, const std::string& b) {
        Bytes x, y;
        bool ok = read_bytes_opt((d / a).u8string(), x) && read_bytes_opt((d / b).u8string(), y) && x == y;
        log += "compare " + a + " " + b + ": " + (ok ? "byte-identical" : "DIFFERENT") + "\n";
        if (!ok) {
            std::cerr << "cart: " << b << " is not byte-identical to " << a << "\n";
            bad++;
        }
    };
    const std::vector<std::string> place = {"--origin", "0x200000", "--size", "0x8000"};
    auto with = [](std::vector<std::string> a, const std::vector<std::string>& b) {
        a.insert(a.end(), b.begin(), b.end());
        return a;
    };

    // 1. build
    run({"z80", "asm", "sound.z80", "-o", "sound.bin", "--equ", "sound.inc", "--db", "sound.db", "--sym", "sound.sym"});
    run({"bin2db", "tiles.bin", "-o", "tiles.db"});
    run({"text", "charmap.txt", "strings.txt", "-o", "strings.db"});
    run(with({"asm", "main.asm", "sound.asm", "gfx.asm", "--lcf", "cart.lcf", "-I", data.u8string(), "-o", "cart.ngp", "--sym", "cart.sym"}, place));
    // 2. the hints still match the source
    bad += check_hints(d / "hints.txt", read_sym(d / "cart.sym"), log);
    bad += check_hints(d / "sound.hints", read_sym(d / "sound.sym"), log);
    // 3. the main CPU's tools
    run({"dis", "cart.ngp"});
    run({"dis", "cart.ngp", "--start", "0x200580", "--count", "40"});
    for (auto& v : std::vector<std::pair<std::string, std::vector<std::string>>>{
             {"src", {}}, {"src_hints", {"--hints", "hints.txt"}}, {"src_nosweep", {"--no-sweep"}},
             {"src_names", {"--hints", "hints.txt", "--names", "cart.sym"}}}) {
        run(with({"dis", "cart.ngp", "-o", v.first}, v.second));
        run(with({"asm", v.first + "/main.asm", "-o", v.first + ".ngp"}, place));
        same("cart.ngp", v.first + ".ngp");
        Bytes b;
        read_bytes_opt((d / v.first / "main.asm").u8string(), b);
        auto bare = bare_branches(text_of(b));
        log += v.first + "/main.asm: " + dec(int64_t(bare.size())) + " branches to a bare number\n";
        for (auto& l : bare) {
            std::cerr << "cart: " << v.first << "/main.asm: a branch to a bare number:" << l << "\n";
            bad++;
        }
    }
    run({"roundtrip", "cart.ngp"});
    run({"roundtrip", "cart.ngp", "--hints", "hints.txt"});
    // 4. the Z80's tools
    run({"z80", "dis", "sound.bin"});
    run({"z80", "dis", "sound.bin", "--hints", "sound.hints"});
    for (auto& v : std::vector<std::pair<std::string, std::vector<std::string>>>{{"zsrc", {}}, {"zsrc_hints", {"--hints", "sound.hints"}}}) {
        run(with({"z80", "dis", "sound.bin", "-o", v.first}, v.second));
        run({"z80", "asm", v.first + "/main.z80", "-o", v.first + ".bin"});
        same("sound.bin", v.first + ".bin");
    }
    run({"z80", "roundtrip", "sound.bin"});
    run({"z80", "roundtrip", "sound.bin", "--hints", "sound.hints"});
    // 5. play capture, the frame counter as a long and as a byte
    std::string capture_info;
    {
        auto sym = read_sym(d / "cart.sym");
        auto h = [&](const char* name) { return hexs(sym.count(name) ? sym[name] : 0); };
        write_text((d / "regions.txt").u8string(), "vars " + h("Frame") + " " + h("Saved") + "\n");
        write_text((d / "cap.route").u8string(), "from boot\nseq w60 A w60 A w30\n");
        for (auto w : {"long", "byte"}) {
            // the byte run gives the clock and seed addresses, the long run leaves them out (zeros)
            std::vector<std::string> args = {"play", "capture", "cart.ngp", "cap.route", "-o", std::string(w) + ".bmtrace",
                 "--regions", "regions.txt", "--tick-pc", h("Main"), "--reset-pc", h("Start"), "--lever", h("Keys"),
                 "--counter", h("Frame"), "--counter-width", w, "--dir", "play",
                 "--dump-ticks", std::string(w) == "byte" ? "3-4,10" : "5-7", "--dump-every", std::string(w) == "byte" ? "100" : "1000"};
            if (std::string(w) == "byte") args = with(args, {"--rtc-addr", h("Shadow"), "--seeds", h("Shadow"), "--psg", "byte.psg", "--lines", "byte.lines"});
            run(args);
            TraceSummary t = read_trace(d / (std::string(w) + ".bmtrace"));
            capture_info += "capture " + std::string(w) + ": version " + dec(t.version) + ", counter_width " +
                            dec(t.counter_width) + ", " + dec(int64_t(t.records)) + " records, " + dec(int64_t(t.runs)) +
                            " runs, " + dec(int64_t(t.lag)) + " lag, xsp";
            for (auto& x : t.xsp) capture_info += " " + hexs(x.first) + " x" + dec(int64_t(x.second));
            capture_info += ", fields " + t.fields + "\n";
            if (std::string(w) == "byte") capture_info += "psg byte: " + psg_info(d / "byte.psg") + "\n";
            if (std::string(w) == "byte") capture_info += "lines byte: " + lines_info(d / "byte.lines") + "\n";
            capture_info += "dump " + std::string(w) + ": " + dump_info(d / (std::string(w) + ".bmtrace.bmdump")) + "\n";
            bool ok = t.err.empty() && t.version == 2 && t.records > 10 && t.xsp.size() == 1 && t.xsp.count(0x6C00) &&
                      (std::string(w) == "byte" ? t.lag == 0 && t.counter_width == 1 : t.lag > 0 && t.counter_width == 4);
            if (!ok) {
                std::cerr << "cart: capture " << w << ": " << (t.err.empty() ? capture_info : t.err) << "\n";
                bad++;
            }
        }
    }

    // 5b. reading them back: play bmtrace
    run({"play", "bmtrace", "info", "byte.bmtrace"});
    run({"play", "bmtrace", "ticks", "byte.bmtrace", "--first", "1", "--count", "3"});
    run({"play", "bmtrace", "diff", "long.bmtrace", "byte.bmtrace"});
    run({"play", "bmtrace", "bytes", "long.bmtrace.bmdump", "byte.bmtrace.bmdump", "--tick", "0", "--names", "cart.sym"});
    // 5c. a capture from a saved state: its first record starts a run (flag bit 2, tick 0)
    {
        auto sym = read_sym(d / "cart.sym");
        auto h = [&](const char* name) { return hexs(sym.count(name) ? sym[name] : 0); };
        write_text((d / "st.route").u8string(), "from boot\nseq w60\nsave capst\n");
        write_text((d / "capst.route").u8string(), "from capst\nseq A w30\n");
        run({"play", "script", "cart.ngp", "st.route", "--dir", "play"});
        run({"play", "capture", "cart.ngp", "capst.route", "-o", "state.bmtrace", "--regions", "regions.txt", "--tick-pc",
             h("Main"), "--reset-pc", h("Start"), "--lever", h("Keys"), "--counter", h("Frame"), "--counter-width", "byte",
             "--dir", "play", "--dump-ticks", "0"});
        run({"play", "bmtrace", "ticks", "state.bmtrace", "--first", "0", "--count", "2"});
        TraceSummary t = read_trace(d / "state.bmtrace");
        capture_info += "capture state: " + dec(int64_t(t.records)) + " records, " + dec(int64_t(t.runs)) + " runs, " +
                        dec(int64_t(t.state_starts)) + " state starts, " + dec(int64_t(t.lag)) + " lag\n";
        capture_info += "dump state: " + dump_info(d / "state.bmtrace.bmdump") + "\n";
        if (!t.err.empty() || t.runs != 1 || t.state_starts != 1 || t.records < 20) {
            std::cerr << "cart: capture from a state: " << (t.err.empty() ? capture_info : t.err) << "\n";
            bad++;
        }
    }
    // 5c2. poke: a route writes RAM at a frame; the state carries it (header pokes) and a replay from boot redoes it
    {
        write_text((d / "poke.route").u8string(),
                   "from boot\nseq w20\npoke 5F00.l=0x12345678 5F10=7 5F20.w=0xBEEF\nseq w10\nexpect 5F00.l==0x12345678 5F10==7 5F20.w==0xBEEF\nsave poked\n");
        write_text((d / "pokes.json").u8string(), "[[20,24320,4,305419896],[20,24336,1,7],[20,24352,2,48879]]");
        write_text((d / "inputs.json").u8string(), "[[0,20]]");
        write_text((d / "pokereplay.route").u8string(), "from replayed\nexpect 5F00.l==0x12345678 5F10==7 5F20.w==0xBEEF\n");
        run({"play", "script", "cart.ngp", "poke.route", "--dir", "play"});
        run({"play", "run", "cart.ngp", "boot", "replayed", "w10", "--inputs", "inputs.json", "--pokes", "pokes.json", "--dir", "play", "--no-shots", "--no-trace"});
        run({"play", "script", "cart.ngp", "pokereplay.route", "--dir", "play"});
        Bytes st;
        read_bytes_opt((d / "play" / "states" / "poked.state").u8string(), st);
        std::string s(st.begin(), st.end());
        if (s.find("\"pokes\":[[20,") == std::string::npos) {
            std::cerr << "cart: poke: the state's header has no pokes\n";
            bad++;
        }
    }
    // 5d. raw bytes (--raw): the counter and the lever recorded as they are and left out of the hashes (version 3)
    {
        auto sym = read_sym(d / "cart.sym");
        auto h = [&](const char* name) { return hexs(sym.count(name) ? sym[name] : 0); };
        run({"play", "capture", "cart.ngp", "capst.route", "-o", "raw.bmtrace", "--regions", "regions.txt", "--tick-pc",
             h("Main"), "--reset-pc", h("Start"), "--lever", h("Keys"), "--counter", h("Frame"), "--counter-width", "byte",
             "--dir", "play", "--raw", h("Frame"), "--raw", h("Keys")});
        run({"play", "bmtrace", "info", "raw.bmtrace"});
        run({"play", "bmtrace", "ticks", "raw.bmtrace", "--first", "0", "--count", "3"});
        run({"play", "bmtrace", "diff", "raw.bmtrace", "raw.bmtrace"});
        TraceSummary t = read_trace(d / "raw.bmtrace");
        capture_info += "capture raw: version " + dec(t.version) + ", " + dec(int64_t(t.records)) + " records, raw " + t.raw +
                        ", raw bytes equal to the lever and counter fields in " + dec(int64_t(t.raw_ok)) + "\n";
        if (!t.err.empty() || t.version != 3 || t.records < 20 || t.raw_ok + 1 < t.records) {
            std::cerr << "cart: capture with --raw: " << (t.err.empty() ? capture_info : t.err) << "\n";
            bad++;
        }
    }
    // 6. play calls: SoundCommand (A = the command, from StateTitle) and ReadKeys (every frame, 3 calls)
    {
        auto sym = read_sym(d / "cart.sym");
        auto h = [&](const char* name) { return hexs(sym.count(name) ? sym[name] : 0); };
        run({"play", "calls", "cart.ngp", "cap.route", "--pc", h("SoundCommand"), "--stack", "4", "--mem", "4000-40FF",
             "-o", "sound.bmcalls", "--dir", "play"});
        run({"play", "calls", "cart.ngp", "cap.route", "--pc", h("ReadKeys"), "--max", "3", "--stack", "0", "--mem", "4000-4003",
             "-o", "keys.bmcalls", "--dir", "play"});
        capture_info += "calls SoundCommand: " + calls_info(d / "sound.bmcalls") + "\n";
        capture_info += "calls ReadKeys: " + calls_info(d / "keys.bmcalls") + "\n";
    }

    // 7. the cartridge's graphics as asset files (docs/assets.md): a manifest from the symbol file,
    //    extract, the round trip, encode back, restore; and asm --line-map of the build
    {
        auto sym = read_sym(d / "cart.sym");
        Bytes rom;
        read_bytes_opt((d / "cart.ngp").u8string(), rom);
        auto at = [&](const char* name) { return "\"0x" + hexs(sym.count(name) ? sym[name] : 0) + "\""; };
        std::string m = "{\n \"rom\": {\"sha1\": \"" + sha1_hex(rom) + "\", \"base\": \"0x200000\", \"size\": \"0x8000\", \"name\": \"test cartridge\"},\n"
                        " \"assets\": [\n"
                        "  {\"name\": \"Header\", \"address\": \"0x200000\", \"size\": 64, \"format\": \"bin\", \"path\": \"assets/header.bin\"},\n"
                        "  {\"name\": \"Palette\", \"address\": " + at("Palette") + ", \"size\": 8, \"format\": \"palette\", \"path\": \"assets/palette.pal\"},\n"
                        "  {\"name\": \"Tiles\", \"address\": " + at("Tiles") + ", \"size\": 592, \"format\": \"tiles\", \"path\": \"assets/tiles.png\",\n"
                        "   \"palette\": [\"Palette\"], \"width\": 8}\n ]\n}\n";
        write_text((d / "cart-assets.json").u8string(), m);
        run({"assets", "extract", "--manifest", "cart-assets.json", "--rom", "cart.ngp", "--root", "cartassets"});
        run({"assets", "check", "--manifest", "cart-assets.json", "--rom", "cart.ngp", "--root", "cartassets"});
        run({"assets", "encode", "--manifest", "cart-assets.json", "--root", "cartassets", "--out", "cart-assets.cpp",
             "--namespace", "cart", "--include", "assets_image.hpp"});
        // the tiles back from the PNG are the tiles.bin the build started from
        run({"gfx", "frompng", "cartassets/assets/tiles.png", "tiles-back.bin", "--count", "37"});
        same("tiles.bin", "tiles-back.bin");
        run({"assets", "restore", "--manifest", "cart-assets.json", "--rom", "cart.ngp", "--root", "cartassets", "assets"});
        run(with({"asm", "main.asm", "sound.asm", "gfx.asm", "--lcf", "cart.lcf", "-I", data.u8string(), "-o", "cart2.ngp",
                  "--line-map", "cart.map"}, place));
        // the $include "tiles.db" line spans the tiles, at Tiles
        Bytes lm;
        read_bytes_opt((d / "cart.map").u8string(), lm);
        std::string found = "no line";
        size_t n = 0;
        for (auto& line : split_on(text_of(lm), "\n")) {
            auto w = split_on(line, "\t");
            if (w.size() != 5) continue;
            n++;
            if (w[0] == "gfx.asm" && w[4] == "include" && w[2] == hexs(sym.count("Tiles") ? sym["Tiles"] : 0, 6))
                found = "gfx.asm:" + w[1] + " (include) at Tiles, " + w[3] + " bytes";
        }
        log += "line map: " + dec(int64_t(n)) + " lines; " + found + "\n";
        if (found != "gfx.asm:88 (include) at Tiles, 592 bytes") {
            std::cerr << "cart: the line map has " << found << " for the tiles.db include\n";
            bad++;
        }
    }

    std::string files;   // files.txt
    {
        Bytes z;
        std::string info, err = "no sound.bin";
        if (read_bytes_opt((d / "sound.bin").u8string(), z)) {
            fs::path sd = fresh_dir("cartshift");
            err = z80_shift_check(z, "sound.bin", sd.u8string(), info);
            fs::remove_all(sd);
        }
        if (!err.empty()) {
            std::cerr << "cart: z80shift on sound.bin: " << err << "\n";
            bad++;
        }
        files += "z80shift sound.bin: " + (err.empty() ? info : "FAILED") + "\n";
    }
    // the generated files that are not ours to read line by line, by size and sha256
    for (auto f : {"cart.ngp", "cart.sym", "sound.bin", "sound.sym", "sound.inc", "sound.db", "tiles.db", "strings.db",
                   "cart.map", "cart-assets.cpp", "cartassets/assets/tiles.png", "cartassets/assets/palette.pal"}) {
        Bytes b;
        bool ok = read_bytes_opt((d / f).u8string(), b);
        files += std::string(f) + " " + (ok ? "size 0x" + hexs(int64_t(b.size())) + " sha256 " + sha256_hex(b) : std::string("missing")) + "\n";
    }
    files += capture_info;

    // compare (or write) expected/
    std::vector<std::pair<std::string, std::string>> outs = {{"commands.txt", log}, {"files.txt", files}};
    std::vector<std::string> written;
    for (auto dir : {"src", "src_hints", "src_nosweep", "src_names"})
        for (auto f : {"main.asm", "hw.inc", "cpu.inc", "system.inc", "k2ge.inc"}) written.push_back(std::string(dir) + "/" + f);
    written.push_back("src_names/names.inc");
    written.push_back("zsrc/main.z80");
    written.push_back("zsrc_hints/main.z80");
    for (auto& f : written) {
        Bytes b;
        read_bytes_opt((d / fs::u8path(f)).u8string(), b);
        outs.push_back({f, text_of(b)});
    }
    for (auto& o : outs) {
        fs::path p = exp / fs::u8path(o.first);
        if (write) {
            fs::create_directories(p.parent_path());
            write_text(p.u8string(), o.second);
            continue;
        }
        Bytes want;
        if (!read_bytes_opt(p.u8string(), want)) {
            std::cerr << "cart: missing " << p.u8string() << " (run with --write)\n";
            bad++;
        } else if (text_of(want) != o.second) {
            std::cerr << "cart: expected/" << o.first << " differs, " << first_diff(text_of(want), o.second) << "\n";
            bad++;
        }
    }
    fs::remove_all(scratch);
    if (write) {
        std::cout << "cart: rewrote " << exp.u8string() << " (" << outs.size() << " files)\n";
    } else {
        std::cout << "cart: " << outs.size() << " expected files, " << bad << " problem(s)\n";
    }
    if (bad && !write) {
        std::cout << "cart: the outputs are kept in " << d.u8string() << "\n";
    } else {
        fs::remove_all(d);
    }
    return bad ? 1 : 0;
}
