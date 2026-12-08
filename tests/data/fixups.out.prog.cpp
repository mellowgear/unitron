// Game data extracted from the ROM by unitron data extract (layout from the disassembly's
// src/data/prog.asm). Edit freely: it is rewritten only by data extract --only or --force.
// Each TEST_DATA_UNIT is one named table: its bytes are built at
// compile time, and the program places it at its default address (the original ROM's)
// at load. Addresses of other tables are written as ref(lbl::Label), never as numbers.
#include "data/encode.hpp"

namespace test::data {
namespace {

TEST_DATA_UNIT(kProg, "prog.asm", 0x200004, 19, [](Writer& w) {
    w.label("Prog");
    w.dw(0, at("Prog.data") - at("Prog.code"));
    w.dl(at("Prog.code") + 2);
    w.dw(at("Fn.b") - at("Fn.a"));  // labels outside the units
    w.label("Prog.code");
    vm::jump(w, "Prog.l_0007");
    vm::pushnb(w, -2);
    vm::call(w, vm::ResetScreen);
    w.label("Prog.l_0007");
    vm::return_(w);
    w.label("Prog.data");
    w.db(1);
});

}  // namespace
}  // namespace test::data
