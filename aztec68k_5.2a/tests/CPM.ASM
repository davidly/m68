; CP/M-68K startup for Aztec C 5.2a. AZCPM.C supplies file I/O and BDOS support.
; A5 addresses small-model data; the loader supplies the base page at 4(a7).

                dseg
                public  __mbot,__mtop,__mcur
                public  __stkbase
                public  _errno
                public  _defdma

; Define these here; mlib removes the library's rom68 module, which used to supply them.
; rom68 is a ROM-board startup: it brings a second .begin, a 1KB vector table, and a 2-byte errno
; (ds.w) even though int (and so errno) is 32 bits in this compiler.
__mbot  ds.l    1               ; ptr to bottom of heap
__mtop  ds.l    1               ; ptr to top of heap
__mcur  ds.l    1               ; ptr to top of allocated heap space
__stkbase ds.l  1               ; used only by stack checking (stkchk), which isn't supported here
_errno  ds.l    1               ; place to store error numbers. int is 32 bits
_defdma ds.l    1               ; ptr to the default cp/m dma location / command tail length

arg0_value dc.b 'cpmapp',0

                bss argvals,264                 ; argv[0], up to 64 arguments from a 127-byte tail, and the NULL terminator
                bss cmdtail_copy,128            ; a copy of the command tail because it gets overwritten

                public __H1_org
                public __H2_org,__H2_end

                cseg

                public .begin
                public _main
                public _memcpy
                public _exit                    ; the library's exit(): atexit handlers, flush/close stdio, then _exit()
                public __exit                   ; C _exit(), defined below
                public _bdos_cpm
                public _azclose                 ; in azcpm.c: closes raw files still open at exit

;##################################
.begin:
; Initialize the small-model data base required by the library and compiled C code.
                move.l  #__H1_org+32766,a5
; Calculate length of BSS segment and initialize address register
                move.l  #__H2_end,d0
                sub.l   #__H2_org,d0
                lsr.l   #1,d0                   ; divide length by 2 and clear words
                beq     .bss_done                ; skip if no BSS segment
                move.l  #__H2_org,a0            ; BSS base address

; Initialize BSS segment to 0. A 32-bit count: dbra only counts 16 bits and runs count+1 times.
.clear_bss:
                clr.w   (a0)+
                subq.l  #1,d0
                bne     .clear_bss
;
.bss_done

; Initialize heap ptrs
                move.l  4(a7),a1                ; load a pointer to the base page
                move.l  $18(a1),d0
                add.l   $1c(a1),d0
                move.l  d0,__mbot               ; bottom of brk space
                move.l  d0,__mcur               ; current brk space location
                add.l   $20(a1),d0
                move.l  d0,__mtop               ; top of brk space

; initialize argc, argv, envp
                moveq #1,d4                     ; argc cp/m 68k has no way of knowing the app name!
                move.l #argvals,a3              ; argv
                move.l #arg0_value,(a3)
                move.l #argvals+4,a4             ; next argv slot

                move.l a1,a0                    ; base page pointer
                adda.l #128,a0                  ; point to command tail len
                move.l a0,_defdma
                clr.l d3
                move.b (a0),d3                  ; tail length in d3
                cmpi.l #127,d3                  ; the tail can't extend past the 256-byte base page
                bls .tail_len_ok
                moveq #127,d3
.tail_len_ok:

                adda.l #1,a0                    ; make a copy of the command tail because it'll get reused as the DMA later
                move.l d3,-(a7)                 ; size_t
                move.l a0,-(a7)
                move.l #cmdtail_copy,-(a7)
                jsr _memcpy
                adda.l #12,a7

                move.l #cmdtail_copy,a0
                clr.b 0(a0,d3.l)                ; null-terminate the copy

; split the tail at runs of spaces. leading, trailing, and repeated spaces don't create empty arguments.
; a 127-character tail has at most 64 arguments, so argvals (argv[0] + 64 + NULL) can't overflow.
.skip_spaces:
                move.b (a0),d0
                beq .args_done
                cmpi.b #32,d0
                bne .arg_start
                clr.b (a0)+                     ; terminate the previous argument / skip the space
                bra .skip_spaces
.arg_start:
                addq.l #1,d4                    ; argc++
                move.l a0,(a4)+                 ; argv[argc-1] = start of this argument
.arg_scan:
                addq.l #1,a0
                move.b (a0),d0
                beq .args_done
                cmpi.b #32,d0
                bne .arg_scan
                clr.b (a0)+                     ; terminate this argument
                bra .skip_spaces
.args_done:
                clr.l (a4)                      ; argv[argc] = NULL per the C standard

                clr.l -(a7)                     ; envp: CP/M has no environment
                move.l a3,-(a7)
                move.l d4,-(a7)                 ; argc is a 32-bit int

                jsr _main

                adda.l #12,a7                   ; restore sp

; returning from main is equivalent to exit(main(...)). the library's exit() runs atexit handlers,
; flushes and closes stdio, then calls _exit() below. it doesn't return.
                move.l d0,-(a7)                 ; int is 32 bits
                jsr _exit

;##################################
__exit:                                         ; C _exit(): leave without stdio cleanup
                jsr _azclose                    ; close raw files so CP/M records their sizes
                clr.l d0                        ; BDOS System Reset has no exit-status argument
                trap #2

;##################################
_bdos_cpm:
                move.l 4(a7),d0                 ; cp/m syscall ID
                move.l 8(a7),d1                 ; the one and only argument
                trap #2                         ; no errno-style errors are returned; layer above must set errno
                rts

;##################################
                end

