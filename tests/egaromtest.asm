; egaromtest.asm - exercise the clean-room EGA option ROM from DOS
;
; Boots with --ega --ega-rom and checks on the 0xE9 debug channel: the ATI
; product-ID at C000:0031 (ROM mapped/detectable); the standard text modes set
; and report through INT 10h (mode 0 -> 40 cols, mode 3 -> 80 cols, mode 7 ->
; 80 cols, each read back with AH=0Fh); and that the 8x8 font was loaded into
; plane 2 (a non-blank glyph reads non-zero, a space reads zero). Pass markers:
; "ATIID-OK", "M3=0350", "M7=0750", "FONT-OK".

CPU 286
BITS 16
org 0x100
E9 equ 0xE9

start:
        mov     ax, cs
        mov     ds, ax

        ; --- ATI product-ID string at C000:0031 ---
        mov     ax, 0xC000
        mov     es, ax
        mov     si, 0x31
        mov     di, atiid
        mov     cx, 9
.cmp:   mov     al, [es:si]
        mov     bl, [di]
        cmp     al, bl
        jne     .bad
        inc     si
        inc     di
        loop    .cmp
        mov     si, msg_ok
        call    puts
        jmp     .modes
.bad:   mov     si, msg_bad
        call    puts

.modes:
        mov     al, 0x00                ; 40x25 colour text
        mov     si, msg_m0
        call    setshow
        mov     al, 0x07                ; 80x25 mono text
        mov     si, msg_m7
        call    setshow
        mov     al, 0x03                ; 80x25 colour text (left active)
        mov     si, msg_m3
        call    setshow

        ; --- font check: read plane 2 through the Graphics Controller ---
        mov     dx, 0x3CE
        mov     al, 0x04                ; read map select
        out     dx, al
        inc     dx
        mov     al, 0x02                ; plane 2
        out     dx, al
        dec     dx
        mov     al, 0x05                ; mode
        out     dx, al
        inc     dx
        xor     al, al                  ; read mode 0
        out     dx, al
        dec     dx
        mov     al, 0x06                ; misc
        out     dx, al
        inc     dx
        mov     al, 0x04                ; A0000 aperture
        out     dx, al

        mov     ax, 0xA000
        mov     es, ax
        mov     al, [es:0x827]          ; 'A' (0x41) * 32 + row 7: crossbar, non-blank
        test    al, al
        jz      .fontbad
        mov     al, [es:0x407]          ; ' ' (0x20) * 32 + row 7: blank
        test    al, al
        jnz     .fontbad
        mov     si, msg_fok
        call    puts
        jmp     .tty
.fontbad:
        mov     si, msg_fbad
        call    puts

.tty:
        ; --- INT 10h text services: teletype, cursor, read-back ---
        mov     ax, 0x0003              ; set mode 3 (fresh page)
        int     0x10
        mov     ah, 0x02                ; cursor to row 0, col 0
        xor     bh, bh
        xor     dx, dx
        int     0x10
        mov     ax, 0x0E48              ; teletype 'H'
        xor     bh, bh
        int     0x10
        mov     ax, 0x0E69              ; teletype 'i'
        xor     bh, bh
        int     0x10
        mov     ah, 0x03                ; get cursor position
        xor     bh, bh
        int     0x10                    ; DL=col, DH=row
        cmp     dl, 2                   ; cursor advanced two columns
        jne     .ttybad
        cmp     dh, 0                   ; still on row 0
        jne     .ttybad
        mov     ah, 0x02                ; back to row 0, col 0
        xor     bh, bh
        xor     dx, dx
        int     0x10
        mov     ah, 0x08                ; read char/attr at cursor
        xor     bh, bh
        int     0x10                    ; AL=char
        cmp     al, 'H'
        jne     .ttybad
        mov     si, msg_tok
        call    puts
        jmp     .ext
.ttybad:
        mov     si, msg_tbad
        call    puts

