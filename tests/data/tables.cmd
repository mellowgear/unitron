# every kind of item (labels, comments, db/dl with value formats, a record macro, a fill, text
# in a slot with control codes, a record table) and the three headers; then again, which writes
# nothing (the files exist), and --only one file
asm rom.asm -o rom.ngp
data extract --rom rom.ngp --manifest tables.json --out out --namespace test::data --unit-macro TEST_DATA_UNIT
data extract --rom rom.ngp --manifest tables.json --out out --namespace test::data --unit-macro TEST_DATA_UNIT
data extract --rom rom.ngp --manifest tables.json --out out --namespace test::data --unit-macro TEST_DATA_UNIT --only out/stats.cpp
