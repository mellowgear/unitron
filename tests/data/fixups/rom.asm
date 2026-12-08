; rom.asm: label operands tests/data/fixups.cmd extracts as C++ (fixups.json describes them)
$maximum
r_data	section	romdata abs=0x200000
Fn:	db	0
Fn.a:	db	0
	db	0
Fn.b:	db	0
Prog:	dw	0,Prog.data-Prog.code		; at: a difference of two labels of the unit
	dl	Prog.code+2			; at: a label's address and a number
	dw	Fn.b-Fn.a			; at: labels no unit defines (kFixed)
Prog.code:
	db	0x70				; a call macro: jump, its fixed opcode and a label operand
	dw	Prog.l_0007-Prog.code
	db	0x0B,0xFE			; a call macro with a signed byte
	db	0x90,3				; a call macro whose operand is a C++ name (cpp:)
Prog.l_0007:
	db	0x77				; a call macro without operands
Prog.data:
	db	1
	end