.ext:
        ; --- ATI/VGA extensions: AH=1Ah DCC, AH=1Bh functionality/state ---
        mov     ax, 0x1A00              ; read display combination code
        int     0x10
        cmp     al, 0x1A                ; function supported?
        jne     .extbad
        cmp     bl, 0x04                ; EGA + colour display (mode 3)
        jne     .extbad

        push    ds
        pop     es
        mov     di, state_buf
        mov     ax, 0x1B00              ; return functionality/state info
        xor     bx, bx                  ; implementation type 0
        int     0x10
        cmp     al, 0x1B                ; function supported?
        jne     .extbad
        mov     al, [state_buf + 4]     ; current mode
        cmp     al, 0x03
        jne     .extbad
        mov     ax, [state_buf + 5]     ; columns
        cmp     ax, 80
        jne     .extbad
        mov     al, [state_buf + 34]    ; rows
        cmp     al, 25
        jne     .extbad
        mov     ax, [state_buf + 35]    ; character cell height
        cmp     ax, 14                  ; 350-line enhanced text (8x14 cell)
        jne     .extbad
        mov     si, msg_xok
        call    puts
        jmp     .cg
.extbad:
        mov     si, msg_xbad
        call    puts

.cg:
        ; --- AH=11h character generator: load 8x8 (43 rows), 8x14 (25), info ---
        mov     ax, 0x1112              ; load ROM 8x8 and recompute rows
        xor     bl, bl
        int     0x10
        push    ds
        pop     es
        mov     di, state_buf
        mov     ax, 0x1B00
        xor     bx, bx
        int     0x10
        mov     al, [state_buf + 34]    ; rows
        cmp     al, 43                  ; 350 / 8 = 43 rows
        jne     .cgbad
        mov     ax, [state_buf + 35]    ; cell height
        cmp     ax, 8
        jne     .cgbad

        mov     ax, 0x1111              ; load ROM 8x14 and recompute rows
        xor     bl, bl
        int     0x10
        push    ds
        pop     es
        mov     di, state_buf
        mov     ax, 0x1B00
        xor     bx, bx
        int     0x10
        mov     al, [state_buf + 34]
        cmp     al, 25                  ; 350 / 14 = 25 rows (round-trip)
        jne     .cgbad
        mov     ax, [state_buf + 35]
        cmp     ax, 14
        jne     .cgbad

        mov     ax, 0x1130              ; return font pointer
        mov     bh, 0x03                ; select the ROM 8x8 block
        int     0x10
        cmp     cx, 8                   ; points per glyph
        jne     .cgbad

        ; user font: load glyph 0x80 as eight rows of 0xAA, read it back
        push    ds
        pop     es
        mov     bp, myfont
        mov     ax, 0x1100              ; AH=11h AL=00h load user font, no recompute
        mov     bx, 0x0800              ; BH=8 bytes/glyph, BL=0 block
        mov     cx, 1                   ; one glyph
        mov     dx, 0x0080              ; first char code 0x80
        int     0x10
        mov     dx, 0x3CE               ; read plane 2 through the GC
        mov     al, 0x04
        out     dx, al
        inc     dx
        mov     al, 0x02                ; read map select = plane 2
        out     dx, al
        dec     dx
        mov     al, 0x05
        out     dx, al
        inc     dx
        xor     al, al                  ; read mode 0
        out     dx, al
        dec     dx
        mov     al, 0x06
        out     dx, al
        inc     dx
        mov     al, 0x04                ; A0000 aperture
        out     dx, al
        mov     ax, 0xA000
        mov     es, ax
        mov     al, [es:0x1000]         ; glyph 0x80 (0x80 * 32) row 0
        cmp     al, 0xAA
        jne     .cgbad

        ; INT 1Fh pointer (AL=20h): set to DS:myfont, read the vector back
        push    ds
        pop     es
        mov     bp, myfont
        mov     ax, 0x1120
        int     0x10
        xor     ax, ax
        mov     es, ax                  ; vector table segment
        cmp     word [es:0x007C], myfont
        jne     .cgbad
        mov     ax, ds
        cmp     [es:0x007E], ax         ; segment half
        jne     .cgbad

        ; INT 43h ROM 8x8 pointer (AL=23h, BL=2 -> 25 rows)
        mov     ax, 0x1123
        mov     bl, 0x02
        int     0x10
        xor     ax, ax
        mov     es, ax
        cmp     word [es:0x010E], 0xC000 ; INT 43h segment = option ROM at C000
        jne     .cgbad
        mov     si, msg_cok
        call    puts
        jmp     .cga
