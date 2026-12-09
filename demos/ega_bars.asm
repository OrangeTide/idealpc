; ega_bars.asm - EGA graphics demo for idealpc with the clean-room EGA Wonder
; option ROM. A 512-byte boot sector: it needs no operating system, only the
; BIOS and the EGA ROM that come up at POST.
;
; It sets mode 0Dh (320x200 sixteen-colour planar), draws one horizontal bar
; per palette colour with the INT 10h AH=09h character writer (a row of block
; glyphs), labels the screen with the AH=0Eh graphics teletype, then halts.
;
; Build: nasm -f bin -o ega_bars.bin demos/ega_bars.asm
; Run:   pad the 512-byte image out to a floppy and boot it, e.g.
;        idealpc --ega --ega-rom <rom> --fda ega_bars.img <bios-even> <bios-odd>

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

        mov     ax, 0x000D              ; 320x200 sixteen-colour planar
        int     0x10

        xor     dh, dh                  ; row = colour index 0..15
.row:
        mov     ah, 0x02                ; cursor to (row, 0)
        xor     bh, bh
        mov     dl, 0
        int     0x10
        mov     al, 0xDB                ; full-block glyph
        mov     ah, 0x09                ; write char+attr, CX times
        mov     bl, dh                  ; colour = row index
        and     bl, 0x0F
        xor     bh, bh
        mov     cx, 40                  ; one full 40-column row
        int     0x10
        inc     dh
        cmp     dh, 16
        jb      .row

        mov     ah, 0x02                ; label near the bottom
        xor     bh, bh
        mov     dx, 0x1600              ; row 22, col 0
        int     0x10
        mov     si, label
.pl:
        lodsb
        test    al, al
        jz      .hang
        mov     ah, 0x0E                ; graphics teletype
        mov     bl, 0x0F
        xor     bh, bh
        int     0x10
        jmp     .pl

.hang:
        hlt
        jmp     .hang

label:  db 'idealpc EGA mode 0Dh', 0

        times   510 - ($ - $$) db 0
        dw      0xAA55
