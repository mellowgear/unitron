# --no-unit-file: the unit macro without its "file" argument
asm rom.asm -o rom.ngp
data extract --rom rom.ngp --manifest fixups.json --out out --namespace test::data --unit-macro TEST_DATA_UNIT --no-unit-file
