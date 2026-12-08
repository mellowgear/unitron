# label operands: at: label expressions (a difference of two labels, a label's address plus a
# number, labels no unit defines in labels.hpp's kFixed), call macros (the program's functions,
# with fixed values checked against the ROM) with label: and cpp: operands, a generated macro
# with a fixed value
asm rom.asm -o rom.ngp
data extract --rom rom.ngp --manifest fixups.json --out out --namespace test::data --unit-macro TEST_DATA_UNIT
