; bmovetest.asm - exercise idealpc's own BIOS INT 15h AH=87h block move
;
; Booted by the ideal BIOS, this probe builds a GDT in conventional memory,
; fills a source buffer with a known pattern, copies it up into extended memory
; (above 1 MB) with INT 15h AH=87h, then copies it back down into a second
; conventional buffer. If the round trip preserves the pattern byte for byte,
; the move worked in both directions and the protected-mode reset return path
; is sound. Results go to the 0xE9 debug channel as BMOVE-OK or BMOVE-FAIL.
;
; Needs extended memory: run the emulator with --ext (>= 64 KB).

CPU 286
BITS 16
org 0x7C00
E9 equ 0xE9

; Fixed conventional-memory linear addresses, all below the boot sector and
; stack and above the BIOS data area (0x400-0x4FF).
GDT  equ 0x0500         ; 6 descriptors, 48 bytes
SRC  equ 0x0600         ; source buffer, 256 bytes
BACK equ 0x0800         ; round-trip destination buffer, 256 bytes
WORDS equ 128           ; words moved each way (256 bytes)

start:
        cli
        xor     ax, ax
        mov     ds, ax
        mov     es, ax
        mov     ss, ax
        mov     sp, 0x7C00
        sti

        ; zero the GDT
        mov     di, GDT
        mov     cx, 24
        xor     ax, ax
        rep     stosw

        ; fill the source buffer with an incrementing word pattern
        mov     di, SRC
        mov     cx, WORDS
        mov     ax, 0x1234
.fillsrc:
        stosw
        inc     ax
        loop    .fillsrc

        ; descriptor 2 (source, GDT+10h): conventional buffer at 0x00600
        mov     word [GDT+0x10], 2*WORDS-1      ; limit
        mov     byte [GDT+0x12], 0x00           ; base 7:0
        mov     byte [GDT+0x13], 0x06           ; base 15:8
        mov     byte [GDT+0x14], 0x00           ; base 23:16
        mov     byte [GDT+0x15], 0x93           ; access: data, present, r/w
        mov     word [GDT+0x16], 0x0000         ; reserved

        ; descriptor 3 (dest, GDT+18h): extended memory at 0x100000
        mov     word [GDT+0x18], 2*WORDS-1
        mov     byte [GDT+0x1A], 0x00           ; base 7:0
        mov     byte [GDT+0x1B], 0x00           ; base 15:8
        mov     byte [GDT+0x1C], 0x10           ; base 23:16 -> 0x100000
        mov     byte [GDT+0x1D], 0x93
        mov     word [GDT+0x1E], 0x0000

        ; move SRC -> extended memory
        xor     ax, ax
        mov     es, ax
        mov     si, GDT
        mov     cx, WORDS
        mov     ah, 0x87
        int     0x15
        jc      fail

        ; now copy it straight back: source = extended, dest = BACK
        mov     byte [GDT+0x12], 0x00           ; src base -> 0x100000
        mov     byte [GDT+0x13], 0x00
        mov     byte [GDT+0x14], 0x10
        mov     byte [GDT+0x1A], 0x00           ; dst base -> 0x00800
        mov     byte [GDT+0x1B], 0x08
        mov     byte [GDT+0x1C], 0x00

        xor     ax, ax
        mov     es, ax
        mov     si, GDT
        mov     cx, WORDS
        mov     ah, 0x87
        int     0x15
        jc      fail

        ; the round trip must reproduce the pattern byte for byte
        mov     si, SRC
        mov     di, BACK
        mov     cx, 2*WORDS
        repe    cmpsb
        jne     fail
        cmp     word [BACK], 0x1234
        jne     fail

        mov     si, msg_ok
        call    puts
        jmp     stop
fail:
        mov     si, msg_fail
        call    puts
stop:
        cli
        hlt
        jmp     stop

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

msg_ok:   db 'BMOVE-OK', 0x0A, 0
msg_fail: db 'BMOVE-FAIL', 0x0A, 0

        times 510-($-$$) db 0
        dw 0xAA55
