| test the 68020 divu.l, divs.l, divul.l, divsl.l, and 64-bit dividend forms. the opcodes are hand
| encoded since the tests are assembled for the 68000. the quotient goes to Dq and the remainder
| to Dr; with a 32-bit dividend and Dr == Dq only the quotient is kept. on overflow V is set and the
| registers are unchanged. C is always cleared and X is unaffected.
| each line shows d0, d1, d2, the ccr, and how much a0 changed.

    .data
fmt:      .asciz "%-26s d0 %08x d1 %08x d2 %08x ccr %02x a0 delta %d\n"
done:     .asciz "divl completed with great success\n"
l_u32:    .asciz "divu.l d1,d0 100/7"
l_ul32:   .asciz "divul.l d1,d2:d0 100/7"
l_s32:    .asciz "divs.l d1,d0 -20/3"
l_sl32:   .asciz "divsl.l d1,d2:d0 -20/3"
l_szero:  .asciz "divs.l d1,d0 5/7"
l_sovf:   .asciz "divs.l d1,d0 min/-1"
l_u64:    .asciz "divu.l d1,d2:d0 64-bit"
l_u64ovf: .asciz "divu.l d1,d2:d0 overflow"
l_s64:    .asciz "divs.l d1,d2:d0 -100/7"
l_post:   .asciz "divu.l (a0)+,d0"
l_imm:    .asciz "divu.l #0x100,d0"
    .even
buf:      .long 0x00010000, 0

    .text
    .global main
    .type   main, @function

| v0, v1, v2 are the initial d0, d1, d2. the remaining arguments are the instruction's words
.macro DIVL label, v0, v1, v2, ccr, words:vararg
    move.l  #\v0, %d0
    move.l  #\v1, %d1
    move.l  #\v2, %d2
    lea     buf, %a0
    move.l  %a0, %a2
    move.w  #\ccr, %ccr
    .short  \words
    move.w  %sr, %d7
    and.l   #0x1f, %d7
    move.l  %a0, %d4
    sub.l   %a2, %d4
    move.l  %d4, -(%sp)
    move.l  %d7, -(%sp)
    move.l  %d2, -(%sp)
    move.l  %d1, -(%sp)
    move.l  %d0, -(%sp)
    pea     \label
    pea     fmt
    jsr     printf
    lea     28(%sp), %sp
.endm

main:
    movem.l %d2-%d7/%a2, -(%sp)

    | 0x4c41 is divx.l d1. extension: Dq in bits 14-12, signed bit 11, 64-bit bit 10, Dr in bits 2-0
    DIVL    l_u32,    100, 7, 0x55, 0x13, 0x4c41, 0x0000
    DIVL    l_ul32,   100, 7, 0x55, 0x13, 0x4c41, 0x0002
    DIVL    l_s32,    -20, 3, 0x55, 0x00, 0x4c41, 0x0800
    DIVL    l_sl32,   -20, 3, 0x55, 0x10, 0x4c41, 0x0802
    DIVL    l_szero,  5, 7, 0x55, 0x1f, 0x4c41, 0x0800
    DIVL    l_sovf,   0x80000000, -1, 0x55, 0x00, 0x4c41, 0x0800
    DIVL    l_u64,    5, 9, 3, 0x00, 0x4c41, 0x0402
    DIVL    l_u64ovf, 0, 2, 8, 0x10, 0x4c41, 0x0402
    DIVL    l_s64,    -100, 7, -1, 0x00, 0x4c41, 0x0c02

    | 0x4c58 is divx.l (a0)+; the divisor is the long 0x10000 so a0 must move by 4
    DIVL    l_post,   0x12340000, 0, 0, 0x00, 0x4c58, 0x0000
    | 0x4c7c is divx.l #imm; the immediate is a long
    DIVL    l_imm,    0x12345678, 0, 0, 0x00, 0x4c7c, 0x0000, 0x0000, 0x0100

    pea     done
    jsr     printf
    addq.l  #4, %sp

    movem.l (%sp)+, %d2-%d7/%a2
    clr.l   %d0
    rts
