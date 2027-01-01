; near_object_probe.asm -- reaches near_object_probe.c's __near objects
; through DS, as an interrupt handler would.
cpu 8086
bits 16
group DGROUP _DATA _BSS
segment _DATA class=DATA align=2 use16
segment _BSS class=BSS align=2 use16

extern _ring
extern _head
extern _rec

%ifdef FAR_CODE
segment NEAR_OBJECT_TEXT class=CODE align=2 use16
%define ARG0 bp+6
%define RET retf
%else
segment _TEXT class=CODE align=2 use16
%define ARG0 bp+4
%define RET ret
%endif

; int asm_put(int c)
global _asm_put
_asm_put:
    push bp
    mov bp, sp
    push bx
    push ds
    mov ax, DGROUP
    mov ds, ax
    mov bx, [_head wrt DGROUP]
    xor ax, ax
    mov al, [_ring + bx wrt DGROUP]
    mov cx, [ARG0]
    mov [_ring + bx wrt DGROUP], cl
    inc bx
    and bx, 1023
    mov [_head wrt DGROUP], bx
    pop ds
    pop bx
    pop bp
    RET

; int asm_rec(void)
global _asm_rec
_asm_rec:
    push ds
    mov ax, DGROUP
    mov ds, ax
    mov ax, [_rec wrt DGROUP]
    pop ds
    RET
