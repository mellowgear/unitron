# a ROM that is not the one the manifest names
asm rom.asm -o rom.ngp
assets extract --manifest m.json --rom rom.ngp --root out
