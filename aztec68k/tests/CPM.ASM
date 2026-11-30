; Start-up routine for cpm68k program for Aztec C
; these need to be implemented for full C runtime support:
;   open lseek creat rename close unlink read ioctl write isatty

                dseg
                public  __mbot,__mtop,__mcur    ;*jd 15 Dec 86
                public  __sbot
                public  _errno
                public  _connum
                public  _cls_
                public  _defdma

__mbot  ds.l    1               ; ptr to bottom of heap         *jd 15 Dec 86
__mtop  ds.l    1               ; ptr to top of heap            *jd 15 Dec 86
__mcur  ds.l    1               ; ptr to top of allocated heap space    *jd 15 Dec 86
__sbot  ds.l    1               ; ptr to bottom of stack area           *jd 16 Dec 86
_defdma ds.l    1               ; ptr to the default cp/m dma location / command tail length
_errno  ds.w    1               ; place to store error numbers
_connum ds.w    1               ; loader's number for console

; used by macos code
_cls_   ds.l    1
arg0_value dc.b 'cpmapp',0

                bss argvals,264                 ; argv[0], up to 64 arguments from a 127-byte tail, and the NULL terminator
                bss cmdtail_copy,128            ; a copy of the command tail because it gets overwritten

                public __H1_org,__H1_end        ;*jd 27 Oct 86
                public __H2_org,__H2_end        ;*jd 27 Oct 86
                public __H0_org,__H0_end        ;*jd 27 Oct 86

                cseg

                public .begin
                public _main
                public _memcpy
                public _exit
                public _bdos_cpm
                public _azclose                 ; in azcpm.c: closes raw files still open at exit

;##################################
.begin:
; Assume program uses small code &/or small data
; and that it uses A5 to access jmptabs and data
; ...if program uses large code and large data,
;    and you want to use A5 for other purposes (eg, register variable),
;    delete the next line of code
; ...if it uses a different address register, change the next line
                move.l  #__H1_org+32766,a5      ;*jd 17 Nov 86
; Calculate length of BSS segment and initialize address register
                move.l  #__H2_end,d0            ;*jd 27 Oct 86
                sub.l   #__H2_org,d0            ;*jd 27 Oct 86
                lsr.l   #1,d0                   ; divide length by 2 and clear words
                beq    .2end                    ; skip if no BSS segment
                move.l  #__H2_org,a0            ; BSS base address

; Initialize BSS segment to 0. A 32-bit count: dbra only counts 16 bits and runs count+1 times.
.2
                clr.w   (a0)+
                subq.l  #1,d0
                bne     .2
;
.2end
                move.w  #1,_connum              ; save loader's console number (after clearing BSS, which may hold it)

; Initialize heap ptrs
                move.l  4(a7),a1                ; load a pointer to the base page
                move.l  $18(a1),d0
                move.l  $1c(a1),d1
                add.l   d1,d0
                move.l  d0,__mbot               ; bottom of brk space
                move.l  d0,__mcur               ; current brk space location
                add.l   $20(a1),d0
                move.l  d0,__mtop               ; top of brk space
                add.l   #4,d0
                move.l  d0,__sbot               ; bottom of stack

; initialize argc, argv, envp
                move.l #1,d4                    ; argc cp/m 68k has no way of knowing the app name!
                move.l #argvals,a3              ; argv
                clr.l d6                        ; envp
                move.l #arg0_value,a0
                move.l a0,(a3)
                move.l a3,a4
                adda.l #4,a4                    ; a4 points to the next argv to write

                move.l 4(a7),a0                 ; load the base page pointer
                adda.l #128,a0                  ; point to command tail len
                move.l a0,_defdma
                clr.l d3
                move.b (a0),d3                  ; tail length in d3
                cmpi.l #127,d3                  ; the tail can't extend past the 256-byte base page
                bls .tail_len_ok
                moveq #127,d3
.tail_len_ok:

                adda.l #1,a0                    ; make a copy of the command tail because it'll get reused as the DMA later
                move.w d3,-(a7)                 ; size_t is a word
                move.l a0,-(a7)
                move.l #cmdtail_copy,-(a7)
                jsr _memcpy
                adda.l #10,a7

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

                move.l d6,-(a7)                 ; push main()'s 3 arguments on the stack
                move.l a3,-(a7)
                move.w d4,-(a7)                 ; argc is a word

                jsr _main

                adda.l #10,a7                   ; restore sp

; returning from main is equivalent to exit(main(...)): flush and close files, then exit to cp/m
                move.w d0,-(a7)                 ; int is a word
                jsr _exit

;##################################
_exit:                                          ; C exit(). this library has no exit() of its own
;                dc.w    $a9f4                   ; macos toolbox a-line ExitToShell

                move.l _cls_,d0                 ; stdio (putc) sets cls_ to its flush/close-all routine
                beq .no_cls
                clr.l _cls_                     ; don't run it twice if it calls exit()
                move.l d0,a0
                jsr (a0)
.no_cls:
                jsr _azclose                    ; close raw files so CP/M records their sizes

                clr.l d1                        ; clear the high bits of the exit code
                move.w 4(a7),d1                 ; move the exit code to d1 and invoke the cp/m 68k exit trap
                clr.l d0
                trap #2

;##################################
_bdos_cpm:
                move.l 4(a7),d0                 ; cp/m syscall ID
                move.l 8(a7),d1                 ; the one and only argument
                trap #2                         ; no errno-style errors are returned; layer above must set errno
                rts

;##################################
                end

