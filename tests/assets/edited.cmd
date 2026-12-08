# a file that exists is never overwritten: extract keeps the edited palette (and says which
# files the manifest no longer uses), check reports it, encode builds it in; prune deletes the
# unused file that is still the original and keeps the other; restore puts the palette back
asm rom.asm -o rom.ngp
assets extract --manifest m.json --rom rom.ngp --root out
assets encode --manifest m.json --root out --out out.bin
assets check --manifest m.json --rom rom.ngp --root out
assets prune --manifest m.json --rom rom.ngp --root out
assets restore --manifest m.json --rom rom.ngp --root out assets/pals.pal
