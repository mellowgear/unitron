// unitron play capture: one record per logic tick of a game, for comparing a port with the original.
// A tick is "the CPU arrived at --tick-pc" (a PC breakpoint, so the record is the state just before
// that instruction runs). Each record holds CRC-32s of named memory regions, a few raw fields, and the
// sound command bytes the main CPU sent during the tick. docs/play.md, "Capture", has the formats.
#pragma once
#include <cstdint>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "bytes.hpp"

namespace unitron::play {

class Machine;

struct Region {
    std::string name;
    uint32_t start = 0, end = 0;                        // inclusive
    std::vector<std::pair<uint32_t, uint32_t>> mask;    // inclusive ranges, zeroed before hashing
};

// Region file: one region per line, `name start end [mask A-B ...] [rep first length stride count]`,
// hex, `#` comments. Throws with the line number on a bad line.
std::vector<Region> parse_regions(const std::string& text);

// CRC-32 (zlib) of the region's bytes with every masked byte replaced by 0. `mem` holds `base..`.
uint32_t region_crc(const Region& r, const uint8_t* mem, uint32_t base);

// The game's frame counter is 1, 2 or 4 bytes wide (--counter-width byte|word|long, or 1|2|4; throws on
// anything else). read_counter reads it little-endian from `mem` (which holds `base..`); counter_lag says
// whether it moved by more than 1 between two records, counting modulo its width (a byte that wraps from
// 0xFF to 0x00 moved by 1).
int parse_counter_width(const std::string& s);
uint32_t read_counter(const uint8_t* mem, uint32_t base, uint32_t addr, int width);
bool counter_lag(uint32_t prev, uint32_t now, int width);

// The newest .bmtrace format version (the last byte of the magic) and the bytes of a record before its
// hashes: tick, frame, lever, flags, rtc, seeds, counter, nsound, then xsp from version 2 on. A capture
// writes version 2, or version 3 when it records raw bytes (--raw: the header's `raw` ranges, their
// bytes after the hashes of each record).
constexpr uint8_t TRACE_VERSION = 3;
constexpr size_t record_fixed_size(int version) { return version >= 2 ? 32 : 28; }

// Which ticks of the last run go to the .bmdump: the union of ranges A..B (--dump A-B, --dump-ticks
// LIST) and every tick that is a multiple of `every` (--dump-every N; 0 = none). Decimal ticks.
struct DumpSelect {
    std::vector<std::pair<uint32_t, uint32_t>> ranges;   // inclusive
    uint32_t every = 0;
    bool any() const { return every != 0 || !ranges.empty(); }
    bool want(uint32_t tick) const;
};
// --dump-ticks LIST: comma-separated ticks and ranges, `0,60,120-125`. Throws on anything else.
std::vector<std::pair<uint32_t, uint32_t>> parse_tick_list(const std::string& s);
// The .bmdump version for these dumped ticks: 1 when they are consecutive (the layout version 1
// readers know: first_tick + i), 2 when not (only the `ticks` list says which tick a block is).
uint8_t dump_version(const std::vector<uint32_t>& ticks);
// --raw LIST: comma-separated hex addresses and ranges, `5D2A-5D2D,574C-574D`. Throws on anything else.
std::vector<std::pair<uint32_t, uint32_t>> parse_raw_list(const std::string& s);
// Adds every raw range's part inside each region to the region's mask (a raw byte is left out of the
// hashes: the record carries it as it is).
void mask_raw(std::vector<Region>& regions, const std::vector<std::pair<uint32_t, uint32_t>>& raw);

struct CaptureConfig {
    uint32_t tick_pc = 0, reset_pc = 0;
    uint32_t lever_addr = 0, counter_addr = 0;                 // raw fields of a record
    std::optional<uint32_t> rtc_addr, seeds_addr;              // absent: the field is written as zeros
    int counter_width = 4;                                                     // bytes at counter_addr
    std::vector<Region> regions;
    std::vector<std::pair<uint32_t, uint32_t>> raw;      // --raw: bytes recorded as they are (inclusive ranges)
    DumpSelect dump;                                     // ticks of the last run -> .bmdump
    std::string out_path, dump_path, psg_path;
    std::string lines_path;                               // --lines: video writes with their raster line
    uint32_t lines_lo = 0x8000, lines_hi = 0x83FF;        // --lines-range
    std::string rom_sha1, source;
};

// A clock time to set at boot, as BCD bytes. parse_rtc takes YYMMDDhhmmss and throws on anything else.
struct RtcBcd { uint8_t year, month, day, hour, minute, second; };
RtcBcd parse_rtc(const std::string& s);
void set_rtc(Machine& m, const RtcBcd& t);

// What Machine::step drives while it stops on PC breakpoints (play capture, play calls): the
// machine runs the same game, the watcher reads it at each breakpoint.
class Watcher {
public:
    virtual ~Watcher() = default;
    virtual void attach(Machine& m) = 0;                  // arm breakpoints and logs
    virtual void on_break(Machine& m, uint32_t pc) = 0;   // the CPU is about to run pc, a break PC
    virtual bool is_break_pc(uint32_t pc) const = 0;
    virtual void end_frame(Machine& m) = 0;               // after each frame
    virtual void finish(Machine& m) = 0;                  // flush the files
    // a route's `from STATE` loaded a saved state into m (before attach): the run goes on from there
    virtual void state_start(Machine&) {}
};

class Capture : public Watcher {
public:
    explicit Capture(CaptureConfig cfg);
    ~Capture() override;

