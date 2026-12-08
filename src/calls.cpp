#include "calls.hpp"

#include <algorithm>
#include <stdexcept>

#include <nlohmann/json.hpp>

#include "ngpc_core.h"
#include "play.hpp"

namespace unitron::play {

namespace {

const char CALLS_MAGIC[8] = {'B', 'M', 'C', 'A', 'L', 'L', 'S', char(CALLS_VERSION)};

void put32(std::ostream& o, uint32_t v) {
    char b[4] = {char(v), char(v >> 8), char(v >> 16), char(v >> 24)};
    o.write(b, 4);
}

void put_bytes(std::ostream& o, const Bytes& b) {
    o.write(reinterpret_cast<const char*>(b.data()), std::streamsize(b.size()));
}

}  // namespace

int matching_return(const std::vector<PendingCall>& pending, uint32_t pc, uint32_t xsp) {
    int best = -1;
    for (size_t i = 0; i < pending.size(); i++) {
        const PendingCall& p = pending[i];
        if (p.ret_pc == pc && p.xsp < xsp && (best < 0 || p.xsp > pending[size_t(best)].xsp)) best = int(i);
    }
    return best;
}

Calls::Calls(CallsConfig cfg) : cfg_(std::move(cfg)) {
    if (cfg_.mem_hi < cfg_.mem_lo || cfg_.mem_hi > 0xFFFFFF) throw std::runtime_error("calls: bad memory range");
    if (cfg_.max == 0) throw std::runtime_error("calls: --max 0");
}

bool Calls::is_break_pc(uint32_t pc) const {
    if (pc == cfg_.entry_pc) return recs_.size() < cfg_.max;
    for (auto& p : pending_)
        if (p.ret_pc == pc) return true;
    return false;
}

void Calls::arm(Machine& m) {
    std::vector<uint32_t> bps;
    if (recs_.size() < cfg_.max) bps.push_back(cfg_.entry_pc);
    for (auto& p : pending_)
        if (std::find(bps.begin(), bps.end(), p.ret_pc) == bps.end()) bps.push_back(p.ret_pc);
    ngpc_set_breakpoints(m.handle(), bps.data(), uint32_t(bps.size()));
}

void Calls::attach(Machine& m) {
    pending_.clear();   // a new `from` starts a new machine: calls still open never return
    for (auto& r : recs_)
        if (!(r.flags & 3)) r.flags |= 2;
    arm(m);
}

uint32_t Calls::returned() const {
    uint32_t n = 0;
    for (auto& r : recs_) n += r.flags & 1;
    return n;
}

void Calls::on_break(Machine& m, uint32_t pc) {
    ngpc_cpu_t cpu{};
    ngpc_get_cpu(m.handle(), &cpu);
    const uint32_t xsp = cpu.regs[NGPC_XSP];
    bool changed = false;
    // a return first: a routine may return to its own entry (a loop of calls)
    int k = matching_return(pending_, pc, xsp);
    if (k >= 0) {
        const PendingCall done = pending_[size_t(k)];
        Rec& r = recs_[done.index];
        r.flags |= 1;
        r.frame_out = uint32_t(m.frame());
        for (int i = 0; i < 8; i++) r.regs_out[i] = cpu.regs[i];
        r.sr_out = cpu.sr_raw;
        r.mem_out = m.read(cfg_.mem_lo, cfg_.mem_hi - cfg_.mem_lo + 1);
        // calls entered after this one and still open were left without a return (the stack was unwound)
        std::vector<PendingCall> keep;
        for (auto& p : pending_) {
            if (p.index == done.index) continue;
            if (p.xsp < done.xsp) {
                recs_[p.index].flags |= 2;
                continue;
            }
            keep.push_back(p);
        }
        pending_.swap(keep);
        changed = true;
    }
    if (pc == cfg_.entry_pc && recs_.size() < cfg_.max) {
        Rec r;
        r.frame_in = uint32_t(m.frame());
        for (int i = 0; i < 8; i++) r.regs_in[i] = cpu.regs[i];
        r.sr_in = cpu.sr_raw;
        Bytes top = m.read(xsp, 4 + cfg_.stack_bytes);
        r.ret_pc = uint32_t(top[0] | top[1] << 8 | top[2] << 16 | uint32_t(top[3]) << 24) & 0xFFFFFF;
        r.stack.assign(top.begin() + 4, top.end());
        r.mem_in = m.read(cfg_.mem_lo, cfg_.mem_hi - cfg_.mem_lo + 1);
        pending_.push_back({uint32_t(recs_.size()), r.ret_pc, xsp});
        recs_.push_back(std::move(r));
        changed = true;
    }
    if (changed) arm(m);
}

void Calls::finish(Machine&) {
    std::ofstream o(cfg_.out_path, std::ios::binary);
    if (!o) throw std::runtime_error("calls: cannot write " + cfg_.out_path);
    nlohmann::json j{{"version", CALLS_VERSION}, {"rom_sha1", cfg_.rom_sha1}, {"source", cfg_.source},
                     {"entry_pc", cfg_.entry_pc}, {"count", recs_.size()}, {"stack_bytes", cfg_.stack_bytes},
                     {"mem_start", cfg_.mem_lo}, {"mem_end", cfg_.mem_hi}};
    std::string s = j.dump();
    o.write(CALLS_MAGIC, 8);
    put32(o, uint32_t(s.size()));
    o << s;
    const Bytes none(cfg_.mem_hi - cfg_.mem_lo + 1, 0);
    for (size_t i = 0; i < recs_.size(); i++) {
        const Rec& r = recs_[i];
        put32(o, uint32_t(i));
        put32(o, r.flags);
        put32(o, r.frame_in);
        put32(o, r.frame_out);
        put32(o, r.ret_pc);
        for (uint32_t v : r.regs_in) put32(o, v);
        put32(o, r.sr_in);
        for (uint32_t v : r.regs_out) put32(o, v);
        put32(o, r.sr_out);
        put_bytes(o, r.stack);
        put_bytes(o, r.mem_in);
        put_bytes(o, (r.flags & 1) ? r.mem_out : none);
    }
}

}  // namespace unitron::play
