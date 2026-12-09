; ega_hires.asm - 800x600 enhanced-mode demo for idealpc with the clean-room
; EGA Wonder option ROM. A 512-byte boot sector: no operating system needed.
;
; It sets mode 54h (800x600 sixteen-colour planar, the Wonder 800's headline
; mode), draws one block-glyph bar per palette colour across the full width
; with INT 10h AH=09h, labels the screen with the AH=0Eh graphics teletype,
; then halts.
;
; Build: nasm -f bin -o ega_hires.bin demos/ega_hires.asm
; Run:   pad to a floppy image and boot it under idealpc --ega --ega-rom.

CPU 286
BITS 16
org 0x7C00

start:
        cli
        xor     ax, ax
        mov     ds, ax
        mov     ss, ax
        mov     sp, 0x7C00
        sti

        mov     ax, 0x0054              ; 800x600 sixteen-colour planar
        int     0x10

        xor     dh, dh                  ; row = colour index 0..15
.row:
        mov     ah, 0x02
        xor     bh, bh
        mov     dl, 0
        int     0x10
        mov     al, 0xDB
        mov     ah, 0x09
        mov     bl, dh
        and     bl, 0x0F
        xor     bh, bh
        mov     cx, 100                 ; a full 100-column row (800 pixels)
        int     0x10
        inc     dh
        cmp     dh, 16
        jb      .row

        mov     ah, 0x02
        xor     bh, bh
        mov     dx, 0x2800              ; row 40, col 0
        int     0x10
        mov     si, label
.pl:
        lodsb
        test    al, al
        jz      .hang
        mov     ah, 0x0E
        mov     bl, 0x0F
        xor     bh, bh
        int     0x10
        jmp     .pl

.hang:
        hlt
        jmp     .hang

label:  db 'idealpc EGA mode 54h  800x600', 0

        times   510 - ($ - $$) db 0
        dw      0xAA55