    void attach(Machine& m) override;                  // arm breakpoints and the write logs
    void on_break(Machine& m, uint32_t pc) override;   // called by Machine when a capture breakpoint hits
    bool is_break_pc(uint32_t pc) const override { return pc == cfg_.tick_pc || pc == cfg_.reset_pc; }
    void end_frame(Machine& m) override;               // called by Machine after each frame
    void finish(Machine& m) override;                  // flush the files
    // the next record starts a run from a loaded state: tick 0, flag bit 2 (docs/play.md, "Capture")
    void state_start(Machine& m) override;

    uint64_t records() const { return nrecords_; }
    uint64_t runs() const { return run_; }               // runs started: resets and state starts
    uint64_t resets() const { return run_ - state_runs_; }
    uint64_t state_starts() const { return state_runs_; }

private:
    void drain(Machine& m);
    void emit(Machine& m);
    void write_header();

    CaptureConfig cfg_;
    std::ofstream out_;
    std::unique_ptr<std::ofstream> psg_, lines_;
    bool header_written_ = false;
    bool pending_reset_ = false;   // passed reset_pc since the last record
    bool pending_state_ = false;   // a state was loaded since the last record
    bool seen_reset_ = false;      // the run has had a reset (tick numbering is valid)
    uint32_t tick_ = 0;
    uint64_t run_ = 0;             // runs started: resets and state starts
    uint64_t state_runs_ = 0;      // of them, state starts
    uint64_t nrecords_ = 0;
    uint32_t raw_bytes_ = 0;       // bytes of the --raw ranges, in each record
    uint32_t prev_counter_ = 0;
    bool have_prev_ = false;
    uint8_t bc_latest_ = 0;
    uint64_t wlog_seen_ = 0, apu_seen_ = 0, elog_seen_ = 0;
    std::vector<std::pair<uint8_t, uint8_t>> sound_;   // events of the tick in progress
    // dump of the current run's ticks that cfg_.dump selects
    Bytes dump_;
    std::vector<uint32_t> dump_ticks_;   // the tick of each dumped block
    uint64_t dump_run_ = 0;
    std::vector<uint32_t> dump_xsp_;   // XSP of each dumped tick
};

}  // namespace unitron::play