.cgbad:
        mov     si, msg_cbad
        call    puts

.cga:
        ; --- CGA-compatible graphics modes 4 and 6 ---
        mov     ax, 0x0004              ; set mode 4 (320x200 four colour)
        int     0x10
        mov     ah, 0x0F
        int     0x10
        cmp     al, 0x04
        jne     .cgabad
        cmp     ah, 40                  ; 40 columns
        jne     .cgabad
        mov     ax, 0xB800              ; the regen buffer takes a CGA-packed write
        mov     es, ax
        mov     byte [es:0], 0x1B
        mov     al, [es:0]
        cmp     al, 0x1B
        jne     .cgabad
        mov     ax, 0x0006              ; set mode 6 (640x200 two colour)
        int     0x10
        mov     ah, 0x0F
        int     0x10
        cmp     al, 0x06
        jne     .cgabad
        cmp     ah, 80                  ; 80 columns
        jne     .cgabad
        mov     si, msg_gok
        call    puts
        jmp     .gfx
.cgabad:
        mov     si, msg_gbad
        call    puts

.gfx:
        ; --- standard EGA graphics modes 0Dh, 0Eh, 0Fh ---
        mov     ax, 0x000D              ; 320x200 16-colour
        int     0x10
        mov     ah, 0x0F
        int     0x10
        cmp     al, 0x0D
        jne     .gfxbad
        cmp     ah, 40
        jne     .gfxbad
        mov     ax, 0x000E              ; 640x200 16-colour
        int     0x10
        mov     ah, 0x0F
        int     0x10
        cmp     al, 0x0E
        jne     .gfxbad
        cmp     ah, 80
        jne     .gfxbad
        mov     ax, 0x000F              ; 640x350 monochrome
        int     0x10
        mov     ah, 0x0F
        int     0x10
        cmp     al, 0x0F
        jne     .gfxbad
        cmp     ah, 80
        jne     .gfxbad
        mov     si, msg_egok
        call    puts
        jmp     .gchar
.gfxbad:
        mov     si, msg_egbad
        call    puts

.gchar:
        ; --- graphics-mode character output (AH=0Eh in planar mode 0Dh) ---
        mov     ax, 0x000D              ; 320x200 16-colour planar
        int     0x10
        mov     ah, 0x02                ; cursor to row 0, col 0
        xor     bh, bh
        xor     dx, dx
        int     0x10
        mov     ax, 0x0EDB              ; teletype the full-block glyph (all bits)
        mov     bl, 0x0F                ; colour index 15 (all four planes)
        int     0x10
        ; read plane 0 back through the Graphics Controller
        mov     dx, 0x3CE
        mov     al, 0x04                ; read map select
        out     dx, al
        inc     dx
        xor     al, al                  ; plane 0
        out     dx, al
        dec     dx
        mov     al, 0x05                ; mode (read mode 0)
        out     dx, al
        inc     dx
        xor     al, al
        out     dx, al
        dec     dx
        mov     al, 0x06                ; misc
        out     dx, al
        inc     dx
        mov     al, 0x05                ; graphics, A0000 64K aperture
        out     dx, al
        mov     ax, 0xA000
        mov     es, ax
        mov     al, [es:0]              ; the full-block glyph fills every scan
        cmp     al, 0xFF                ; line of its 8-row cell (stride 40)
        jne     .gcharbad
        mov     al, [es:40]
        cmp     al, 0xFF
        jne     .gcharbad
        mov     al, [es:280]            ; row 7, the last scan line of the cell
        cmp     al, 0xFF
        jne     .gcharbad
        ; a space is drawn opaquely: it clears its cell back to index 0
        mov     ah, 0x02                ; cursor back to row 0, col 0
        xor     bh, bh
        xor     dx, dx
        int     0x10
        mov     ax, 0x0E20              ; teletype a space
        mov     bl, 0x0F
        int     0x10
        mov     dx, 0x3CE               ; re-select plane 0 for read-back
        mov     al, 0x04
        out     dx, al
        inc     dx
        xor     al, al
        out     dx, al
        mov     al, [es:0]              ; the block cell is cleared to 0
        test    al, al
        jnz     .gcharbad
        mov     al, [es:40]
        test    al, al
        jnz     .gcharbad
        mov     si, msg_gcok
        call    puts
        jmp     .cgchar
