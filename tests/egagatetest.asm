; egagatetest.asm - verify the enhanced-features gate on the clean-room EGA ROM
;
; Boots with --ega --ega-rom --ega-enhanced off, so the ATI EGA Wonder reads as
; a plain IBM EGA: the VGA-style AH=1Ah/1Bh calls are withheld and the ATI
; enhanced mode numbers fold down to their standard equivalents. The probe
; checks that on the 0xE9 debug channel:
;   - AH=1Ah (display combination code) returns AL != 1Ah (not claimed)
;   - AH=1Bh (functionality/state) returns AL != 1Bh (not claimed)
;   - set mode 23h (132x25 colour) folds to mode 03h (80x25 colour text)
;   - set mode 27h (132x25 mono)   folds to mode 07h (80x25 mono text)
;   - set mode 54h (800x600)       folds to mode 10h (640x350 EGA graphics)
; Pass marker: "GATE-OK". Any mismatch prints "GATE-BAD" and the probe exits.

CPU 286
BITS 16
org 0x100
E9 equ 0xE9

start:
        mov     ax, cs
        mov     ds, ax

        ; --- AH=1Ah must not be claimed when enhanced features are off ---
        mov     ax, 0x1A00
        int     0x10
        cmp     al, 0x1A
        je      .bad                    ; card wrongly claimed the call

        ; --- AH=1Bh must not be claimed either ---
        push    ds
        pop     es
        mov     di, state_buf
        mov     ax, 0x1B00
        xor     bx, bx
        int     0x10
        cmp     al, 0x1B
        je      .bad

        ; --- mode 23h (132x25 colour) folds to mode 03h ---
        mov     ax, 0x0023
        int     0x10
        mov     ah, 0x0F
        int     0x10                    ; AL = current mode
        cmp     al, 0x03
        jne     .bad

        ; --- mode 27h (132x25 mono) folds to mode 07h ---
        mov     ax, 0x0027
        int     0x10
        mov     ah, 0x0F
        int     0x10
        cmp     al, 0x07
        jne     .bad

        ; --- mode 54h (800x600) folds to mode 10h ---
        mov     ax, 0x0054
        int     0x10
        mov     ah, 0x0F
        int     0x10
        cmp     al, 0x10
        jne     .bad

        mov     si, msg_ok
        call    puts
        jmp     .done
.bad:
        mov     si, msg_bad
        call    puts
.done:
        mov     ax, 0x4C00
        int     0x21

putc:
        push    dx
        mov     dx, E9
        out     dx, al
        pop     dx
        ret

puts:
        push    ax
.l:     lodsb
        test    al, al
        jz      .e
        call    putc
        jmp     .l
.e:     pop     ax
        ret

msg_ok:   db 'GATE-OK', 0x0A, 0
msg_bad:  db 'GATE-BAD', 0x0A, 0

state_buf:
        times 64 db 0
