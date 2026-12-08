// unitron play calls: each call of one routine while a route plays, with the machine at its entry and
// at its matching return, for golden tests of a routine in a port (feed it the entry, compare with the
// return). docs/play.md, "Calls", has the format.
#pragma once
#include <cstdint>
#include <fstream>
#include <string>
#include <vector>

#include "bytes.hpp"
#include "capture.hpp"

namespace unitron::play {

struct CallsConfig {
    uint32_t entry_pc = 0;
    uint32_t max = 100;                          // calls recorded (later ones are ignored)
    uint32_t stack_bytes = 16;                   // bytes above the return address at entry (stack arguments)
    uint32_t mem_lo = 0x4000, mem_hi = 0xBFFF;   // memory saved at entry and at return
    std::string out_path, rom_sha1, source;
};

constexpr uint8_t CALLS_VERSION = 1;
// The bytes of a record before its stack bytes: index, flags, frames, return PC, registers and SR.
constexpr size_t CALL_FIXED_SIZE = 4 + 4 + 4 + 4 + 4 + 2 * (8 * 4 + 4);

// Which pending call a stop at `pc` with stack pointer `xsp` returns from: among the calls whose return
// address is pc and whose entry XSP is below xsp, the innermost (the highest entry XSP). -1 = none.
struct PendingCall {
    uint32_t index, ret_pc, xsp;
};
int matching_return(const std::vector<PendingCall>& pending, uint32_t pc, uint32_t xsp);

class Calls : public Watcher {
public:
    explicit Calls(CallsConfig cfg);
    void attach(Machine& m) override;
    void on_break(Machine& m, uint32_t pc) override;
    bool is_break_pc(uint32_t pc) const override;
    void end_frame(Machine&) override {}
    void finish(Machine& m) override;

    uint32_t calls() const { return uint32_t(recs_.size()); }
    uint32_t returned() const;

private:
    struct Rec {
        uint32_t flags = 0;   // bit 0 returned, bit 1 abandoned (an outer call returned first)
        uint32_t frame_in = 0, frame_out = 0, ret_pc = 0;
        uint32_t regs_in[8] = {}, regs_out[8] = {};
        uint32_t sr_in = 0, sr_out = 0;
        Bytes stack, mem_in, mem_out;
    };
    void arm(Machine& m);

    CallsConfig cfg_;
    std::vector<Rec> recs_;
    std::vector<PendingCall> pending_;
};

}  // namespace unitron::play
