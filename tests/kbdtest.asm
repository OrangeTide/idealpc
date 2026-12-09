; kbdtest.asm - check idealpc's own BIOS enqueues non-ASCII keys
;
; Booted by the ideal BIOS, this probe reads keys through INT 16h and echoes
; each as four hex digits (AH = scan code, AL = ASCII) on the 0xE9 channel. The
; runner injects an F1 press, a gray Up-arrow press, and a right-Ctrl press with
; --keys. F1 and Up are non-ASCII keys, so a correct BIOS returns AH = scan code
; with AL = 0 (F1 = 3B00, Up = 4800). A BIOS that dropped them would read
; nothing and time out.
;
; The right-Ctrl key (E0 1D) exercises the extended-key path: the BIOS must
; consume the E0 prefix and set the right-Ctrl flag in BDA 40:96 bit 2 (distinct
; from a left Ctrl in 40:18) while also driving the combined Ctrl bit in 40:17.
; The probe waits for 40:96 bit 2, then prints RCTRL= with 40:96 and 40:17.

CPU 286
BITS 16
org 0x7C00
E9 equ 0xE9

start:
        xor     ax, ax
        mov     ds, ax
        mov     ss, ax
        mov     sp, 0x7C00
        sti

        mov     cx, 2                   ; read two keys
.read:
        push    cx
        xor     ah, ah
        int     0x16                    ; AH = scan code, AL = ASCII
        mov     bx, ax                  ; keep the key
        mov     al, bh                  ; scan code
        call    puthex
        mov     al, bl                  ; ASCII
        call    puthex
        mov     al, 0x0A
        call    putc
        pop     cx
        loop    .read

        ; wait for the right-Ctrl press (E0 1D) to set 40:96 bit 2
        mov     ax, 0x40
        mov     es, ax
        mov     cx, 0
.waitrc:
        mov     al, [es:0x96]
        test    al, 0x04                ; right-Ctrl flag?
        jnz     .rc_set
        mov     ah, 0x11                ; enhanced status poll (lets frames pass)
        int     0x16
        inc     cx
        cmp     cx, 0x4000              ; bounded wait
        jb      .waitrc
.rc_set:
        mov     si, msg_rc
        call    puts
        mov     ax, 0x40
        mov     es, ax
        mov     al, [es:0x96]           ; keyboard mode flags
        call    puthex
        mov     al, [es:0x17]           ; shift flags
        call    puthex
        mov     al, 0x0A
        call    putc

        ; With Num Lock toggled on (scan 45h), keypad 7 (scan 47h) must
        ; produce the digit: AH = 47h, AL = '7' (37h).
        xor     ah, ah
        int     0x16
        mov     bx, ax
        mov     si, msg_kp
        call    puts
        mov     al, bh
        call    puthex
        mov     al, bl
        call    puthex
        mov     al, 0x0A
        call    putc

        ; Enhanced read (AH=10h) of a gray Up arrow returns the enhanced-
        ; keyboard form AH=48h, AL=E0h (the standard AH=00h read above folded
        ; the same key to 4800).
        mov     ah, 0x10
        int     0x16
        mov     bx, ax
        mov     si, msg_enh
        call    puts
        mov     al, bh
        call    puthex
        mov     al, bl
        call    puthex
        mov     al, 0x0A
        call    putc

        ; A Pause press (E1 1D 45) was injected before the next key. Its 45h
        ; aliases Num Lock; if the BIOS mis-decoded it, Num Lock would flip off
        ; and keypad 7 would read 4700. Reading 4737 proves Pause was swallowed.
        xor     ah, ah
        int     0x16
        mov     bx, ax
        mov     si, msg_pz
        call    puts
        mov     al, bh
        call    puthex
        mov     al, bl
        call    puthex
        mov     al, 0x0A
        call    putc

        mov     si, msg_done
        call    puts
stop:
        cli
        hlt
        jmp     stop

; puthex: print AL as two hex digits.
puthex:
        push    ax
        mov     ah, al
        shr     al, 4
        call    nyb
        mov     al, ah
        and     al, 0x0F
        call    nyb
        pop     ax
        ret
nyb:
        and     al, 0x0F
        add     al, '0'
        cmp     al, '9'
        jbe     putc
        add     al, 7                   ; 'A'..'F'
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

msg_rc:   db 'RCTRL=', 0
msg_kp:   db 'KP7=', 0
msg_enh:  db 'ENH=', 0
msg_pz:   db 'PAUSE=', 0
msg_done: db 'KBD-DONE', 0x0A, 0

        times 510-($-$$) db 0
        dw 0xAA55
