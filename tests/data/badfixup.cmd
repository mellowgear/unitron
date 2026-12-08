# a label expression that does not give the ROM's value stops the extract
asm rom.asm -o rom.ngp
data extract --rom rom.ngp --manifest fixups.json --out out
