# the typed forms: k: constant expressions, text in named charmaps (charmaps), a records item in a
# unit with a text field; charmap.hpp gains the Charset values
asm rom.asm -o rom.ngp
data extract --rom rom.ngp --manifest typed.json --out out --namespace test::data --unit-macro TEST_DATA_UNIT
