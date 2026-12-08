// Game data extracted from the ROM by unitron data extract (layout from the disassembly's
// src/data/typed.asm). Edit freely: it is rewritten only by data extract --only or --force.
// Each TEST_DATA_UNIT is one named table: its bytes are built at
// compile time, and the program places it at its default address (the original ROM's)
// at load. Addresses of other tables are written as ref(lbl::Label), never as numbers.
#include "data/encode.hpp"

namespace test::data {
namespace {

// one record: 8 bytes
struct UnitsRow {
    const char* name;  // text in 6 bytes, padded with 0x00
    s16 hp;
    constexpr void put(Writer& out) const {
        out.slot(6, 0x00);
        out.text(charmap::ascii, name);
        out.slot(0, 0);
        out.w(hp);
    }
};

constexpr UnitsRow kUnitsRows[] = {
    {.name = "Ann", .hp = 300},  // 0x00
    {.name = "Bo", .hp = -2},  // 0x01
};

TEST_DATA_UNIT(kProg, "typed.asm", 0x200000, 26, [](Writer& w) {
    w.label("Prog");
    w.db(k::OP_BASE + 3, 2, k::FLAG_A | k::FLAG_B << 0x1);  // a command
    w.label("Tiles");
    w.text(charmap::tiles, "ab@{03}");
    w.text(charmap::ascii, "Hi!");
    w.label("Units");
    w.rows(kUnitsRows);
});

}  // namespace
}  // namespace test::data
