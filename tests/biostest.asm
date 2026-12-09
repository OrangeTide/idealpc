; biostest.asm - exercise idealpc's own system BIOS from a boot sector
;
; Booted by the ideal BIOS (which loads this 512-byte sector to 0000:7C00 and
; jumps to it), this probe calls the BIOS services and reports on the 0xE9 debug
; channel. Reaching this code at all proves INT 19h read the boot sector through
; INT 13h. The probe then checks INT 12h memory size, INT 11h equipment, INT 15h
; configuration, and INT 16h keyboard status, printing a marker for each and
; finally "BIOS-OK". A failure prints "BIOS-FAIL" and stops.

CPU 286
BITS 16
org 0x7C00
E9 equ 0xE9

start:
        xor     ax, ax
        mov     ds, ax
        mov     ss, ax
        mov     sp, 0x7C00

        ; INT 12h: base memory size should be 640 KB
        int     0x12
        cmp     ax, 640
        jne     fail
        mov     si, msg_mem
        call    puts

        ; INT 11h: equipment word (bit 0 = floppy installed, bit 1 = 80287).
        ; idealpc models no coprocessor, so bit 1 must read back clear.
        int     0x11
        test    ax, 0x0001
        jz      fail
        test    ax, 0x0002
        jnz     fail
        mov     si, msg_equip
        call    puts

        ; INT 15h AH=C0h: system configuration, model byte = FCh (AT)
        mov     ah, 0xC0
        int     0x15
        jc      fail
        cmp     byte [es:bx+2], 0xFC
        jne     fail
        mov     si, msg_cfg
        call    puts

        ; INT 16h AH=01h: no key waiting at boot (ZF set)
        mov     ah, 0x01
        int     0x16
        jnz     fail
        mov     si, msg_kbd
        call    puts

        ; INT 10h AH=0Fh: a text mode is active (80 columns)
        mov     ah, 0x0F
        int     0x10
        cmp     ah, 80
        jne     fail
        mov     si, msg_vid
        call    puts

        ; INT 10h AX=1130h BH=03h: ROM 8x8 font pointer must be F000:FA6E,
        ; and the 'A' glyph there must start with the byte 18h.
        mov     ax, 0x1130
        mov     bh, 0x03
        push    ds
        int     0x10
        mov     ax, es
        cmp     ax, 0xF000
        jne     .fontfail
        cmp     bp, 0xFA6E
        jne     .fontfail
        mov     al, [es:bp + 0x41 * 8]  ; first row of 'A'
        cmp     al, 0x18
        jne     .fontfail
        pop     ds
        mov     si, msg_font
        call    puts
        jmp     .fontok
.fontfail:
        pop     ds
        jmp     fail
.fontok:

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

msg_mem:   db 'MEM-OK', 0x0A, 0
msg_equip: db 'EQUIP-OK', 0x0A, 0
msg_cfg:   db 'CFG-OK', 0x0A, 0
msg_kbd:   db 'KBD-OK', 0x0A, 0
msg_vid:   db 'VID-OK', 0x0A, 0
msg_font:  db 'FONT-OK', 0x0A, 0
msg_ok:    db 'BIOS-OK', 0x0A, 0
msg_fail:  db 'BIOS-FAIL', 0x0A, 0

        times 510-($-$$) db 0
        dw 0xAA55
