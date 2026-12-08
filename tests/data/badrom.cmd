# a ROM that is not the manifest's
asm rom.asm -o rom.ngp
data extract --rom rom.ngp --manifest tables.json --out out
