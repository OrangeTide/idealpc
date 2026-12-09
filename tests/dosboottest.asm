; dosboottest.asm - prove idealpc's own BIOS boots a real DOS to a program
;
; Booted indirectly: the ideal BIOS brings up the machine, reads the FreeDOS
; boot sector through INT 13h, and DOS loads and runs this .COM from
; AUTOEXEC.BAT. The probe asks DOS for its version (INT 21h AH=30h), which only
; answers once DOS is resident, then writes DOSBOOT-OK and the reported version
; to the 0xE9 channel that idealpc forwards to stderr. If the BIOS could not
; boot DOS, the program never runs and the marker never appears, so the runner
; times out and fails.

CPU 286
BITS 16
org 0x100
E9 equ 0xE9

start:
        mov     ah, 0x30                ; get DOS version
        int     0x21                    ; AL = major, AH = minor
        mov     bx, ax                  ; keep version (BL = major, BH = minor)

        mov     si, msg
        call    puts
        mov     al, bl                  ; major version
        call    putdec
        mov     al, '.'
        call    putc
        mov     al, bh                  ; minor version
        call    putdec
        mov     al, 0x0A
        call    putc

        mov     ax, 0x4C00              ; exit to DOS
        int     0x21

; putdec: print AL (0-255) as decimal.
putdec:
        push    ax
        push    bx
        push    cx
        xor     cx, cx                  ; digit count
        xor     ah, ah                  ; AX = value
        mov     bl, 10
.push:
        xor     ah, ah
        div     bl                      ; AL = AX/10, AH = AX mod 10
        push    ax                      ; stash the remainder (in AH)
        inc     cx
        test    al, al
        jnz     .push
.pop:
        pop     ax
        mov     al, ah                  ; remainder digit
        add     al, '0'
        call    putc
        loop    .pop
        pop     cx
        pop     bx
        pop     ax
        ret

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

msg:    db 'DOSBOOT-OK v', 0

        times 256-($-$$) db 0
