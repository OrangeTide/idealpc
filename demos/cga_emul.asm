; cga_emul.asm - CGA-emulation demo for idealpc with the clean-room EGA Wonder
; option ROM. A 512-byte boot sector: no operating system needed.
;
; It sets mode 4 (320x200 four-colour) to bring up the CGA-style odd/even frame
; buffer and palette, then switches the card into ATI CGA emulation (extension
; register B4h bit 0) and drives the CGA mode-control register at 3D8h for
; graphics. idealpc then renders the B8000 buffer through its CGA-emulation
; path. The page is filled with a repeating four-colour byte so the screen
; shows fine vertical stripes.
;
; Build: nasm -f bin -o cga_emul.bin demos/cga_emul.asm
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

        mov     ax, 0x0004              ; 320x200 four-colour (sets up B8000)
        int     0x10

        ; switch the card into CGA emulation: extension register B4h bit 0
        mov     dx, 0x1CE
        mov     al, 0xB4
        out     dx, al
        inc     dx                      ; 1CF
        in      al, dx
        or      al, 0x01
        out     dx, al

        ; CGA mode-control register: graphics (0x02) + video enable (0x08)
        mov     dx, 0x3D8
        mov     al, 0x0A
        out     dx, al

        ; fill the CGA page (two 8 KB banks) with a four-colour stripe byte
        mov     ax, 0xB800
        mov     es, ax
        xor     di, di
        mov     cx, 0x4000
        mov     al, 0x1B                ; pixels 0,1,2,3 -> colours 0,1,2,3
.fill:
        mov     [es:di], al
        inc     di
        loop    .fill

.hang:
        hlt
        jmp     .hang

        times   510 - ($ - $$) db 0
        dw      0xAA55
