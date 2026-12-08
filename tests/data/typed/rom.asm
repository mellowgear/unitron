; rom.asm: the typed forms tests/data/typed.cmd extracts as C++ (typed.json describes them)
$maximum
r_data	section	romdata abs=0x200000
Prog:	db	0x13, 2, 0x0A			; k: a constant expression, a number, an OR of two constants
Tiles:	db	1, 2, 0xFF, 3			; "ab@" in the charmap tiles, then "{03}" (no key)
	db	"Hi!"				; the charmap ascii
Units:	db	"Ann", 0, 0, 0			; two records in a unit: name (6 bytes, pad 0), hp (2, signed)
	dw	300
	db	"Bo", 0, 0, 0, 0
	dw	0xFFFE
	end
