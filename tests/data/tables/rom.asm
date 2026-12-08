; rom.asm: the tables tests/data/tables.cmd extracts as C++ (tables.json describes them)
$maximum
r_data	section	romdata abs=0x200000
Ptrs:	dl	Names, Stats+3			; ref: formats
	db	7, 0x2A, 0xFE			; d, x2, sd
	dw	0x1234				; hc4
	dfb	3, 0x00				; a fill
Names:	db	2, 1, 3, 0xFF, 0xFF		; "bac" + done in a 5-byte slot (pad 0xFF)
	db	1, 0xFE, 2, 0xFF, 0xFF		; "a", line, "b" + done
Stats:	db	1, 2, 0x10, 0x00		; two records: lvl (1 byte), hp signed (1), xp (2)
	db	3, 0xFC, 0x20, 0x01
	end
