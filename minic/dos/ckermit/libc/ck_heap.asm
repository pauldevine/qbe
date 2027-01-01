; ck_heap.asm -- where C-Kermit's far heap begins (ck_malloc.c).
; omf_link.py puts FAR_BSS segments last, in link order, and
; build-example.sh links this file last: so this paragraph ends the program.
segment CK_HEAP class=FAR_BSS align=16 use16
global _ck_heap_base
_ck_heap_base:
	resb 16
