#include "capture.hpp"

#include <algorithm>
#include <sstream>
#include <stdexcept>

#include <nlohmann/json.hpp>

#include "ngpc_core.h"
#include "play.hpp"
#include "zlib.hpp"

namespace unitron::play {

namespace {

const char TRACE_MAGIC[7] = {'B', 'M', 'T', 'R', 'A', 'C', 'E'};   // + the version byte
const char DUMP_MAGIC[7] = {'B', 'M', 'D', 'U', 'M', 'P', 0};   // + the version byte
constexpr uint32_t MEM_BASE = 0x4000, MEM_END = 0xBFFF;   // what a record and a dump cover
constexpr uint32_t SOUND_LO = 0xB8, SOUND_HI = 0xBC;      // main CPU -> sound CPU ports

void put32(std::ostream& o, uint32_t v) {
    char b[4] = {char(v), char(v >> 8), char(v >> 16), char(v >> 24)};
    o.write(b, 4);
}
void put8(std::ostream& o, uint8_t v) { o.put(char(v)); }

uint32_t hex(const std::string& s, const std::string& what) {
    size_t used = 0;
    unsigned long v = 0;
    try {
        v = std::stoul(s, &used, 16);
    } catch (...) {
        used = 0;
    }
    if (used != s.size() || s.empty()) throw std::runtime_error(what + ": not a hex number: '" + s + "'");
    return uint32_t(v);
}

}  // namespace

std::vector<Region> parse_regions(const std::string& text) {
    std::vector<Region> out;
    std::istringstream in(text);
    std::string line;
    int ln = 0;
    while (std::getline(in, line)) {
        ln++;
        if (auto h = line.find('#'); h != std::string::npos) line.resize(h);
        std::istringstream ls(line);
        std::vector<std::string> w;
        for (std::string x; ls >> x;) w.push_back(x);
        if (w.empty()) continue;
        const std::string at = "regions:" + std::to_string(ln);
        if (w.size() < 3) throw std::runtime_error(at + ": name start end");
        Region r;
        r.name = w[0];
        r.start = hex(w[1], at);
        r.end = hex(w[2], at);
        if (r.end < r.start) throw std::runtime_error(at + ": end before start");
        for (size_t i = 3; i < w.size();) {
            if (w[i] == "mask") {
                i++;
                if (i >= w.size()) throw std::runtime_error(at + ": mask needs A-B");
                for (; i < w.size() && w[i] != "mask" && w[i] != "rep"; i++) {
                    auto dash = w[i].find('-');
                    uint32_t a = hex(w[i].substr(0, dash), at);
                    uint32_t b = dash == std::string::npos ? a : hex(w[i].substr(dash + 1), at);
                    if (b < a) throw std::runtime_error(at + ": mask end before start");
                    r.mask.push_back({a, b});
                }
            } else if (w[i] == "rep") {
                if (i + 4 >= w.size()) throw std::runtime_error(at + ": rep first length stride count");
                uint32_t first = hex(w[i + 1], at), len = hex(w[i + 2], at), stride = hex(w[i + 3], at),
                         count = hex(w[i + 4], at);
                if (len == 0) throw std::runtime_error(at + ": rep length 0");
                for (uint32_t k = 0; k < count; k++) r.mask.push_back({first + k * stride, first + k * stride + len - 1});
                i += 5;
            } else {
                throw std::runtime_error(at + ": unknown word '" + w[i] + "' (mask, rep)");
            }
        }
        for (auto& m : r.mask)
            if (m.first < r.start || m.second > r.end)
                throw std::runtime_error(at + ": mask outside the region");
        out.push_back(std::move(r));
    }
    if (out.empty()) throw std::runtime_error("regions: no regions");
    return out;
}

uint32_t region_crc(const Region& r, const uint8_t* mem, uint32_t base) {
    std::vector<uint8_t> b(mem + (r.start - base), mem + (r.end - base) + 1);
    for (auto& m : r.mask)
        for (uint32_t a = m.first; a <= m.second; a++) b[a - r.start] = 0;
    return crc32(b.data(), b.size());
}

bool DumpSelect::want(uint32_t tick) const {
    if (every != 0 && tick % every == 0) return true;
    for (auto& r : ranges)
        if (tick >= r.first && tick <= r.second) return true;
    return false;
}

std::vector<std::pair<uint32_t, uint32_t>> parse_tick_list(const std::string& s) {
    std::vector<std::pair<uint32_t, uint32_t>> out;
    auto num = [&](const std::string& x) {
        if (x.empty() || x.find_first_not_of("0123456789") != std::string::npos || x.size() > 9)
            throw std::runtime_error("ticks: not a tick number: '" + x + "' (decimal, A-B, comma-separated)");
        return uint32_t(std::stoul(x));
    };
    size_t at = 0;
    while (true) {
        size_t comma = s.find(',', at);
        std::string item = s.substr(at, comma == std::string::npos ? std::string::npos : comma - at);
        size_t dash = item.find('-');
        uint32_t a = num(item.substr(0, dash)), b = dash == std::string::npos ? a : num(item.substr(dash + 1));
        if (b < a) throw std::runtime_error("ticks: '" + item + "' ends before it starts");
        out.push_back({a, b});
        if (comma == std::string::npos) break;
        at = comma + 1;
    }
    return out;
}

uint8_t dump_version(const std::vector<uint32_t>& ticks) {
    for (size_t i = 1; i < ticks.size(); i++)
        if (ticks[i] != ticks[0] + i) return 2;
    return 1;
}

std::vector<std::pair<uint32_t, uint32_t>> parse_raw_list(const std::string& s) {
    std::vector<std::pair<uint32_t, uint32_t>> out;
    size_t at = 0;
    while (true) {
        size_t comma = s.find(',', at);
        std::string item = s.substr(at, comma == std::string::npos ? std::string::npos : comma - at);
        size_t dash = item.find('-');
        uint32_t a = hex(item.substr(0, dash), "--raw"), b = dash == std::string::npos ? a : hex(item.substr(dash + 1), "--raw");
        if (b < a) throw std::runtime_error("--raw: '" + item + "' ends before it starts");
        out.push_back({a, b});
        if (comma == std::string::npos) break;
        at = comma + 1;
    }
    return out;
}

void mask_raw(std::vector<Region>& regions, const std::vector<std::pair<uint32_t, uint32_t>>& raw) {
    for (auto& r : regions)
        for (auto& x : raw) {
            const uint32_t a = std::max(x.first, r.start), b = std::min(x.second, r.end);
            if (a <= b) r.mask.push_back({a, b});
        }
}

int parse_counter_width(const std::string& s) {
    if (s == "1" || s == "byte") return 1;
    if (s == "2" || s == "word") return 2;
    if (s == "4" || s == "long") return 4;
    throw std::runtime_error("--counter-width: byte, word or long (1, 2 or 4), not '" + s + "'");
}

uint32_t read_counter(const uint8_t* mem, uint32_t base, uint32_t addr, int width) {
    uint32_t v = 0;
    for (int i = width - 1; i >= 0; i--) v = v << 8 | mem[addr + uint32_t(i) - base];
    return v;
}

bool counter_lag(uint32_t prev, uint32_t now, int width) {
    uint32_t moved = now - prev;
    if (width < 4) moved &= (1u << (8 * width)) - 1;
    return moved > 1;
}

RtcBcd parse_rtc(const std::string& s) {
    if (s.size() != 12 || s.find_first_not_of("0123456789") != std::string::npos)
        throw std::runtime_error("--rtc: YYMMDDhhmmss, 12 digits");
    auto two = [&](int i) { return uint8_t((s[i] - '0') << 4 | (s[i + 1] - '0')); };
    return {two(0), two(2), two(4), two(6), two(8), two(10)};
}

void set_rtc(Machine& m, const RtcBcd& t) {
    ngpc_rtc_t r{};
    ngpc_get_rtc(m.handle(), &r);
    r.year = t.year;
    r.month = t.month;
    r.day = t.day;
    r.hour = t.hour;
    r.minute = t.minute;
    r.second = t.second;
    r.counter = 0;
    ngpc_set_rtc(m.handle(), &r);
}

Capture::Capture(CaptureConfig cfg) : cfg_(std::move(cfg)) {
    if (cfg_.counter_width != 1 && cfg_.counter_width != 2 && cfg_.counter_width != 4)
        throw std::runtime_error("capture: the counter is 1, 2 or 4 bytes");
    if (cfg_.counter_addr < MEM_BASE || cfg_.counter_addr + uint32_t(cfg_.counter_width) - 1 > MEM_END)
        throw std::runtime_error("capture: the counter is outside 4000-BFFF");
    auto inside = [](uint32_t a, uint32_t n) { return a >= MEM_BASE && a + n - 1 <= MEM_END; };
    if (!inside(cfg_.lever_addr, 1)) throw std::runtime_error("capture: --lever is outside 4000-BFFF");
    if (cfg_.rtc_addr && !inside(*cfg_.rtc_addr, 7)) throw std::runtime_error("capture: --rtc-addr is outside 4000-BFFF");
    if (cfg_.seeds_addr && !inside(*cfg_.seeds_addr, 6)) throw std::runtime_error("capture: --seeds is outside 4000-BFFF");
    for (auto& r : cfg_.regions)
        if (r.start < MEM_BASE || r.end > MEM_END)
            throw std::runtime_error("capture: region " + r.name + " is outside 4000-BFFF");
    for (auto& x : cfg_.raw) {
        if (x.second < x.first || !inside(x.first, x.second - x.first + 1))
            throw std::runtime_error("capture: a --raw range is outside 4000-BFFF");
        raw_bytes_ += x.second - x.first + 1;
    }
    if (raw_bytes_ > 0x1000) throw std::runtime_error("capture: --raw records more than 4096 bytes");
    mask_raw(cfg_.regions, cfg_.raw);
    out_.open(cfg_.out_path, std::ios::binary);
    if (!out_) throw std::runtime_error("capture: cannot write " + cfg_.out_path);
    if (!cfg_.psg_path.empty()) {
        psg_ = std::make_unique<std::ofstream>(cfg_.psg_path);
        if (!*psg_) throw std::runtime_error("capture: cannot write " + cfg_.psg_path);
        *psg_ << "# frame tick cycle kind address value (kind 0 = Z80 OUT port, 1 = Z80 memory write, 2 = main CPU DAC write)\n";
    }
    if (!cfg_.lines_path.empty()) {
        if (cfg_.lines_hi < cfg_.lines_lo) throw std::runtime_error("capture: --lines-range ends before it starts");
        lines_ = std::make_unique<std::ofstream>(cfg_.lines_path);
        if (!*lines_) throw std::runtime_error("capture: cannot write " + cfg_.lines_path);
        *lines_ << "# frame tick line cycle pc address value (main CPU and micro-DMA writes to " << std::hex
                << std::uppercase << cfg_.lines_lo << "-" << cfg_.lines_hi << std::dec
                << "; line = raster line, cycle = cycles into it; a DMA write's pc is its source address)\n";
    }
}

Capture::~Capture() = default;

void Capture::write_header() {
    nlohmann::json j;
    const uint8_t version = cfg_.raw.empty() ? 2 : 3;
    j["version"] = version;
    j["rom_sha1"] = cfg_.rom_sha1;
    j["counter_width"] = cfg_.counter_width;
    j["tick_pc"] = cfg_.tick_pc;
    j["reset_pc"] = cfg_.reset_pc;
    j["source"] = cfg_.source;
    auto opt = [](const std::optional<uint32_t>& a) { return a ? nlohmann::json(*a) : nlohmann::json(nullptr); };
    j["fields"] = {{"lever", cfg_.lever_addr}, {"rtc", opt(cfg_.rtc_addr)}, {"seeds", opt(cfg_.seeds_addr)},
                   {"counter", cfg_.counter_addr}};
    j["regions"] = nlohmann::json::array();
    for (auto& r : cfg_.regions) {
        nlohmann::json m = nlohmann::json::array();
        for (auto& x : r.mask) m.push_back({x.first, x.second});
        j["regions"].push_back({{"name", r.name}, {"start", r.start}, {"end", r.end}, {"mask", m}});
    }
    if (version >= 3) {
        j["raw"] = nlohmann::json::array();
        for (auto& x : cfg_.raw) j["raw"].push_back({x.first, x.second});
    }
    std::string s = j.dump();
    out_.write(TRACE_MAGIC, 7);
    put8(out_, version);
    put32(out_, uint32_t(s.size()));
    out_ << s;
    header_written_ = true;
}

void Capture::attach(Machine& m) {
    uint32_t bps[2] = {cfg_.tick_pc, cfg_.reset_pc};
    ngpc_set_breakpoints(m.handle(), bps, 2);
    ngpc_set_write_log(m.handle(), SOUND_LO, SOUND_HI);
    wlog_seen_ = 0;
    apu_seen_ = ngpc_apu_write_count(m.handle());
    if (lines_) ngpc_set_event_log(m.handle(), cfg_.lines_lo, cfg_.lines_hi);   // arming restarts its count
    elog_seen_ = 0;
    if (!header_written_) write_header();
}

void Capture::drain(Machine& m) {
    // the core keeps the most recent writes in a ring and the true total: read what is new, fail on a drop
    uint64_t total = ngpc_write_log_count(m.handle());
    if (total > wlog_seen_) {
        uint64_t n = total - wlog_seen_;
        std::vector<ngpc_write_t> w(n);
        uint32_t got = ngpc_get_write_log(m.handle(), w.data(), uint32_t(n));
        if (got != n) throw std::runtime_error("capture: the core's write log dropped sound port writes");
        for (auto& x : w) {
            if (x.addr == 0xBC) bc_latest_ = x.value;
            else if (x.addr == 0xBA) sound_.push_back({0xBC, bc_latest_});
            else if (x.addr == 0xB8) sound_.push_back({0xB8, x.value});
        }
        wlog_seen_ = total;
    }
    if (psg_) {
        uint64_t atotal = ngpc_apu_write_count(m.handle());
        if (atotal > apu_seen_) {
            uint64_t n = atotal - apu_seen_;
            std::vector<ngpc_apu_write_t> w(n);
            uint32_t got = ngpc_get_apu_writes(m.handle(), w.data(), uint32_t(n));
            if (got != n) throw std::runtime_error("capture: the core's APU log dropped writes (more than 4096 in a frame)");
            for (auto& x : w)
                *psg_ << m.frame() << ' ' << tick_ << ' ' << x.cycle << ' ' << int(x.kind) << ' ' << std::hex
                      << x.address << ' ' << int(x.value) << std::dec << '\n';
            apu_seen_ = atotal;
        }
    }
    if (lines_) {
        uint64_t etotal = ngpc_event_log_count(m.handle());
        if (etotal > elog_seen_) {
            uint64_t n = etotal - elog_seen_;
            std::vector<ngpc_event_t> e(n);
            uint32_t got = ngpc_get_event_log(m.handle(), e.data(), uint32_t(n));
            if (got != n) throw std::runtime_error("capture: the core's event log dropped video writes (more than 4096 in a frame)");
            for (auto& x : e)
                if (x.type == NGPC_EVENT_WRITE)
                    *lines_ << m.frame() << ' ' << tick_ << ' ' << x.scanline << ' ' << x.cycle << ' ' << std::hex
                            << x.pc << ' ' << x.addr << ' ' << int(x.value) << std::dec << '\n';
            elog_seen_ = etotal;
        }
    }
}

void Capture::emit(Machine& m) {
    drain(m);
    Bytes mem = m.read(MEM_BASE, MEM_END - MEM_BASE + 1);
    auto at = [&](uint32_t a) { return mem[a - MEM_BASE]; };
    const uint64_t frame = m.frame();
    uint8_t flags = 0;
    if (pending_reset_) {
        flags |= 1;
        tick_ = 0;
        seen_reset_ = true;
        run_++;
        pending_reset_ = false;
        pending_state_ = false;
    } else if (pending_state_) {
        // the first record after a `from STATE`: a run that starts from a loaded state, not a reset
        flags |= 4;
        tick_ = 0;
        run_++;
        state_runs_++;
        pending_state_ = false;
    } else if (nrecords_ > 0) {
        tick_++;
    }
    // lag: more than one VBlank since the previous record, by the game's own VBlank counter (the
    // core's frame number counts slices that do not start at VBlank, so it cannot tell)
    const uint32_t counter = read_counter(mem.data(), MEM_BASE, cfg_.counter_addr, cfg_.counter_width);
    if (have_prev_ && !(flags & 5) && counter_lag(prev_counter_, counter, cfg_.counter_width)) flags |= 2;
    // the main CPU's stack pointer: which wait loop (which call chain) the tick PC was reached from
    ngpc_cpu_t cpu;
    ngpc_get_cpu(m.handle(), &cpu);
    const uint32_t xsp = cpu.regs[NGPC_XSP];
    prev_counter_ = counter;
    have_prev_ = true;

    put32(out_, tick_);
    put32(out_, uint32_t(frame));
    put8(out_, (flags & 1) ? 0 : at(cfg_.lever_addr));
    put8(out_, flags);
    for (int i = 0; i < 7; i++) put8(out_, cfg_.rtc_addr ? at(*cfg_.rtc_addr + i) : 0);
    for (int i = 0; i < 6; i++) put8(out_, cfg_.seeds_addr ? at(*cfg_.seeds_addr + i) : 0);
    put32(out_, counter);
    put8(out_, uint8_t(std::min<size_t>(sound_.size(), 255)));
    put32(out_, xsp);
    for (auto& r : cfg_.regions) put32(out_, region_crc(r, mem.data(), MEM_BASE));
    for (auto& x : cfg_.raw)
        for (uint32_t a = x.first; a <= x.second; a++) put8(out_, at(a));
    for (size_t i = 0; i < sound_.size() && i < 255; i++) {
        put8(out_, sound_[i].first);
        put8(out_, sound_[i].second);
    }
    sound_.clear();
    nrecords_++;

    if (cfg_.dump.any()) {
        if (dump_run_ != run_) {   // a new run: keep only the last one's ticks
            dump_.clear();
            dump_ticks_.clear();
            dump_xsp_.clear();
            dump_run_ = run_;
        }
        if (cfg_.dump.want(tick_)) {
            dump_.insert(dump_.end(), mem.begin(), mem.end());
            dump_ticks_.push_back(tick_);
            dump_xsp_.push_back(xsp);
        }
    }
}

void Capture::on_break(Machine& m, uint32_t pc) {
    if (pc == cfg_.reset_pc) {
        pending_reset_ = true;
        drain(m);
        sound_.clear();   // writes before the reset belong to no tick of the new run
    }
    if (pc == cfg_.tick_pc) emit(m);
}

void Capture::state_start(Machine& m) {
    drain(m);
    sound_.clear();   // writes logged before the load belong to no tick of the new run
    pending_reset_ = false;
    pending_state_ = true;
}

void Capture::end_frame(Machine& m) { drain(m); }

void Capture::finish(Machine& m) {
    drain(m);
    out_.flush();
    if (cfg_.dump.any() && !cfg_.dump_path.empty()) {
        std::ofstream d(cfg_.dump_path, std::ios::binary);
        if (!d) throw std::runtime_error("capture: cannot write " + cfg_.dump_path);
        const uint8_t version = dump_version(dump_ticks_);
        nlohmann::json j{{"version", version}, {"first_tick", dump_ticks_.empty() ? 0 : dump_ticks_.front()},
                         {"count", dump_ticks_.size()}, {"ticks", dump_ticks_}, {"run", run_}, {"base", MEM_BASE},
                         {"rom_sha1", cfg_.rom_sha1}, {"xsp", dump_xsp_}};
        std::string s = j.dump();
        d.write(DUMP_MAGIC, 7);
        put8(d, version);
        put32(d, uint32_t(s.size()));
        d << s;
        d.write(reinterpret_cast<const char*>(dump_.data()), std::streamsize(dump_.size()));
    }
    if (psg_) psg_->flush();
    if (lines_) lines_->flush();
}

}  // namespace unitron::play
