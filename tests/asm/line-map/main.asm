; --line-map: where each source line's bytes are. A label and an instruction on one line are one
; span; the $include line spans what it brought in; a ds line in a data section is listed too.
$maximum
#define TWO 2
f_code	section	code abs=0x200000
Start:	ld	a,TWO
	nop
$include "inc.inc"
	ldw	(0x4000),0x5678
Tab:	db	"AB"
	dfb	4,0
f_ram	section	data abs=0x4000
Var:	dsb	3
	end