.gcharbad:
        mov     si, msg_gcbad
        call    puts

.cgchar:
        ; --- character output in a CGA-compatible mode (AH=0Eh, mode 4) ---
        mov     ax, 0x0004              ; 320x200 four-colour, two bits/pixel
        int     0x10
        mov     ah, 0x02
        xor     bh, bh
        xor     dx, dx
        int     0x10
        mov     ax, 0x0EDB              ; teletype the full-block glyph
        mov     bl, 0x03                ; CGA colour 3 (both bits set)
        int     0x10
        mov     ax, 0xB800              ; the CGA regen window
        mov     es, ax
        mov     al, [es:0]              ; even scan line, first cell byte
        cmp     al, 0xFF
        jne     .cgcharbad
        mov     al, [es:1]              ; second cell byte (pixels 4-7)
        cmp     al, 0xFF
        jne     .cgcharbad
        mov     al, [es:0x2000]         ; odd scan line sits in the 0x2000 bank
        cmp     al, 0xFF
        jne     .cgcharbad
        ; a space clears the cell opaquely
        mov     ah, 0x02
        xor     bh, bh
        xor     dx, dx
        int     0x10
        mov     ax, 0x0E20
        mov     bl, 0x03
        int     0x10
        mov     al, [es:0]
        test    al, al
        jnz     .cgcharbad
        mov     al, [es:0x2000]
        test    al, al
        jnz     .cgcharbad
        mov     si, msg_cgcok
        call    puts
        jmp     .emode
.cgcharbad:
        mov     si, msg_cgcbad
        call    puts

.emode:
        ; --- ATI enhanced graphics modes 11h/12h (640x480) and 54h (800x600) ---
        mov     ax, 0x0011              ; 640x480 two-colour
        int     0x10
        mov     ah, 0x0F
        int     0x10
        cmp     al, 0x11
        jne     .emodebad
        cmp     ah, 80
        jne     .emodebad
        mov     ax, 0x0012              ; 640x480 sixteen-colour
        int     0x10
        mov     ah, 0x0F
        int     0x10
        cmp     al, 0x12
        jne     .emodebad
        cmp     ah, 80
        jne     .emodebad
        mov     ax, 0x0054              ; 800x600 sixteen-colour
        int     0x10
        mov     ah, 0x0F
        int     0x10
        cmp     al, 0x54
        jne     .emodebad
        cmp     ah, 100                 ; 100 character clocks -> 800 pixels
        jne     .emodebad
        ; read the CRTC back to confirm the enhanced extent was programmed
        mov     dx, 0x3D4
        mov     al, 0x01                ; horizontal display-end
        out     dx, al
        inc     dx
        in      al, dx
        cmp     al, 0x63                ; 99 -> 800 pixels wide
        jne     .emodebad
        mov     dx, 0x3D4
        mov     al, 0x12                ; vertical display-end (low)
        out     dx, al
        inc     dx
        in      al, dx
        cmp     al, 0x57                ; with overflow bit 9 this is 600 lines
        jne     .emodebad
        mov     si, msg_emok
        call    puts
        jmp     .wmode
.emodebad:
        mov     si, msg_embad
        call    puts

