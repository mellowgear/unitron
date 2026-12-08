// unitron play bmtrace: read the files play capture writes (.bmtrace, .bmdump; docs/play.md, "Capture")
// and compare two of them, typically the original's capture with a port's. Every version is read.
#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "bytes.hpp"

namespace unitron::play {

struct TraceRecord {
    uint32_t tick = 0, frame = 0, counter = 0, xsp = 0;
    uint8_t lever = 0, flags = 0;
    Bytes rtc, seeds;                                   // 7 and 6 bytes
    std::vector<uint32_t> hash;                         // one per region
    Bytes raw;                                          // version 3: the bytes of the header's raw ranges
    std::vector<std::pair<uint8_t, uint8_t>> sound;     // (port, value)
};

struct TraceFile {
    int version = 0, counter_width = 4;
    std::string source;
    uint32_t tick_pc = 0;
    std::vector<std::string> regions;
    std::vector<std::pair<uint32_t, uint32_t>> raw;     // version 3: the --raw ranges (inclusive)
    std::vector<TraceRecord> records;
};
// Throws std::runtime_error naming the file on a bad or truncated file.
TraceFile read_bmtrace(const Bytes& b, const std::string& path);

struct DumpFile {
    int version = 0;
    uint32_t base = 0x4000, size = 0x8000;   // bytes per block
    std::vector<uint32_t> ticks;             // the tick of each block (version 1: first_tick + i)
    Bytes data;
    const uint8_t* tick_mem(uint32_t tick) const;   // nullptr when the tick was not dumped
};
DumpFile read_bmdump(const Bytes& b, const std::string& path);

// The reports. `names` (read_names) labels addresses as NAME+offset (up to 0x40 past a name).
std::string bmtrace_info(const TraceFile& t, const std::string& path);
std::string bmtrace_ticks(const TraceFile& t, size_t first, size_t count);
std::string bmtrace_diff(const TraceFile& a, const TraceFile& b);
std::string bmdump_bytes(const DumpFile& a, const DumpFile& b, uint32_t tick, uint32_t lo, uint32_t hi,
                         const std::map<uint32_t, std::string>& names);

}  // namespace unitron::play
