.text
.global _start
_start:
    move.l (%sp), %d7
    jsr probe
    moveq #1, %d1
    move.l #results, %d2
    move.l result_bytes, %d3
    moveq #4, %d0
    cmp.l #1, %d7
    beq 1f
    moveq #64, %d0
1:  trap #0
    moveq #0, %d1
    moveq #1, %d0
    cmp.l #1, %d7
    beq 2f
    moveq #93, %d0
2:  trap #0
