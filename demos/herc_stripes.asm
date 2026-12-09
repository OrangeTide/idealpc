; herc_stripes.asm - Hercules graphics demo for idealpc with the clean-room
; EGA Wonder option ROM. A 512-byte boot sector: no operating system needed.
;
; It puts the EGA Wonder into Hercules emulation (ATI extension register B4h
; bit 1), selects the 720x348 Hercules graphics mode through the mode-control
; register at 3B8h, routes the B0000 window to a linear plane, fills the page
; with a vertical-stripe pattern, then halts.
;
; Build: nasm -f bin -o herc_stripes.bin demos/herc_stripes.asm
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

        ; enable ATI Hercules emulation: extension register B4h bit 1
        mov     dx, 0x1CE
        mov     al, 0xB4
        out     dx, al
        inc     dx                      ; 1CF
        in      al, dx
        or      al, 0x02
        out     dx, al

        ; Hercules mode-control register: graphics (0x02) + enable (0x08)
        mov     dx, 0x3B8
        mov     al, 0x0A
        out     dx, al

        ; route B0000 writes linearly into plane 0 (odd/even off, map plane 0)
        mov     dx, 0x3C4               ; Sequencer
        mov     al, 0x02                ; map mask
        out     dx, al
        inc     dx
        mov     al, 0x01                ; plane 0 only
        out     dx, al
        dec     dx
        mov     al, 0x04                ; memory mode
        out     dx, al
        inc     dx
        mov     al, 0x06                ; extended + sequential (odd/even off)
        out     dx, al

        mov     dx, 0x3CE               ; Graphics Controller
        mov     al, 0x06                ; misc
        out     dx, al
        inc     dx
        mov     al, 0x09                ; B0000 aperture + graphics addressing
        out     dx, al
        dec     dx
        mov     al, 0x05                ; mode
        out     dx, al
        inc     dx
        mov     al, 0x00                ; write mode 0
        out     dx, al
        dec     dx
        mov     al, 0x08                ; bit mask
        out     dx, al
        inc     dx
        mov     al, 0xFF
        out     dx, al

        ; fill the 32 KB Hercules page with a vertical-stripe byte pattern
        mov     ax, 0xB000
        mov     es, ax
        xor     di, di
        mov     cx, 0x8000
        mov     al, 0xCC                ; 11001100 -> vertical stripes
.fill:
        mov     [es:di], al
        inc     di
        loop    .fill

.hang:
        hlt
        jmp     .hang

        times   510 - ($ - $$) db 0
        dw      0xAA55