.wmode:
        ; --- 132-column text modes 23h (colour) and 37h (mono 132x44) ---
        mov     ax, 0x0023              ; 132x25 colour text
        int     0x10
        mov     ah, 0x0F
        int     0x10
        cmp     al, 0x23
        jne     .wmodebad
        cmp     ah, 132
        jne     .wmodebad
        ; the CRTC was programmed to 132 character clocks wide
        mov     dx, 0x3D4
        mov     al, 0x01
        out     dx, al
        inc     dx
        in      al, dx
        cmp     al, 0x83                ; 131 -> 132 columns
        jne     .wmodebad
        ; text output works at 132 columns: write a cell, read it back
        mov     ah, 0x02
        xor     bh, bh
        xor     dx, dx
        int     0x10
        mov     ax, 0x0941              ; AH=09 write 'A'
        mov     bl, 0x07
        mov     cx, 1
        xor     bh, bh
        int     0x10
        mov     ah, 0x08                ; read char/attr at the cursor
        xor     bh, bh
        int     0x10
        cmp     al, 'A'
        jne     .wmodebad
        mov     ax, 0x0037              ; 132x44 monochrome text
        int     0x10
        mov     ah, 0x0F
        int     0x10
        cmp     al, 0x37
        jne     .wmodebad
        cmp     ah, 132
        jne     .wmodebad
        mov     si, msg_wmok
        call    puts
        jmp     .done
.wmodebad:
        mov     si, msg_wmbad
        call    puts

.done:
        mov     ax, 0x4C00
        int     0x21

state_buf: times 64 db 0
myfont:    times 8 db 0xAA         ; one user glyph: eight rows of 0xAA

; setshow: set mode AL, print SI label, then mode and columns in hex
setshow:
        push    si
        xor     ah, ah                  ; AH=0, AL=mode
        int     0x10
        mov     ah, 0x0F
        int     0x10                    ; AL=mode, AH=cols
        mov     bx, ax                  ; keep mode (bl) and cols (bh)
        pop     si
        call    puts
        mov     al, bl
        call    puthex8                 ; mode
        mov     al, bh
        call    puthex8                 ; columns
        mov     al, 0x0A
        call    putc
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
puthex8:
        push    ax
        push    cx
        mov     cx, 2
.n:     rol     al, 4
        push    ax
        and     al, 0x0F
        add     al, '0'
        cmp     al, '9'
        jbe     .em
        add     al, 7
.em:    call    putc
        pop     ax
        loop    .n
        pop     cx
        pop     ax
        ret

atiid:    db '761295520'
msg_ok:   db 'ATIID-OK', 0x0A, 0
msg_bad:  db 'ATIID-BAD', 0x0A, 0
msg_m0:   db 'M0=', 0
msg_m3:   db 'M3=', 0
msg_m7:   db 'M7=', 0
msg_fok:  db 'FONT-OK', 0x0A, 0
msg_fbad: db 'FONT-BAD', 0x0A, 0
msg_tok:  db 'TTY-OK', 0x0A, 0
msg_tbad: db 'TTY-BAD', 0x0A, 0
msg_xok:  db 'EXT-OK', 0x0A, 0
msg_xbad: db 'EXT-BAD', 0x0A, 0
msg_cok:  db 'CG-OK', 0x0A, 0
msg_cbad: db 'CG-BAD', 0x0A, 0
msg_gok:  db 'CGA-OK', 0x0A, 0
msg_gbad: db 'CGA-BAD', 0x0A, 0
msg_egok: db 'EGAGFX-OK', 0x0A, 0
msg_egbad:db 'EGAGFX-BAD', 0x0A, 0
msg_gcok: db 'GCHAR-OK', 0x0A, 0
msg_gcbad:db 'GCHAR-BAD', 0x0A, 0
msg_cgcok:  db 'CGCHAR-OK', 0x0A, 0
msg_cgcbad: db 'CGCHAR-BAD', 0x0A, 0
msg_emok:   db 'EMODE-OK', 0x0A, 0
msg_embad:  db 'EMODE-BAD', 0x0A, 0
msg_wmok:   db 'WIDE-OK', 0x0A, 0
msg_wmbad:  db 'WIDE-BAD', 0x0A, 0
