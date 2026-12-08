// Game data extracted from the ROM by unitron data extract (layout from the disassembly's
// src/data/stats.asm). Edit freely: it is rewritten only by data extract --only or --force.
// Each TEST_DATA_UNIT is one named table: its bytes are built at
// compile time, and the program places it at its default address (the original ROM's)
// at load. Addresses of other tables are written as ref(lbl::Label), never as numbers.
//
// Stats: one record per id
#include "data/encode.hpp"

namespace test::data {
namespace {

// one record: 4 bytes
struct Row {
    u8 lvl;
    s8 hp;
    u16 xp;
    constexpr void put(Writer& out) const {
        out.b(lvl);
        out.b(hp);
        out.w(xp);
    }
};

constexpr Row kStats[] = {
    {.lvl = 1, .hp = 2, .xp = 0x0010},  // id 0
    {.lvl = 3, .hp = -4, .xp = 0x120 /* 0120h */},
};

TEST_DATA_UNIT(kStatsUnit, "stats.asm", 0x20001A, 8, [](Writer& w) {
    w.label("Stats");
    w.rows(kStats);
});

}  // namespace
}  // namespace test::data
