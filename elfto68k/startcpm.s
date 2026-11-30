# The bare minimum to start C apps that use syscall-less newlib on the 68000.
# Per calling conventions, d0, d1, a0, and a1 are scratch. others must be preserved.

.text

##################################
.global _start
.type _start, @function
_start:
    move.l 4(%a7), (g_base_page)
    move.l %d1, (g_eh_data)
    move.l %d0, (arg0_value)
    jsr __libc_init_array       /* initialize the C runtime */

    clr.l %d4                   /* argc */
    move.l #argvals, %a5        /* argv */
    clr.l %d6                   /* envp */

    move.l #1, %d4              /* cp/m 68k has no way of knowing the app name! */
    move.l (arg0_value).l, %a0  /* ...but elfto68k writes the name to d0 */
    move.l %a0, (%a5)
    move.l %a5, %a4
    adda.l #4, %a4              /* a4 points to the next argv to write */

    move.l 4(%a7), %a0          /* load the base page pointer */
    adda.l #128, %a0            /* point to command tail len */
    clr.l %d3
    move.b (%a0), %d3           /* tail length in d3 */
    cmpi.l #127, %d3            /* the tail can't extend past the 256-byte base page */
    bls _tail_len_ok
    moveq #127, %d3
  _tail_len_ok:

    adda.l #1, %a0              /* make a copy of the command tail because it'll get reused as the DMA later */
    move.l %d3, -(%a7)
    move.l %a0, -(%a7)
    move.l #cmdtail_copy, -(%a7)
    jsr memcpy
    adda.l #12, %a7

    move.l #cmdtail_copy, %a0
    clr.b 0(%a0,%d3.l)          /* null-terminate the copy */

    /* split the tail at runs of spaces. leading, trailing, and repeated spaces don't create empty arguments. */
    /* a 127-character tail has at most 64 arguments, so argvals (argv[0] + 64 + NULL) can't overflow. */
  _skip_spaces:
    move.b (%a0), %d0
    beq _args_done
    cmpi.b #32, %d0
    bne _arg_start
    clr.b (%a0)+                /* terminate the previous argument / skip the space */
    bra _skip_spaces
  _arg_start:
    addq.l #1, %d4              /* argc++ */
    move.l %a0, (%a4)+          /* argv[argc-1] = start of this argument */
  _arg_scan:
    addq.l #1, %a0
    move.b (%a0), %d0
    beq _args_done
    cmpi.b #32, %d0
    bne _arg_scan
    clr.b (%a0)+                /* terminate this argument */
    bra _skip_spaces
  _args_done:
    clr.l (%a4)                 /* argv[argc] = NULL per the C standard */

    move.l %d6, -(%a7)          /* push main()'s 3 arguments on the stack */
    move.l %a5, -(%a7)
    move.l %d4, -(%a7)
    jsr main
    adda.l #12, %a7

    /* returning from main is equivalent to exit(): run atexit handlers and destructors, */
    /* flush stdio, close files, then exit to cp/m. exit() doesn't return. */
    move.l %d0, -(%a7)          /* push the exit code */
    jsr exit

##################################
.global _init
.type _init, @function
_init:
    # called by __libc_init_array at app startup.
    # make sure C++ exception objects are registered so unwind can find them.
    # _init_nlcpm also initializes brk and other global data required by nlcpm.c
    jsr _init_nlcpm
    rts

##################################
.global _fini
.type _fini, @function
_fini:
    # called by __libc_fini_array at clean app shutdown
    jsr _fini_nlcpm
    rts

##################################
.global exit_cpm
.type exit_cpm, @function
exit_cpm:
    move.l 4(%a7), %d1          /* put app exit code in 1st syscall argument register */
    clr.l %d0                   /* the cp/m exit function is 0 */
    trap #2                     /* no coming back from this */

##################################
.global bdos_cpm
.type bdos_cpm, @function
bdos_cpm:
    move.l 4(%a7), %d0          /* cp/m syscall ID */
    move.l 8(%a7), %d1          /* the one and only argument */
    trap #2                     /* no errno-style errors are returned; layer above must set errno */
    rts

##################################
.data
.align 4
argvals: .zero 66 * 4           /* argv[0], up to 64 arguments from a 127-byte tail, and the NULL terminator */
cmdtail_copy: .zero 128         /* a copy of the command tail because it gets overwritten */
arg0_value: .zero 4             /* temporary place to store a pointer to the app name for argv[0] */

