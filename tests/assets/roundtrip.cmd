# extract every built-in format, check the round trip (in memory and from the files), encode
# the files back into an image of the assets' span, and extract again (nothing is overwritten)
asm rom.asm -o rom.ngp
assets extract --manifest m.json --rom rom.ngp --root out
assets check --manifest m.json --rom rom.ngp --root out
assets encode --manifest m.json --root out --out out.bin
assets missing --manifest m.json --root out
assets extract --manifest m.json --rom rom.ngp --root out
