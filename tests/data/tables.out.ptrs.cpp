// Game data extracted from the ROM by unitron data extract (layout from the disassembly's
// src/data/ptrs.asm). Edit freely: it is rewritten only by data extract --only or --force.
// Each TEST_DATA_UNIT is one named table: its bytes are built at
// compile time, and the program places it at its default address (the original ROM's)
// at load. Addresses of other tables are written as ref(lbl::Label), never as numbers.
//
// Ptrs: addresses and numbers
#include "data/encode.hpp"

namespace test::data {
namespace {

TEST_DATA_UNIT(kPtrs, "ptrs.asm", 0x200000, 16, [](Writer& w) {
    w.label("Ptrs");
    // the other tables
    w.dl(ref(lbl::Names), ref(lbl::Stats, 3));
    w.db(7, 0x2A, -2);  // a count, a mask, a step
    pair(w, 0x34, 18);
    w.dfb(3, 0);
});

}  // namespace
}  // namespace test::data
