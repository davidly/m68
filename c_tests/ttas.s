| test tas: test and set the high bit of a byte. N and Z reflect the byte before it changes,
| V and C are cleared, and X is unaffected. Only the addressed byte may change, and (An)+ and
| -(An) move the address register by 1 since the operand is a byte.
| each line shows the operand before and after as a long (for memory, the long starting at the
| byte, so neighboring bytes are visible), the ccr afterwards, and the change to a0.

    .data
fmt:      .asciz "%-12s before %08x after %08x ccr %02x a0 delta %d\n"
done:     .asciz "tas completed with great success\n"
l_d0_00:  .asciz "d0 00"
l_d0_80:  .asciz "d0 80"
l_d0_7f:  .asciz "d0 7f"
l_d0_ff:  .asciz "d0 ff"
l_ind:    .asciz "(a0)"
l_ind80:  .asciz "(a0) 80"
l_post:   .asciz "(a0)+"
l_pre:    .asciz "-(a0)"
l_disp:   .asciz "4(a0)"
l_index:  .asciz "0(a0,d1.w)"
l_abs:    .asciz "abs.l"
    .even
buf:      .long 0, 0

    .text
    .global main
    .type   main, @function

| print the label, d2 (before), d3 (after), d7 (ccr), and d4 (a0 delta)
.macro REPORT label
    move.l  %d4, -(%sp)
    move.l  %d7, -(%sp)
    move.l  %d3, -(%sp)
    move.l  %d2, -(%sp)
    pea     \label
    pea     fmt
    jsr     printf
    lea     24(%sp), %sp
.endm

.macro SAVE_CCR
    move.w  %sr, %d7
    and.l   #0x1f, %d7
.endm

.macro TAS_DN label, initial, ccr
    move.l  #\initial, %d0
    move.l  %d0, %d2
    moveq   #0, %d4
    move.w  #\ccr, %ccr
    tas     %d0
    SAVE_CCR
    move.l  %d0, %d3
    REPORT  \label
.endm

| buf holds initial, a0 starts at buf + offset, and d1 is 2 for the indexed mode
.macro TAS_MEM label, initial, ccr, offset, operand
    move.l  #\initial, buf
    move.l  buf, %d2
    lea     buf+\offset, %a0
    move.l  %a0, %a2
    moveq   #2, %d1
    move.w  #\ccr, %ccr
    tas     \operand
    SAVE_CCR
    move.l  buf, %d3
    move.l  %a0, %d4
    sub.l   %a2, %d4
    REPORT  \label
.endm

main:
    movem.l %d2-%d7/%a2, -(%sp)

    TAS_DN  l_d0_00, 0x12345600, 0x1f
    TAS_DN  l_d0_80, 0x12345680, 0x00
    TAS_DN  l_d0_7f, 0xffffff7f, 0x1f
    TAS_DN  l_d0_ff, 0x000000ff, 0x10

    TAS_MEM l_ind,   0x00112233, 0x1f, 0, "(%a0)"
    TAS_MEM l_ind80, 0x80112233, 0x00, 0, "(%a0)"
    TAS_MEM l_post,  0x01020304, 0x0f, 0, "(%a0)+"
    TAS_MEM l_pre,   0x7f020304, 0x10, 1, "-(%a0)"
    TAS_MEM l_disp,  0x00ffffff, 0x1f, -4, "4(%a0)"
    TAS_MEM l_index, 0xaabb80dd, 0x00, 0, "0(%a0,%d1.w)"
    TAS_MEM l_abs,   0xc0000000, 0x13, 0, "buf"

    pea     done
    jsr     printf
    addq.l  #4, %sp

    movem.l (%sp)+, %d2-%d7/%a2
    clr.l   %d0
    rts
