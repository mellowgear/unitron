# an edited asset larger than its slot: the C++ output takes it (the program places the assets,
# each chunk keeps its slot for reference); a .bin, which puts each asset back in its slot, refuses it
asm rom.asm -o rom.ngp
assets extract --manifest m.json --rom rom.ngp --root out
assets encode --manifest m.json --root out --out out.cpp --namespace t
assets encode --manifest m.json --root out --out out.bin
