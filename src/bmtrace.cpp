#include "bmtrace.hpp"

#include <cstring>
#include <sstream>
#include <stdexcept>

#include <nlohmann/json.hpp>

#include "capture.hpp"

namespace unitron::play {

namespace {

uint32_t u32(const Bytes& b, size_t at) {
    return uint32_t(b[at] | b[at + 1] << 8 | b[at + 2] << 16 | uint32_t(b[at + 3]) << 24);
}

std::string hx(uint32_t v, int w) {
    std::ostringstream o;
    o << std::hex << std::uppercase;
    o.width(w);
    o.fill('0');
    o << v;
    return o.str();
}

std::string hexbytes(const Bytes& b) {
    std::string s;
    for (uint8_t x : b) s += hx(x, 2);
    return s;
}

nlohmann::json header(const Bytes& b, const std::string& path, size_t& at) {
    if (b.size() < 12) throw std::runtime_error(path + ": truncated header");
    uint32_t n = u32(b, 8);
    if (b.size() < 12 + size_t(n)) throw std::runtime_error(path + ": truncated header");
    at = 12 + n;
    try {
        return nlohmann::json::parse(b.begin() + 12, b.begin() + 12 + n);
    } catch (std::exception&) {
        throw std::runtime_error(path + ": the header is not JSON");
    }
}

}  // namespace

TraceFile read_bmtrace(const Bytes& b, const std::string& path) {
    if (b.size() < 8 || std::memcmp(b.data(), "BMTRACE", 7) != 0 || b[7] < 1 || b[7] > TRACE_VERSION)
        throw std::runtime_error(path + ": not a .bmtrace file (version 1 to " + std::to_string(TRACE_VERSION) + ")");
    TraceFile t;
    t.version = b[7];
    size_t at = 0;
    auto h = header(b, path, at);
    t.counter_width = h.value("counter_width", 4);
    t.source = h.value("source", "");
    t.tick_pc = h.value("tick_pc", 0u);
    for (auto& r : h["regions"]) t.regions.push_back(r["name"].get<std::string>());
    size_t nraw = 0;
    if (t.version >= 3 && h.contains("raw"))
        for (auto& x : h["raw"]) {
            t.raw.push_back({x[0].get<uint32_t>(), x[1].get<uint32_t>()});
            if (t.raw.back().second < t.raw.back().first) throw std::runtime_error(path + ": a raw range ends before it starts");
            nraw += t.raw.back().second - t.raw.back().first + 1;
        }
    const size_t fixed = record_fixed_size(t.version), nreg = t.regions.size();
    while (at < b.size()) {
        if (b.size() - at < fixed + 4 * nreg) throw std::runtime_error(path + ": truncated record " + std::to_string(t.records.size()));
        TraceRecord r;
        r.tick = u32(b, at);
        r.frame = u32(b, at + 4);
        r.lever = b[at + 8];
        r.flags = b[at + 9];
        r.rtc.assign(b.begin() + long(at) + 10, b.begin() + long(at) + 17);
        r.seeds.assign(b.begin() + long(at) + 17, b.begin() + long(at) + 23);
        r.counter = u32(b, at + 23);
        const uint8_t nsound = b[at + 27];
        if (t.version >= 2) r.xsp = u32(b, at + 28);
        at += fixed;
        for (size_t k = 0; k < nreg; k++, at += 4) r.hash.push_back(u32(b, at));
        if (b.size() - at < nraw) throw std::runtime_error(path + ": truncated record " + std::to_string(t.records.size()));
        r.raw.assign(b.begin() + long(at), b.begin() + long(at + nraw));
        at += nraw;
        if (b.size() - at < 2 * size_t(nsound)) throw std::runtime_error(path + ": truncated record " + std::to_string(t.records.size()));
        for (int k = 0; k < nsound; k++, at += 2) r.sound.push_back({b[at], b[at + 1]});
        t.records.push_back(std::move(r));
    }
    return t;
}

const uint8_t* DumpFile::tick_mem(uint32_t tick) const {
    for (size_t i = 0; i < ticks.size(); i++)
        if (ticks[i] == tick) return data.data() + i * size;
    return nullptr;
}

DumpFile read_bmdump(const Bytes& b, const std::string& path) {
    if (b.size() < 8 || std::memcmp(b.data(), "BMDUMP\0", 7) != 0 || b[7] < 1 || b[7] > 2)
        throw std::runtime_error(path + ": not a .bmdump file (version 1 or 2)");
    DumpFile d;
    d.version = b[7];
    size_t at = 0;
    auto h = header(b, path, at);
    d.base = h.value("base", 0x4000u);
    const uint32_t count = h.value("count", 0u);
    if (h.contains("ticks")) {
        for (auto& x : h["ticks"]) d.ticks.push_back(x.get<uint32_t>());
    } else {
        for (uint32_t i = 0; i < count; i++) d.ticks.push_back(h.value("first_tick", 0u) + i);
    }
    if (d.ticks.size() != count) throw std::runtime_error(path + ": `ticks` does not have `count` entries");
    if (b.size() - at != size_t(count) * d.size) throw std::runtime_error(path + ": the size is not count x 0x8000");
    d.data.assign(b.begin() + long(at), b.end());
    return d;
}

std::string bmtrace_info(const TraceFile& t, const std::string& path) {
    std::ostringstream o;
    size_t runs = 0, lag = 0, sounds = 0;
    std::map<uint32_t, size_t> xsp;
    for (auto& r : t.records) {
        runs += (r.flags & 5) != 0;   // a reset or a state start
        lag += (r.flags >> 1) & 1;
        sounds += r.sound.size();
        xsp[r.xsp]++;
    }
    o << path << ": " << t.records.size() << " records, " << runs << " runs, " << lag << " lag ticks, " << sounds
      << " sound events\n";
    o << "  version " << t.version << ", counter width " << t.counter_width << ", source " << t.source << ", tick_pc "
      << hx(t.tick_pc, 6) << ", regions " << t.regions.size() << "\n";
    if (!t.raw.empty()) {
        o << "  raw:";
        for (auto& x : t.raw) o << " " << hx(x.first, 4) << (x.second == x.first ? "" : "-" + hx(x.second, 4));
        o << "\n";
    }
    if (!t.records.empty()) {
        auto& r = t.records.front();
        o << "  record 0: tick " << r.tick << " frame " << r.frame << " flags " << int(r.flags) << " rtc " << hexbytes(r.rtc)
          << " seeds " << hexbytes(r.seeds) << " counter " << r.counter << "\n";
        auto& l = t.records.back();
        o << "  last: tick " << l.tick << " frame " << l.frame << "\n";
    }
    // VBlanks per tick, by the counter, modulo its width
    std::map<uint32_t, size_t> hist;
    for (size_t i = 1; i < t.records.size(); i++) {
        if (t.records[i].flags & 5) continue;
        uint32_t d = t.records[i].counter - t.records[i - 1].counter;
        if (t.counter_width < 4) d &= (1u << (8 * t.counter_width)) - 1;
        hist[d]++;
    }
    o << "  VBlanks per tick:";
    const char* sep = " ";
    for (auto& [k, v] : hist) {
        o << sep << k << ": " << v;
        sep = ", ";
    }
    o << "\n";
    if (t.version >= 2) {
        o << "  XSP at the tick PC:";
        for (auto& [k, v] : xsp) o << " " << hx(k, 6) << " x" << v;
        o << "\n";
    }
    return o.str();
}

std::string bmtrace_ticks(const TraceFile& t, size_t first, size_t count) {
    std::ostringstream o;
    for (size_t i = first; i < t.records.size() && i < first + count; i++) {
        auto& r = t.records[i];
        o << "tick " << r.tick << " frame " << r.frame << " lever " << hx(r.lever, 2) << " flags " << int(r.flags)
          << " seeds " << hexbytes(r.seeds) << " counter " << r.counter;
        if (t.version >= 2) o << " xsp " << hx(r.xsp, 6);
        if (!r.raw.empty()) o << " raw " << hexbytes(r.raw);
        for (auto& s : r.sound) o << " " << hx(s.first, 2) << ":" << hx(s.second, 2);
        o << "\n";
    }
    return o.str();
}

std::string bmtrace_diff(const TraceFile& a, const TraceFile& b) {
    if (a.regions != b.regions) throw std::runtime_error("the two traces have different region lists");
    std::ostringstream o;
    const size_t n = std::min(a.records.size(), b.records.size());
    if (a.records.size() != b.records.size())
        o << "record counts differ: " << a.records.size() << " vs " << b.records.size() << " (comparing the first " << n << ")\n";
    std::vector<std::string> fields = {"lever", "flags", "rtc", "seeds", "counter", "sound"};
    if (a.version >= 2 && b.version >= 2) fields.push_back("xsp");
    // raw bytes: one field per range, when both traces record the same ranges
    std::vector<std::string> raw_names;
    if (!a.raw.empty() && a.raw == b.raw)
        for (auto& x : a.raw) raw_names.push_back("raw " + hx(x.first, 4) + (x.second == x.first ? "" : "-" + hx(x.second, 4)));
    fields.insert(fields.end(), raw_names.begin(), raw_names.end());
    std::vector<std::string> names = fields;
    names.insert(names.end(), a.regions.begin(), a.regions.end());
    std::map<std::string, size_t> first;
    for (size_t i = 0; i < n; i++) {
        auto& x = a.records[i];
        auto& y = b.records[i];
        auto note = [&](const std::string& k, bool differs) {
            if (differs && !first.count(k)) first[k] = i;
        };
        note("lever", x.lever != y.lever);
        note("flags", x.flags != y.flags);
        note("rtc", x.rtc != y.rtc);
        note("seeds", x.seeds != y.seeds);
        note("counter", x.counter != y.counter);
        note("sound", x.sound != y.sound);
        if (a.version >= 2 && b.version >= 2) note("xsp", x.xsp != y.xsp);
        for (size_t k = 0, off = 0; k < raw_names.size(); k++) {
            const size_t len = a.raw[k].second - a.raw[k].first + 1;
            note(raw_names[k], !std::equal(x.raw.begin() + long(off), x.raw.begin() + long(off + len), y.raw.begin() + long(off)));
            off += len;
        }
        for (size_t k = 0; k < a.regions.size(); k++) note(a.regions[k], x.hash[k] != y.hash[k]);
    }
    if (first.empty()) {
        o << "no difference in " << n << " records\n";
        return o.str();
    }
    std::vector<std::pair<size_t, std::string>> order;
    for (auto& name : names)
        if (first.count(name)) order.push_back({first[name], name});
    std::stable_sort(order.begin(), order.end(), [](auto& p, auto& q) { return p.first < q.first; });
    auto pad = [](const std::string& s) { return s.size() >= 10 ? s : s + std::string(10 - s.size(), ' '); };
    for (auto& [i, name] : order)
        o << pad(name) << " first differs at record " << i << " (run tick " << a.records[i].tick << ", frame "
          << a.records[i].frame << ")\n";
    for (auto& name : names)
        if (!first.count(name)) o << pad(name) << " same\n";
    return o.str();
}

std::string bmdump_bytes(const DumpFile& a, const DumpFile& b, uint32_t tick, uint32_t lo, uint32_t hi,
                         const std::map<uint32_t, std::string>& names) {
    auto mem = [&](const DumpFile& d, const char* which) {
        const uint8_t* m = d.tick_mem(tick);
        if (!m) throw std::runtime_error(std::string("tick ") + std::to_string(tick) + " is not in " + which);
        return m;
    };
    const uint8_t *ma = mem(a, "the first dump"), *mb = mem(b, "the second dump");
    if (lo < a.base || hi >= a.base + a.size || hi < lo) throw std::runtime_error("the range is outside the dump");
    std::ostringstream o;
    size_t n = 0;
    for (uint32_t addr = lo; addr <= hi; addr++) {
        const uint8_t x = ma[addr - a.base], y = mb[addr - a.base];
        if (x == y) continue;
        std::string label;
        auto it = names.upper_bound(addr);
        if (it != names.begin()) {
            --it;
            if (addr - it->first <= 0x40) label = " " + it->second + (addr == it->first ? "" : "+" + std::to_string(addr - it->first));
        }
        o << "0x" << hx(addr, 4) << label << ": A " << hx(x, 2) << " B " << hx(y, 2) << "\n";
        n++;
    }
    o << n << " bytes differ\n";
    return o.str();
}

}  // namespace unitron::play
