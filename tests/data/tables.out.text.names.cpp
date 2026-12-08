// Game data extracted from the ROM by unitron data extract (layout from the disassembly's
// src/text/names.asm). Edit freely: it is rewritten only by data extract --only or --force.
// Each TEST_DATA_UNIT is one named table: its bytes are built at
// compile time, and the program places it at its default address (the original ROM's)
// at load. Addresses of other tables are written as ref(lbl::Label), never as numbers.
#include "data/encode.hpp"

namespace test::data {
namespace {

TEST_DATA_UNIT(kNames, "text/names.asm", 0x200010, 10, [](Writer& w) {
    w.label("Names");
    w.slot(5, 0xFF);
    w.text("bac");  // 0
    w.done();
    w.text("a");  // 1
    w.line("b");
    w.done();
});

}  // namespace
}  // namespace test::data
