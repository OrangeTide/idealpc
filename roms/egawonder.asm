; egawonder.asm - clean-room EGA option ROM for idealpc's ATI EGA Wonder 800
;
; A 32 KB option ROM mapped at C0000. It carries the standard option-ROM header
; and the ATI identity bytes a tool looks for, a POST init that programs the
; power-up text mode and hooks INT 10h, and an INT 10h service that sets and
; reports the IBM EGA modes. Register values follow the public IBM EGA parameter
; tables and the sequences recovered in docs/ega-wonder.md; no ROM code was
; copied. The text modes use the shared 8x8 CP437 font (incbin'd from the same
; font8x8.h the HGC/CGA renderers use), loaded into plane 2 at set-mode. The
; 350-line 8x14 enhanced text and the ATI/graphics extensions come later. See
; REF/cleanroom-atiw800.md for the interface specification.

CPU 286
BITS 16
ORG 0

;================================================================
; option-ROM header and ATI identity
;================================================================
rom_start:
        db      0x55, 0xAA              ; 0x00: option-ROM signature
        db      0x40                    ; 0x02: size in 512-byte blocks (32 KB)
        jmp     init                    ; 0x03: near jump to the POST init entry

        times   0x31-($-rom_start) db 0
        db      "761295520"             ; 0x31: ATI product-ID string

        times   0x40-($-rom_start) db 0
        db      0x31                    ; 0x40: ATI ID byte

        times   0x43-($-rom_start) db 0
        db      0x03                    ; 0x43: board/gate revision

        times   0x50-($-rom_start) db 0
        db      "idealpc egaw 1.0"      ; 0x50: build stamp (our own)

        times   0x11A-($-rom_start) db 0
        db      "idealpc EGA Wonder 800 compatible, Version 1.03 ", 0

;================================================================
; POST init: program the power-up mode and hook INT 10h, then
; far-return to the system POST.
;================================================================
init:
        pusha
        push    ds
        push    es

        mov     ax, cs
        mov     ds, ax                  ; ROM data for the mode tables

        mov     al, 0x03                ; power-up mode: 80x25 colour text
        call    set_mode

        xor     ax, ax                  ; hook INT 10h -> CS:int10
        mov     es, ax
        mov     word [es:0x40], int10
        mov     [es:0x42], cs

        pop     es
        pop     ds
        popa
        retf

;================================================================
; INT 10h handler. Services the standard set of text calls; any
; other function returns without action.
;================================================================
int10:
        cmp     ah, 0x00
        je      .setmode
        cmp     ah, 0x01
        je      .setcshape
        cmp     ah, 0x02
        je      .setcpos
        cmp     ah, 0x03
        je      .getcpos
        cmp     ah, 0x05
        je      .setpage
        cmp     ah, 0x06
        je      .scrollup
        cmp     ah, 0x07
        je      .scrolldn
        cmp     ah, 0x08
        je      .readcell
        cmp     ah, 0x09
        je      .writecell
        cmp     ah, 0x0A
        je      .writechr
        cmp     ah, 0x0E
        je      .tty
        cmp     ah, 0x0F
        je      .getmode
        cmp     ah, 0x11
        je      .chargen
        cmp     ah, 0x1A
        je      .dcc
        cmp     ah, 0x1B
        je      .funcstate
        iret

;---- AH=00: set mode ----
.setmode:
        push    ds
        pusha
        mov     bx, cs
        mov     ds, bx                  ; ROM data for the tables
        call    set_mode                ; AL = mode number
        popa
        pop     ds
        iret

;---- AH=0F: get mode ----
.getmode:
        push    ds
        mov     bx, 0x40
        mov     ds, bx                  ; BDA segment 0x0040
        mov     al, [0x49]              ; current mode
        mov     ah, [0x4A]              ; columns (low byte)
        mov     bh, [0x62]              ; active page
        pop     ds
        iret

;---- AH=1Ah: read/write display combination code (ATI/VGA style) ----
.dcc:
        call    ati_enhanced            ; AH=1Ah is an ATI/VGA extension
        jnc     .dcc_gated              ; disabled: act as a plain EGA
        cmp     al, 0x00
        je      .dcc_read
        cmp     al, 0x01
        je      .dcc_write
.dcc_gated:
        iret
.dcc_read:
        push    ds
        mov     bx, 0x40
        mov     ds, bx
        mov     bl, [0x8A]              ; stored DCC, if any
        test    bl, bl
        jnz     .dcc_have
        mov     bl, 0x04                ; EGA + colour display
        cmp     byte [0x49], 0x07
        jne     .dcc_have
        mov     bl, 0x05                ; EGA + monochrome display
.dcc_have:
        mov     bh, 0x00                ; no alternate display
        pop     ds
        mov     al, 0x1A                ; function supported
        iret
.dcc_write:
        push    ds
        mov     ax, 0x40
        mov     ds, ax
        mov     [0x8A], bl              ; remember the active code
        pop     ds
        mov     al, 0x1A
        iret

;---- AH=1Bh: return functionality/state information (ES:DI = 64-byte block) ----
.funcstate:
        call    ati_enhanced            ; AH=1Bh is an ATI/VGA extension
        jnc     .funcstate_gated        ; disabled: act as a plain EGA
        push    ds
        push    si
        push    di
        push    ax
        push    bx
        push    cx
        push    dx
        mov     ax, func_table          ; DWORD far pointer to the static table
        mov     [es:di], ax
        mov     ax, cs
        mov     [es:di + 2], ax
        mov     ax, 0x40
        mov     ds, ax                  ; BDA
        mov     al, [0x49]
        mov     [es:di + 4], al         ; current mode
        mov     ax, [0x4A]
        mov     [es:di + 5], ax         ; columns
        mov     ax, [0x4C]
        mov     [es:di + 7], ax         ; regen length
        mov     ax, [0x4E]
        mov     [es:di + 9], ax         ; regen start
        push    di                      ; cursor positions for 8 pages
        add     di, 11
        mov     si, 0x50
        mov     cx, 16
.fs_cur:
        mov     al, [si]
        mov     [es:di], al
        inc     si
        inc     di
        loop    .fs_cur
        pop     di
        mov     ax, [0x60]
        mov     [es:di + 27], ax        ; cursor type
        mov     al, [0x62]
        mov     [es:di + 29], al        ; active page
        mov     ax, [0x63]
        mov     [es:di + 30], ax        ; CRTC base port
        mov     al, [0x65]
        mov     [es:di + 32], al        ; current 3x8 register
        mov     al, [0x66]
        mov     [es:di + 33], al        ; current 3x9 register
        mov     al, [0x84]
        inc     al
        mov     [es:di + 34], al        ; rows
        mov     ax, [0x85]
        mov     [es:di + 35], ax        ; character height
        mov     al, 0x04                ; active DCC
        cmp     byte [0x49], 0x07
        jne     .fs_dcc
        mov     al, 0x05
.fs_dcc:
        mov     [es:di + 37], al
        mov     byte [es:di + 38], 0    ; alternate DCC
        mov     word [es:di + 39], 16   ; number of colours
        mov     byte [es:di + 41], 8    ; number of pages
        mov     byte [es:di + 42], 0    ; scan lines: 0 = 200
        mov     byte [es:di + 43], 0    ; primary character block
        mov     byte [es:di + 44], 0    ; secondary character block
        mov     byte [es:di + 45], 0    ; miscellaneous state flags
        push    di                      ; zero the reserved tail (46..63)
        add     di, 46
        mov     cx, 64 - 46
        xor     al, al
.fs_zero:
        mov     [es:di], al
        inc     di
        loop    .fs_zero
        pop     di
        pop     dx
        pop     cx
        pop     bx
        pop     ax
        pop     di
        pop     si
        pop     ds
        mov     al, 0x1B                ; function supported
        iret
.funcstate_gated:
        iret

;---- AH=11h: character generator (font load/select) ----
; Implemented: AL=01h/11h load ROM 8x14, AL=02h/12h load ROM 8x8, AL=30h
; return font information. The 1xh variants recompute the text row count.
; User-supplied fonts (AL=00h/10h) and the INT 1Fh/43h pointer calls
; (AL=20h-23h) are not yet implemented and return without action.
.chargen:
        cmp     al, 0x00
        je      .cg_user
        cmp     al, 0x10
        je      .cg_user
        cmp     al, 0x01
        je      .cg_r14
        cmp     al, 0x11
        je      .cg_r14
        cmp     al, 0x02
        je      .cg_r8
        cmp     al, 0x12
        je      .cg_r8
        cmp     al, 0x20
        je      .cg_i1f
        cmp     al, 0x21
        je      .cg_i43u
        cmp     al, 0x22
        je      .cg_i43_14
        cmp     al, 0x23
        je      .cg_i43_8
        cmp     al, 0x30
        je      .cg_info
        iret

;---- AH=11h AL=00h/10h: load a user font (ES:BP=table, CX=count, ----
;---- DX=first char, BH=bytes per char) ----
.cg_user:
        push    bp
        mov     bp, sp
        sub     sp, 10                  ; locals (see offsets below)
        push    ds
        push    es
        push    bx
        push    cx
        push    dx
        push    si
        push    di
        mov     [bp - 10], ax           ; subfunction (al)
        mov     [bp - 2], cx            ; glyph count
        mov     al, bh
        xor     ah, ah
        mov     [bp - 4], ax            ; bytes per glyph
        mov     ax, es
        mov     [bp - 8], ax            ; caller font segment
        mov     ax, dx                  ; first character code
        mov     cl, 5
        shl     ax, cl
        mov     [bp - 6], ax            ; dest offset = first * 32
        call    font_plane_on
        mov     ax, [bp - 8]
        mov     ds, ax                  ; source segment = caller ES
        mov     si, [bp]                ; source offset = caller BP
        mov     ax, 0xA000
        mov     es, ax
        mov     di, [bp - 6]
.cgu_loop:
        mov     cx, [bp - 2]            ; glyphs left
        test    cx, cx
        jz      .cgu_done
        mov     cx, [bp - 4]            ; bytes this glyph
        rep     movsb                   ; DS:SI -> ES:DI
        mov     ax, 32
        sub     ax, [bp - 4]
        add     di, ax                  ; step to the next 32-byte slot
        dec     word [bp - 2]
        jmp     .cgu_loop
.cgu_done:
        mov     ax, 0x40
        mov     ds, ax
        mov     bl, 0x0E                ; colour regen at B8000
        cmp     byte [0x49], 0x07
        jne     .cgu_rc
        mov     bl, 0x0A                ; mono regen at B0000
.cgu_rc:
        call    font_plane_off
        mov     al, [bp - 10]           ; subfunction
        test    al, 0x10                ; 10h recomputes rows
        jz      .cgu_norec
        mov     al, [bp - 4]            ; points per glyph
        call    font_recompute
.cgu_norec:
        pop     di
        pop     si
        pop     dx
        pop     cx
        pop     bx
        pop     es
        pop     ds
        add     sp, 10
        pop     bp
        iret

.cg_r14:
        push    bp
        mov     bp, sp
        push    ax                      ; [bp-2] subfunction
        mov     ax, 14
        push    ax                      ; [bp-4] points per glyph
        mov     cx, 14
        mov     si, font_8x14
        jmp     .cg_rom
.cg_r8:
        push    bp
        mov     bp, sp
        push    ax
        mov     ax, 8
        push    ax                      ; [bp-4] points per glyph
        mov     cx, 8
        mov     si, font_8x8
.cg_rom:
        push    ds
        push    es
        push    bx
        push    cx
        push    dx
        push    si
        push    di
        mov     ax, cs
        mov     ds, ax                  ; ROM data for load_font
        call    load_font               ; SI = font, CX = rows
        mov     ax, 0x40
        mov     ds, ax
        mov     bl, 0x0E                ; colour regen at B8000
        cmp     byte [0x49], 0x07
        jne     .cg_rc
        mov     bl, 0x0A                ; mono regen at B0000
.cg_rc:
        call    font_plane_off          ; restore the text data path
        mov     al, [bp - 2]            ; subfunction
        test    al, 0x10                ; the 1xh variants recompute rows
        jz      .cg_norec
        mov     al, [bp - 4]            ; points per glyph
        call    font_recompute
.cg_norec:
        pop     di
        pop     si
        pop     dx
        pop     cx
        pop     bx
        pop     es
        pop     ds
        add     sp, 4                   ; drop the two locals
        pop     bp
        iret

;---- AH=11h AL=30h: return font pointer (BH selects the block) ----
.cg_info:
        push    ds
        mov     cx, 14                  ; default: ROM 8x14
        mov     bp, font_8x14
        cmp     bh, 0x03                ; BH=3 selects the ROM 8x8 set
        jne     .cgi_have
        mov     cx, 8
        mov     bp, font_8x8
.cgi_have:
        mov     ax, 0x40
        mov     ds, ax
        mov     dl, [0x84]              ; rows - 1
        pop     ds
        mov     ax, cs
        mov     es, ax                  ; ES:BP = font pointer, CX = points
        iret

;---- AH=11h AL=20h: point INT 1Fh at a user graphics font (ES:BP) ----
.cg_i1f:
        push    ds
        push    ax
        xor     ax, ax
        mov     ds, ax                  ; interrupt vector table
        mov     [0x007C], bp
        mov     [0x007E], es
        pop     ax
        pop     ds
        iret

;---- AH=11h AL=21h: point INT 43h at a user font (ES:BP, CX points, ----
;---- BL row code) ----
.cg_i43u:
        push    ds
        push    ax
        push    cx
        push    dx
        xor     ax, ax
        mov     ds, ax
        mov     [0x010C], bp
        mov     [0x010E], es
        call    .cg_setrows             ; ax = rows (cx preserved = points)
        mov     dx, 0x40
        mov     ds, dx
        dec     ax
        mov     [0x84], al              ; rows - 1
        mov     [0x85], cx              ; points
        pop     dx
        pop     cx
        pop     ax
        pop     ds
        iret

;---- AH=11h AL=22h: point INT 43h at the ROM 8x14 font, BL row code ----
.cg_i43_14:
        push    ds
        push    ax
        push    cx
        push    dx
        xor     ax, ax
        mov     ds, ax
        mov     word [0x010C], font_8x14
        mov     [0x010E], cs
        mov     cx, 14
        call    .cg_setrows
        mov     dx, 0x40
        mov     ds, dx
        dec     ax
        mov     [0x84], al
        mov     [0x85], cx
        pop     dx
        pop     cx
        pop     ax
        pop     ds
        iret

;---- AH=11h AL=23h: point INT 43h at the ROM 8x8 font, BL row code ----
.cg_i43_8:
        push    ds
        push    ax
        push    cx
        push    dx
        xor     ax, ax
        mov     ds, ax
        mov     word [0x010C], font_8x8
        mov     [0x010E], cs
        mov     cx, 8
        call    .cg_setrows
        mov     dx, 0x40
        mov     ds, dx
        dec     ax
        mov     [0x84], al
        mov     [0x85], cx
        pop     dx
        pop     cx
        pop     ax
        pop     ds
        iret

;---- row-count selector for AL=21h-23h: BL code (0=DL, 1=14, 2=25, ----
;---- 3=43) -> AX = rows. Preserves CX. ----
.cg_setrows:
        cmp     bl, 0x01
        je      .csr_14
        cmp     bl, 0x02
        je      .csr_25
        cmp     bl, 0x03
        je      .csr_43
        mov     al, dl                  ; code 0: caller row count in DL
        xor     ah, ah
        ret
.csr_14:
        mov     ax, 14
        ret
.csr_25:
        mov     ax, 25
        ret
.csr_43:
        mov     ax, 43
        ret

;---- AH=01: set cursor shape (CH=start line, CL=end line) ----
.setcshape:
        push    ds
        push    ax
        push    dx
        mov     ax, 0x40
        mov     ds, ax
        mov     [0x60], cx              ; BDA cursor type (CL=end, CH=start)
        mov     dx, [0x63]              ; CRTC base
        mov     al, 0x0A
        out     dx, al
        inc     dx
        mov     al, ch                  ; cursor start
        out     dx, al
        dec     dx
        mov     al, 0x0B
        out     dx, al
        inc     dx
        mov     al, cl                  ; cursor end
        out     dx, al
        pop     dx
        pop     ax
        pop     ds
        iret

;---- AH=02: set cursor position (BH=page, DH=row, DL=col) ----
.setcpos:
        push    ds
        push    ax
        push    bx
        push    si
        mov     ax, 0x40
        mov     ds, ax
        mov     al, bh                  ; page
        xor     ah, ah
        mov     si, ax
        shl     si, 1
        mov     [si + 0x50], dx         ; DL=col, DH=row
        mov     al, [0x62]              ; active page?
        cmp     al, bh
        jne     .scp_skip
        call    sync_cursor
.scp_skip:
        pop     si
        pop     bx
        pop     ax
        pop     ds
        iret

;---- AH=03: get cursor position/shape (BH=page) ----
.getcpos:
        push    ds
        push    si
        mov     cx, 0x40
        mov     ds, cx
        mov     al, bh
        xor     ah, ah
        mov     si, ax
        shl     si, 1
        mov     dx, [si + 0x50]         ; DL=col, DH=row
        mov     cx, [0x60]              ; cursor shape
        pop     si
        pop     ds
        iret

;---- AH=05: set active display page (AL=page) ----
.setpage:
        push    ds
        push    ax
        push    bx
        push    cx
        push    dx
        and     al, 0x07
        mov     bl, al                  ; page
        mov     ax, 0x40
        mov     ds, ax
        mov     [0x62], bl              ; active display page
        mov     al, bl
        xor     ah, ah
        mov     cx, [0x4C]              ; page size (bytes)
        shr     cx, 1                   ; words
        mul     cx                      ; ax = page * words
        mov     bx, ax                  ; start address (words)
        shl     ax, 1
        mov     [0x4E], ax              ; current page byte offset
        mov     dx, [0x63]              ; CRTC base
        mov     al, 0x0C
        out     dx, al
        inc     dx
        mov     al, bh                  ; start address high
        out     dx, al
        dec     dx
        mov     al, 0x0D
        out     dx, al
        inc     dx
        mov     al, bl                  ; start address low
        out     dx, al
        call    sync_cursor
        pop     dx
        pop     cx
        pop     bx
        pop     ax
        pop     ds
        iret

;---- AH=06: scroll window up (AL=lines, BH=attr, CX=top-left, DX=bottom-right) ----
.scrollup:
        push    ds
        push    es
        push    ax
        push    bx
        push    cx
        push    dx
        push    si
        push    di
        push    bp
        mov     bl, al                  ; line count (keep BH=attr)
        mov     ax, 0x40
        mov     ds, ax
        call    set_es_vid
        mov     al, [0x62]
        xor     ah, ah
        mov     bp, ax                  ; active page
        mov     al, bl                  ; line count
        call    scroll_up_n
        pop     bp
        pop     di
        pop     si
        pop     dx
        pop     cx
        pop     bx
        pop     ax
        pop     es
        pop     ds
        iret

;---- AH=07: scroll window down ----
.scrolldn:
        push    ds
        push    es
        push    ax
        push    bx
        push    cx
        push    dx
        push    si
        push    di
        push    bp
        mov     bl, al
        mov     ax, 0x40
        mov     ds, ax
        call    set_es_vid
        mov     al, [0x62]
        xor     ah, ah
        mov     bp, ax
        mov     al, bl
        call    scroll_down_n
        pop     bp
        pop     di
        pop     si
        pop     dx
        pop     cx
        pop     bx
        pop     ax
        pop     es
        pop     ds
        iret

;---- AH=08: read char/attr at cursor (BH=page) -> AL=char, AH=attr ----
.readcell:
        push    ds
        push    es
        push    bx
        push    cx
        push    dx
        push    si
        push    di
        push    bp
        mov     ax, 0x40
        mov     ds, ax
        call    set_es_vid
        mov     al, bh
        xor     ah, ah
        mov     bp, ax                  ; page
        mov     bx, ax
        shl     bx, 1
        mov     dx, [bx + 0x50]
        call    coff                    ; di = byte offset
        mov     al, [es:di]             ; character
        mov     ah, [es:di + 1]         ; attribute
        pop     bp
        pop     di
        pop     si
        pop     dx
        pop     cx
        pop     bx
        pop     es
        pop     ds
        iret

;---- AH=09: write char+attr at cursor (AL=char, BL=attr, BH=page, CX=count) ----
.writecell:
        call    is_gfx_char
        jc      .writecell_gfx
        push    ds
        push    es
        push    ax
        push    bx
        push    cx
        push    dx
        push    si
        push    di
        push    bp
        mov     dl, al                  ; char
        mov     dh, bl                  ; attr
        push    dx                      ; stash char/attr
        mov     si, cx                  ; count
        mov     ax, 0x40
        mov     ds, ax
        call    set_es_vid
        mov     al, bh
        xor     ah, ah
        mov     bp, ax                  ; page
        mov     bx, ax
        shl     bx, 1
        mov     dx, [bx + 0x50]
        call    coff
        pop     ax                      ; al=char, ah=attr
        mov     cx, si
        test    cx, cx
        jz      .wc9_done
.wc9_loop:
        mov     [es:di], al
        mov     [es:di + 1], ah
        add     di, 2
        loop    .wc9_loop
.wc9_done:
        pop     bp
        pop     di
        pop     si
        pop     dx
        pop     cx
        pop     bx
        pop     ax
        pop     es
        pop     ds
        iret

; AH=09 in a planar graphics mode: rasterise the glyph CX times along
; the row at the cursor. BL carries the pixel colour (bit 7 = XOR).
.writecell_gfx:
        push    ds
        pusha
        mov     si, cx                  ; replication count (save before CH reused)
        mov     ch, bl                  ; CH = colour
        mov     dl, bh                  ; DL = page (temporary)
        mov     bh, al                  ; BH = character (survives the loop)
        mov     ax, 0x40
        mov     ds, ax
        mov     al, dl                  ; page
        xor     ah, ah
        mov     di, ax
        shl     di, 1
        mov     dx, [di + 0x50]         ; DH = row, DL = column
        test    si, si
        jz      .wc9g_done
.wc9g_loop:
        mov     al, bh                  ; character
        call    draw_glyph              ; preserves all registers
        inc     dl                      ; advance one cell column
        dec     si
        jnz     .wc9g_loop
.wc9g_done:
        popa
        pop     ds
        iret

;---- AH=0A: write char only at cursor (AL=char, BH=page, CX=count) ----
.writechr:
        call    is_gfx_char
        jc      .writechr_gfx
        push    ds
        push    es
        push    ax
        push    bx
        push    cx
        push    dx
        push    si
        push    di
        push    bp
        push    ax                      ; stash char
        mov     si, cx                  ; count
        mov     ax, 0x40
        mov     ds, ax
        call    set_es_vid
        mov     al, bh
        xor     ah, ah
        mov     bp, ax                  ; page
        mov     bx, ax
        shl     bx, 1
        mov     dx, [bx + 0x50]
        call    coff
        pop     ax                      ; al = char
        mov     cx, si
        test    cx, cx
        jz      .wca_done
.wca_loop:
        mov     [es:di], al
        add     di, 2
        loop    .wca_loop
.wca_done:
        pop     bp
        pop     di
        pop     si
        pop     dx
        pop     cx
        pop     bx
        pop     ax
        pop     es
        pop     ds
        iret

; AH=0A in a planar graphics mode: like AH=09 but the colour is taken
; from BL (there is no separate attribute byte in graphics).
.writechr_gfx:
        push    ds
        pusha
        mov     si, cx                  ; replication count
        mov     ch, bl                  ; CH = colour
        mov     dl, bh                  ; DL = page (temporary)
        mov     bh, al                  ; BH = character
        mov     ax, 0x40
        mov     ds, ax
        mov     al, dl
        xor     ah, ah
        mov     di, ax
        shl     di, 1
        mov     dx, [di + 0x50]         ; DH = row, DL = column
        test    si, si
        jz      .wcag_done
.wcag_loop:
        mov     al, bh
        call    draw_glyph
        inc     dl
        dec     si
        jnz     .wcag_loop
.wcag_done:
        popa
        pop     ds
        iret

;---- AH=0E: teletype output (AL=char), active page ----
.tty:
        call    is_gfx_char
        jc      .tty_gfx
        push    ds
        push    es
        push    ax
        push    bx
        push    cx
        push    dx
        push    si
        push    di
        push    bp
        mov     cl, al                  ; char
        mov     ax, 0x40
        mov     ds, ax
        call    set_es_vid
        mov     al, [0x62]              ; active page
        xor     ah, ah
        mov     bp, ax                  ; page for coff
        mov     bx, ax
        shl     bx, 1
        mov     dx, [bx + 0x50]         ; DL=col, DH=row
        cmp     cl, 0x0D
        je      .tt_cr
        cmp     cl, 0x0A
        je      .tt_nl
        cmp     cl, 0x08
        je      .tt_bs
        cmp     cl, 0x07
        je      .tt_done                ; bell: no action
        ; printable character
        call    coff                    ; di = byte offset
        mov     [es:di], cl             ; write char, keep attribute
        inc     dl
        mov     al, [0x4A]              ; columns
        cmp     dl, al
        jb      .tt_store
        mov     dl, 0                   ; wrap to next line
        jmp     .tt_nl
.tt_cr:
        mov     dl, 0
        jmp     .tt_store
.tt_bs:
        cmp     dl, 0
        je      .tt_store
        dec     dl
        jmp     .tt_store
.tt_nl:
        mov     al, [0x84]              ; rows - 1
        cmp     dh, al
        jae     .tt_scroll
        inc     dh
        jmp     .tt_store
.tt_scroll:
        call    scroll_one_up           ; preserves DX
.tt_store:
        mov     al, [0x62]
        xor     ah, ah
        mov     bx, ax
        shl     bx, 1
        mov     [bx + 0x50], dx
        call    sync_cursor
.tt_done:
        pop     bp
        pop     di
        pop     si
        pop     dx
        pop     cx
        pop     bx
        pop     ax
        pop     es
        pop     ds
        iret

; AH=0E teletype in a planar graphics mode: rasterise the glyph at the
; cursor (colour from BL), advance the cursor, and scroll the pixels
; when it falls off the bottom. CR, LF, backspace and bell behave as in
; the text path.
.tty_gfx:
        push    ds
        pusha
        mov     ch, bl                  ; CH = colour
        mov     bh, al                  ; BH = character
        mov     ax, 0x40
        mov     ds, ax
        mov     al, [0x62]              ; active page
        xor     ah, ah
        mov     di, ax
        shl     di, 1
        mov     dx, [di + 0x50]         ; DH = row, DL = column
        mov     al, bh                  ; recover the character
        cmp     al, 0x0D
        je      .ttg_cr
        cmp     al, 0x0A
        je      .ttg_nl
        cmp     al, 0x08
        je      .ttg_bs
        cmp     al, 0x07
        je      .ttg_done               ; bell: no action
        call    draw_glyph              ; draw (AL char, CH colour, DX cursor)
        inc     dl
        mov     al, [0x4A]              ; columns
        cmp     dl, al
        jb      .ttg_store
        mov     dl, 0                   ; wrap to the next line
        jmp     .ttg_nl
.ttg_cr:
        mov     dl, 0
        jmp     .ttg_store
.ttg_bs:
        cmp     dl, 0
        je      .ttg_store
        dec     dl
        jmp     .ttg_store
.ttg_nl:
        mov     al, [0x84]              ; rows - 1
        cmp     dh, al
        jae     .ttg_scroll
        inc     dh
        jmp     .ttg_store
.ttg_scroll:
        call    scroll_gfx              ; preserves DX
.ttg_store:
        mov     al, [0x62]
        xor     ah, ah
        mov     di, ax
        shl     di, 1
        mov     [di + 0x50], dx         ; store the new cursor position
.ttg_done:
        popa
        pop     ds
        iret

;================================================================
; is_gfx_char: set CF if the current mode (BDA 40:49) is a graphics
; mode where character output must rasterise a glyph rather than write
; a text cell: the CGA-compatible modes 4/5/6 or the native planar
; modes 0Dh-10h. Preserves every register except flags.
;================================================================
is_gfx_char:
        push    ax
        push    ds
        mov     ax, 0x40
        mov     ds, ax
        mov     al, [0x49]
        cmp     al, 0x04
        jb      .ig_no
        cmp     al, 0x06
        jbe     .ig_yes                 ; CGA graphics 4/5/6
        cmp     al, 0x0D
        jb      .ig_no
        cmp     al, 0x12
        jbe     .ig_yes                 ; planar 0Dh-12h (incl 640x480)
        cmp     al, 0x54
        je      .ig_yes                 ; 800x600
        jmp     .ig_no
.ig_yes:
        pop     ds
        pop     ax
        stc
        ret
.ig_no:
        pop     ds
        pop     ax
        clc
        ret

;================================================================
; draw_glyph: dispatch one glyph draw by mode. DS = 0x0040 on entry.
; AL = character, CH = colour, DH = row, DL = column. The planar and
; CGA writers both preserve every register, so this is a tail call.
;================================================================
draw_glyph:
        push    ax
        push    ds
        mov     al, [0x49]
        cmp     al, 0x06
        ja      .dg_planar
        pop     ds
        pop     ax
        jmp     cga_glyph
.dg_planar:
        pop     ds
        pop     ax
        jmp     gfx_glyph

;================================================================
; scroll_gfx: dispatch a one-row graphics scroll by mode. DS = 0x0040.
;================================================================
scroll_gfx:
        push    ax
        push    ds
        mov     al, [0x49]
        cmp     al, 0x06
        ja      .sg_planar
        pop     ds
        pop     ax
        jmp     cga_scroll_up
.sg_planar:
        pop     ds
        pop     ax
        jmp     gfx_scroll_up

;================================================================
; gfx_glyph: draw one character glyph into the planar frame buffer.
; AL = character, CH = colour (bit 7 = XOR), DH = row, DL = column.
; DS = 0x0040 (BDA) on entry. The glyph comes from the INT 43h font
; pointer with the cell height in BDA 40:85, so a user-loaded 256-
; glyph graphics font is honoured. Preserves DX; clobbers the rest.
; The draw is opaque (background index 0) unless the XOR bit is set.
;================================================================
gfx_glyph:
        pusha
        push    ds
        push    es
        push    ax                      ; stash the character
        mov     bl, dl                  ; byte offset = row*height*stride + col
        xor     bh, bh
        mov     al, dh
        mul     byte [0x85]             ; ax = row * cell height
        mov     bp, [0x4A]              ; stride = columns (bytes per scan line)
        mul     bp                      ; ax = top scan line * stride
        add     ax, bx                  ; + column
        mov     di, ax
        mov     cl, [0x85]              ; loop count = cell height
        mov     bl, ch
        and     bl, 0x0F                ; bl = foreground index
        pop     ax                      ; al = character
        mul     byte [0x85]             ; ax = character * height (glyph offset)
        xor     dx, dx
        mov     ds, dx                  ; segment 0: the interrupt vectors
        mov     si, [0x010C]            ; INT 43h offset (graphics font)
        mov     dx, [0x010E]            ; INT 43h segment
        add     si, ax                  ; si -> glyph scan lines
        mov     ds, dx                  ; DS:SI = font
        mov     ax, 0xA000
        mov     es, ax                  ; ES = planar aperture
        ; static Graphics Controller state: enable set/reset on all planes
        mov     dx, 0x3CE
        mov     al, 0x01
        out     dx, al
        inc     dx
        mov     al, 0x0F
        out     dx, al
        test    ch, 0x80
        jnz     .gg_xor
        ; --- opaque loop: clear the cell row to index 0, then draw foreground ---
.gg_norm:
        mov     bh, [si]                ; glyph scan line
        inc     si
        mov     dx, 0x3CE
        mov     al, 0x00                ; set/reset = 0 (background)
        out     dx, al
        inc     dx
        mov     al, 0x00
        out     dx, al
        mov     dx, 0x3CE
        mov     al, 0x08                ; bit mask = all pixels
        out     dx, al
        inc     dx
        mov     al, 0xFF
        out     dx, al
        mov     al, [es:di]             ; latch load
        mov     [es:di], al             ; write background
        mov     dx, 0x3CE
        mov     al, 0x00                ; set/reset = foreground
        out     dx, al
        inc     dx
        mov     al, bl
        out     dx, al
        mov     dx, 0x3CE
        mov     al, 0x08                ; bit mask = glyph
        out     dx, al
        inc     dx
        mov     al, bh
        out     dx, al
        mov     al, [es:di]             ; latch load
        mov     [es:di], al             ; write foreground where glyph = 1
        add     di, bp
        dec     cl
        jnz     .gg_norm
        jmp     .gg_restore
        ; --- XOR loop: exclusive-or the foreground glyph over the pixels ---
.gg_xor:
        mov     dx, 0x3CE
        mov     al, 0x03                ; data rotate / function = XOR
        out     dx, al
        inc     dx
        mov     al, 0x18
        out     dx, al
        mov     dx, 0x3CE
        mov     al, 0x00                ; set/reset = foreground
        out     dx, al
        inc     dx
        mov     al, bl
        out     dx, al
.gg_xloop:
        mov     bh, [si]
        inc     si
        mov     dx, 0x3CE
        mov     al, 0x08                ; bit mask = glyph
        out     dx, al
        inc     dx
        mov     al, bh
        out     dx, al
        mov     al, [es:di]
        mov     [es:di], al
        add     di, bp
        dec     cl
        jnz     .gg_xloop
.gg_restore:
        ; return the Graphics Controller to its passive defaults
        mov     dx, 0x3CE
        mov     al, 0x00
        out     dx, al
        inc     dx
        mov     al, 0x00
        out     dx, al                  ; set/reset = 0
        mov     dx, 0x3CE
        mov     al, 0x01
        out     dx, al
        inc     dx
        mov     al, 0x00
        out     dx, al                  ; enable set/reset = 0
        mov     dx, 0x3CE
        mov     al, 0x03
        out     dx, al
        inc     dx
        mov     al, 0x00
        out     dx, al                  ; function = 0
        mov     dx, 0x3CE
        mov     al, 0x08
        out     dx, al
        inc     dx
        mov     al, 0xFF
        out     dx, al                  ; bit mask = all
        pop     es
        pop     ds
        popa
        ret

;================================================================
; gfx_scroll_up: scroll the planar graphics screen up by one text
; row (one cell height of scan lines) and clear the exposed bottom
; cell. DS = 0x0040 (BDA) on entry. Clobbers the general registers.
;================================================================
gfx_scroll_up:
        pusha
        push    es
        mov     ax, 0xA000
        mov     es, ax
        mov     bp, [0x4A]              ; stride
        mov     al, [0x85]
        mul     bp                      ; ax = height*stride = one text row
        mov     bx, ax                  ; bx = shift (bytes per text row)
        ; write mode 1: a read latches four planes, a write copies them
        mov     dx, 0x3CE
        mov     al, 0x05
        out     dx, al
        inc     dx
        mov     al, 0x01
        out     dx, al
        mov     si, bx                  ; source = first byte of the second row
        xor     di, di                  ; destination = top of the screen
        mov     al, [0x84]              ; rows - 1 text rows to move
        xor     ah, ah
        mul     bx                      ; ax = (rows-1)*shift bytes to copy
        mov     cx, ax
.gs_copy:
        mov     al, [es:si]
        mov     [es:di], al
        inc     si
        inc     di
        loop    .gs_copy
        ; clear the exposed bottom row to index 0 (write mode 0, set/reset 0)
        mov     dx, 0x3CE
        mov     al, 0x05
        out     dx, al
        inc     dx
        mov     al, 0x00
        out     dx, al                  ; write mode 0
        mov     dx, 0x3CE
        mov     al, 0x00
        out     dx, al
        inc     dx
        mov     al, 0x00
        out     dx, al                  ; set/reset = 0
        mov     dx, 0x3CE
        mov     al, 0x01
        out     dx, al
        inc     dx
        mov     al, 0x0F
        out     dx, al                  ; enable set/reset = all
        mov     dx, 0x3CE
        mov     al, 0x08
        out     dx, al
        inc     dx
        mov     al, 0xFF
        out     dx, al                  ; bit mask = all
        mov     cx, bx                  ; one text row of bytes
.gs_clear:
        mov     al, [es:di]
        mov     [es:di], al
        inc     di
        loop    .gs_clear
        ; restore the Graphics Controller defaults
        mov     dx, 0x3CE
        mov     al, 0x01
        out     dx, al
        inc     dx
        mov     al, 0x00
        out     dx, al                  ; enable set/reset = 0
        pop     es
        popa
        ret

;================================================================
; cga_expand: expand an 8-pixel glyph scan line (AL) into a two-bits-
; per-pixel CGA pair in BX. AH = the 2-bit foreground colour. On
; return BH holds pixels 0-3 (leftmost in the high bits) and BL holds
; pixels 4-7; a glyph 0 bit leaves its field 0 (opaque background).
; Clobbers AL; preserves CX.
;================================================================
cga_expand:
        push    cx
        xor     bx, bx
        mov     cx, 8
.ce_loop:
        shl     bx, 2
        shl     al, 1                   ; CF = next glyph pixel (MSB first)
        jnc     .ce_next
        or      bl, ah                  ; set this pixel to the foreground
.ce_next:
        loop    .ce_loop
        pop     cx
        ret

;================================================================
; cga_glyph: draw one character glyph into a CGA-compatible graphics
; mode (4/5/6). AL = character, CH = colour, DH = row, DL = column,
; DS = 0x0040 (BDA) on entry. The regen buffer at B800 is odd/even
; banked: even scan lines at offset 0, odd at 0x2000, 80 bytes per
; line. Modes 4/5 pack two bits per pixel; mode 6 packs one. The glyph
; comes from the INT 43h font with an 8-line cell. Opaque (background
; index 0); preserves every register.
;================================================================
cga_glyph:
        pusha
        push    ds
        push    es
        push    ax                      ; stash the character
        mov     ax, 0xB800
        mov     es, ax
        mov     bp, 0                   ; BP = one-bit-per-pixel flag
        mov     al, [0x49]
        cmp     al, 0x06
        jne     .cg_bppset
        mov     bp, 1                   ; mode 6 is one bit per pixel
.cg_bppset:
        ; DI = row*320 (four banked lines per text row * 80) + byte column
        mov     bl, dl                  ; column
        xor     bh, bh
        test    bp, bp
        jnz     .cg_1col
        shl     bx, 1                   ; two bytes per cell column at 2bpp
.cg_1col:
        mov     al, dh                  ; row
        xor     ah, ah
        mov     dx, 320
        mul     dx                      ; ax = row * 320
        add     ax, bx
        mov     di, ax
        pop     ax                      ; al = character
        mul     byte [0x85]             ; ax = character * cell height (8)
        xor     bx, bx
        mov     ds, bx                  ; segment 0: the interrupt vectors
        mov     si, [0x010C]            ; INT 43h offset (graphics font)
        mov     dx, [0x010E]            ; INT 43h segment
        add     si, ax                  ; si -> glyph scan lines
        mov     ds, dx                  ; DS:SI = font
        mov     dl, 4                   ; four banked line pairs make a cell
.cg_pair:
        ; even scan line of the pair, at DI
        mov     al, [si]
        inc     si
        test    bp, bp
        jnz     .cg_e1
        mov     ah, ch
        and     ah, 0x03
        call    cga_expand
        mov     [es:di], bh
        mov     [es:di + 1], bl
        jmp     .cg_odd
.cg_e1:
        mov     [es:di], al
.cg_odd:
        ; odd scan line of the pair, 0x2000 higher
        mov     al, [si]
        inc     si
        test    bp, bp
        jnz     .cg_o1
        mov     ah, ch
        and     ah, 0x03
        call    cga_expand
        mov     [es:di + 0x2000], bh
        mov     [es:di + 0x2001], bl
        jmp     .cg_next
.cg_o1:
        mov     [es:di + 0x2000], al
.cg_next:
        add     di, 80                  ; next banked line
        dec     dl
        jnz     .cg_pair
        pop     es
        pop     ds
        popa
        ret

;================================================================
; cga_scroll_up: scroll a CGA-compatible graphics screen up by one
; text row (eight scan lines) and clear the exposed row. The two
; odd/even banks are shifted independently by four banked lines.
; DS = 0x0040 (BDA) on entry. Preserves every register.
;================================================================
cga_scroll_up:
        pusha
        push    ds
        push    es
        mov     al, [0x84]              ; rows - 1 text rows survive
        xor     ah, ah
        mov     dx, 320                 ; four banked lines per text row
        mul     dx
        mov     cx, ax                  ; bytes to move within each bank
        mov     ax, 0xB800
        mov     ds, ax
        mov     es, ax
        cld
        ; bank 0 (even scan lines)
        push    cx
        xor     di, di
        mov     si, 320
        rep     movsb
        mov     cx, 320                 ; clear the exposed bottom row
        xor     al, al
        rep     stosb
        pop     cx
        ; bank 1 (odd scan lines) at 0x2000
        mov     di, 0x2000
        mov     si, 0x2000 + 320
        rep     movsb
        mov     cx, 320
        xor     al, al
        rep     stosb
        pop     es
        pop     ds
        popa
        ret

;================================================================
; ati_enhanced: report the enhanced-features gate (ATI reg 0x14 bit
; 7, strapped by configuration switch 8). Returns CF=1 when enhanced
; features are enabled, CF=0 when the card is acting as a plain IBM
; EGA. Preserves every register; only the flags change.
;================================================================
ati_enhanced:
        push    ax
        push    dx
        mov     dx, 0x1CE
        mov     al, 0x14                ; select the gate register
        out     dx, al
        inc     dx                      ; 0x1CF data port
        in      al, dx
        test    al, 0x80                ; bit 7 = enhanced enable
        pop     dx
        pop     ax                      ; pop leaves ZF from the test intact
        jz      .off
        stc
        ret
.off:
        clc
        ret

;================================================================
; set_mode: program the adapter for the mode in AL and update the
; BIOS data area. DS must be CS (the ROM) on entry, restored before
; return. Clobbers the general registers.
;================================================================
set_mode:
        and     al, 0x7F                ; ignore the no-clear flag (bit 7)

        ; When enhanced features are off the card is a plain IBM EGA, so
        ; fold the ATI enhanced mode numbers down to their standard
        ; equivalents before dispatch.
        call    ati_enhanced
        jc      .enh_ok
        cmp     al, 0x27                ; 132x25 mono
        je      .to07
        cmp     al, 0x37                ; 132x44 mono
        je      .to07
        cmp     al, 0x23                ; 132x25 colour
        je      .to03
        cmp     al, 0x33                ; 132x44 colour
        je      .to03
        cmp     al, 0x11                ; 640x480 2-colour
        je      .to10
        cmp     al, 0x12                ; 640x480 16-colour
        je      .to10
        cmp     al, 0x54                ; 800x600 16-colour
        je      .to10
        jmp     .enh_ok
.to03:
        mov     al, 0x03
        jmp     .enh_ok
.to07:
        mov     al, 0x07
        jmp     .enh_ok
.to10:
        mov     al, 0x10
.enh_ok:
        push    ax                      ; keep the mode number

        mov     si, text80_block        ; default: 80x25 colour text
        cmp     al, 0x54
        je      .pick54
        cmp     al, 0x37
        je      .pick37
        cmp     al, 0x33
        je      .pick33
        cmp     al, 0x27
        je      .pick27
        cmp     al, 0x23
        je      .pick23
        cmp     al, 0x12
        je      .pick12
        cmp     al, 0x11
        je      .pick11
        cmp     al, 0x10
        je      .pick10
        cmp     al, 0x0F
        je      .pick0F
        cmp     al, 0x0E
        je      .pick0E
        cmp     al, 0x0D
        je      .pick0D
        cmp     al, 0x07
        je      .pick7
        cmp     al, 0x06
        je      .pick6
        cmp     al, 0x05
        je      .pick5
        cmp     al, 0x04
        je      .pick4
        cmp     al, 0x02
        jb      .pick40                 ; modes 0 and 1: 40 columns
        jmp     .have
.pick40:
        mov     si, text40_block
        jmp     .have
.pick7:
        mov     si, mono7_block
        jmp     .have
.pick6:
        mov     si, mode6_block
        jmp     .have
.pick5:
        mov     si, mode5_block
        jmp     .have
.pick4:
        mov     si, mode4_block
        jmp     .have
.pick0D:
        mov     si, mode0D_block
        jmp     .have
.pick0E:
        mov     si, mode0E_block
        jmp     .have
.pick0F:
        mov     si, mode0F_block
        jmp     .have
.pick10:
        mov     si, mode10_block
        jmp     .have
.pick11:
        mov     si, mode11_block
        jmp     .have
.pick12:
        mov     si, mode12_block
        jmp     .have
.pick54:
        mov     si, mode54_block
        jmp     .have
.pick23:
        mov     si, mode23_block
        jmp     .have
.pick27:
        mov     si, mode27_block
        jmp     .have
.pick33:
        mov     si, mode33_block
        jmp     .have
.pick37:
        mov     si, mode37_block
.have:
        ; --- Miscellaneous Output ---
        mov     al, [si + MB_MISC]
        mov     dx, 0x3C2
        out     dx, al

        ; --- load the font into plane 2 for text modes (skip graphics) ---
        mov     al, [si + MB_GC + 6]    ; GC Miscellaneous
        test    al, 0x01                ; bit 0 set = graphics mode
        jnz     .nofont
        mov     cx, 8                   ; default: 8-line cells, 8x8 font
        mov     bx, font_8x8
        cmp     byte [si + MB_CELL], 14
        jne     .fontsel
        mov     cx, 14                  ; 14-line cells, EGA 8x14 font
        mov     bx, font_8x14
.fontsel:
        push    si
        mov     si, bx                  ; font address for load_font
        call    load_font               ; SI = font, CX = rows
        pop     si
.nofont:

        ; --- Sequencer: async reset, SR1..SR4, end reset ---
        mov     dx, 0x3C4
        xor     al, al
        out     dx, al                  ; index SR0
        inc     dx
        mov     al, 0x01                ; async reset
        out     dx, al
        xor     bx, bx                  ; bx = 0..3 -> SR1..SR4
.seq:
        mov     dx, 0x3C4
        mov     al, bl
        inc     al                      ; SR index 1..4
        out     dx, al
        inc     dx                      ; 3C5 data
        mov     al, [si + MB_SEQ + bx]
        out     dx, al
        inc     bx
        cmp     bx, 4
        jb      .seq
        mov     dx, 0x3C4
        xor     al, al
        out     dx, al                  ; index SR0
        inc     dx
        mov     al, 0x03                ; end reset
        out     dx, al

        ; --- CRTC (regs 0x00..0x18) at the mode's base port ---
        mov     dx, [si + MB_CRTCPORT]
        ; Unlock first: clear the register-0-7 write protect (CRTC 0x11 bit 7) so
        ; the timing registers below can be reprogrammed even if a prior caller
        ; left the protect set. The loop writes the real 0x11 value afterwards.
        mov     al, 0x11
        out     dx, al
        inc     dx
        xor     al, al
        out     dx, al
        dec     dx
        xor     bx, bx
.crtc:
        mov     al, bl
        out     dx, al                  ; index
        inc     dx
        mov     al, [si + MB_CRTC + bx]
        out     dx, al                  ; data
        dec     dx
        inc     bx
        cmp     bx, 0x19
        jb      .crtc

        ; --- Graphics Controller (regs 0x00..0x08) ---
        mov     dx, 0x3CE
        xor     bx, bx
.gc:
        mov     al, bl
        out     dx, al
        inc     dx
        mov     al, [si + MB_GC + bx]
        out     dx, al
        dec     dx
        inc     bx
        cmp     bx, 0x09
        jb      .gc

        ; --- Attribute Controller (regs 0x00..0x14), then enable video ---
        mov     dx, [si + MB_CRTCPORT]
        add     dx, 6                   ; 3DA (colour) / 3BA (mono): reset ff
        in      al, dx
        mov     dx, 0x3C0
        xor     bx, bx
.attr:
        mov     al, bl
        out     dx, al                  ; index (flip-flop low)
        mov     al, [si + MB_ATTR + bx]
        out     dx, al                  ; data (flip-flop high)
        inc     bx
        cmp     bx, 0x15
        jb      .attr
        mov     al, 0x20                ; set bit 5: normal video (palette live)
        out     dx, al

        ; --- gather the BDA fields while DS still addresses the ROM ---
        pop     ax                      ; al = mode number
        mov     ah, [si + MB_CELL]      ; ah = cell height
        mov     cl, [si + MB_COLS]
        mov     ch, [si + MB_ROWS]
        mov     dx, [si + MB_PAGE]
        mov     di, [si + MB_CRTCPORT]

        ; --- write the BIOS data area (segment 0x0040) ---
        push    ds
        push    ax                      ; save mode (al) and cell (ah)
        mov     bx, 0x40
        mov     ds, bx
        pop     ax
        mov     [0x49], al              ; current video mode
        push    ax                      ; keep cell in ah
        mov     al, cl
        xor     ah, ah
        mov     [0x4A], ax              ; columns (word)
        mov     [0x4C], dx              ; page (regen) size
        mov     word [0x4E], 0          ; current page start offset
        mov     byte [0x62], 0          ; active display page
        mov     [0x63], di              ; CRTC I/O base (3D4 / 3B4)
        mov     [0x84], ch              ; text rows - 1
        pop     ax                      ; ah = cell height
        mov     al, ah
        xor     ah, ah
        mov     [0x85], ax              ; character cell height

        ; default cursor shape sized to the cell height
        mov     word [0x60], 0x0607     ; 8-line cell: lines 6-7
        cmp     al, 14
        jb      .cur_small
        mov     word [0x60], 0x0B0C     ; 14-line cell: lines 11-12
.cur_small:

        ; initialise the eight page cursor positions
        xor     ax, ax
        mov     [0x50], ax
        mov     [0x52], ax
        mov     [0x54], ax
        mov     [0x56], ax
        mov     [0x58], ax
        mov     [0x5A], ax
        mov     [0x5C], ax
        mov     [0x5E], ax
        mov     byte [0x8A], 0          ; display combination code (derive later)

        ; point INT 43h at the ROM font matching the cell height, so the
        ; graphics character writer finds glyphs after a bare mode set
        mov     al, [0x85]              ; cell height (still DS = 0x0040)
        push    ds
        xor     bx, bx
        mov     ds, bx                  ; segment 0: the interrupt vectors
        mov     word [0x010C], font_8x8
        cmp     al, 14
        jb      .fontvec
        mov     word [0x010C], font_8x14
.fontvec:
        mov     [0x010E], cs
        pop     ds                      ; restore DS = 0x0040

        pop     ds
        ret

;================================================================
; font_plane_on: route CPU writes to plane 2 (the font plane) with a
; linear A0000 aperture, so a font can be written there. Clobbers
; ax, dx.
;================================================================
font_plane_on:
        ; Sequencer: reset, map mask = plane 2, sequential memory, end reset
        mov     dx, 0x3C4
        xor     al, al
        out     dx, al
        inc     dx
        mov     al, 0x01                ; async reset
        out     dx, al
        dec     dx
        mov     al, 0x02                ; map mask index
        out     dx, al
        inc     dx
        mov     al, 0x04                ; plane 2 only
        out     dx, al
        dec     dx
        mov     al, 0x04                ; memory mode index
        out     dx, al
        inc     dx
        mov     al, 0x06                ; extended + sequential
        out     dx, al
        dec     dx
        xor     al, al
        out     dx, al
        inc     dx
        mov     al, 0x03                ; end reset
        out     dx, al

        ; Graphics Controller: read map 2, write mode 0, A0000 aperture
        mov     dx, 0x3CE
        mov     al, 0x04                ; read map select
        out     dx, al
        inc     dx
        mov     al, 0x02
        out     dx, al
        dec     dx
        mov     al, 0x05                ; mode
        out     dx, al
        inc     dx
        xor     al, al
        out     dx, al
        dec     dx
        mov     al, 0x06                ; misc
        out     dx, al
        inc     dx
        mov     al, 0x04                ; A0000 64K, graphics addressing
        out     dx, al
        ret

;================================================================
; font_plane_off: restore the normal text data path (planes 0/1 via
; odd/even) after a font load. BL = Graphics Controller Miscellaneous
; value for the regen window (0x0E colour B8000, 0x0A mono B0000).
; Clobbers ax, dx.
;================================================================
font_plane_off:
        mov     dx, 0x3C4
        xor     al, al
        out     dx, al
        inc     dx
        mov     al, 0x01                ; async reset
        out     dx, al
        dec     dx
        mov     al, 0x02                ; map mask index
        out     dx, al
        inc     dx
        mov     al, 0x03                ; planes 0 and 1
        out     dx, al
        dec     dx
        mov     al, 0x04                ; memory mode index
        out     dx, al
        inc     dx
        mov     al, 0x03                ; odd/even, not extended
        out     dx, al
        dec     dx
        xor     al, al
        out     dx, al
        inc     dx
        mov     al, 0x03                ; end reset
        out     dx, al

        mov     dx, 0x3CE
        mov     al, 0x04                ; read map select
        out     dx, al
        inc     dx
        xor     al, al                  ; plane 0
        out     dx, al
        dec     dx
        mov     al, 0x05                ; mode
        out     dx, al
        inc     dx
        mov     al, 0x10                ; odd/even addressing (text)
        out     dx, al
        dec     dx
        mov     al, 0x06                ; misc
        out     dx, al
        inc     dx
        mov     al, bl                  ; regen window (B8000 or B0000)
        out     dx, al
        ret

;================================================================
; load_font: copy a font into plane 2, 32 bytes reserved per glyph.
; SI = font address (DS = CS), CX = scan lines per glyph (8 or 14).
; Clobbers ax, bx, cx, dx, si, di, es.
;================================================================
load_font:
        push    cx                      ; keep the per-glyph row count
        call    font_plane_on

        ; copy 256 glyphs of CX scan lines each into A000:code*32
        mov     ax, 0xA000
        mov     es, ax
        xor     di, di
        pop     dx                      ; dx = rows per glyph
        mov     bx, 256                 ; glyph count
.cf:
        mov     cx, dx                  ; rows for this glyph
        rep     movsb                   ; DS:SI -> ES:DI
        add     di, 32                  ; advance to the next 32-byte slot
        sub     di, dx                  ; (minus the rows just written)
        dec     bx
        jnz     .cf
        ret

;================================================================
; font_recompute: after a font changes the cell height, recompute the
; text row count. AL = new points (scan lines per character), DS =
; 0x0040. Reads the true raster height from the CRTC vertical display
; end so repeated calls round-trip, divides by the new cell height, and
; updates the CRTC max-scan-line and the BDA.
;================================================================
font_recompute:
        push    ax
        push    bx
        push    cx
        push    dx
        mov     cl, al                  ; new points
        ; read the vertical display end (raster height - 1)
        mov     dx, [0x63]
        mov     al, 0x12
        out     dx, al
        inc     dx
        in      al, dx
        mov     bl, al                  ; vde low byte
        xor     bh, bh
        mov     dx, [0x63]
        mov     al, 0x07
        out     dx, al
        inc     dx
        in      al, dx                  ; overflow byte
        test    al, 0x02
        jz      .fr_o8
        or      bh, 0x01                ; vde bit 8
.fr_o8:
        test    al, 0x40
        jz      .fr_o9
        or      bh, 0x02                ; vde bit 9
.fr_o9:
        inc     bx                      ; raster = vde + 1
        mov     ax, bx
        xor     dx, dx
        mov     bl, cl
        xor     bh, bh                  ; new points
        div     bx                      ; ax = rows = raster / points
        dec     ax
        mov     [0x84], al              ; rows - 1
        mov     al, cl
        xor     ah, ah
        mov     [0x85], ax              ; cell height
        ; program CRTC max scan line (index 09h) = points - 1
        mov     dx, [0x63]
        mov     al, 0x09
        out     dx, al
        inc     dx
        mov     al, cl
        dec     al
        and     al, 0x1F
        out     dx, al
        pop     dx
        pop     cx
        pop     bx
        pop     ax
        ret

;================================================================
; text-service helpers. These expect DS = 0x0040 (the BDA) and,
; where they touch the regen buffer, ES = the regen segment and
; BP (low byte) = the page number for the offset calculation.
;================================================================

;----------------------------------------------------------------
; coff: byte offset into the regen buffer for a cell. DH=row,
; DL=col, BP(low)=page -> DI = byte offset. Preserves everything
; but DI.
;----------------------------------------------------------------
coff:
        push    ax
        push    bx
        push    cx
        push    dx
        mov     cl, dl                  ; col
        xor     ch, ch
        mov     al, dh                  ; row
        xor     ah, ah
        mov     dl, [0x4A]              ; columns
        xor     dh, dh
        mul     dx                      ; ax = row * cols
        add     ax, cx                  ; + col (char offset in page)
        push    ax
        mov     ax, bp
        and     ax, 0x00FF              ; page
        mov     bx, [0x4C]              ; page size (bytes)
        shr     bx, 1                   ; words
        mul     bx                      ; ax = page * words
        mov     cx, ax                  ; page base (words)
        pop     ax
        add     ax, cx
        shl     ax, 1                   ; byte offset
        mov     di, ax
        pop     dx
        pop     cx
        pop     bx
        pop     ax
        ret

;----------------------------------------------------------------
; set_es_vid: ES = regen segment for the current mode (B000 mono,
; else B800). The mono text modes (7, 27h, 37h) drive the CRTC at
; 3B4h, so the stored CRTC base distinguishes them from any colour
; text mode. DS = 0x0040. Preserves everything else.
;----------------------------------------------------------------
set_es_vid:
        push    ax
        mov     ax, 0xB800
        cmp     word [0x63], 0x3B4
        jne     .sv_c
        mov     ax, 0xB000
.sv_c:
        mov     es, ax
        pop     ax
        ret

;----------------------------------------------------------------
; sync_cursor: program the hardware cursor (CRTC 0E/0F) from the
; active page's stored position. DS = 0x0040.
;----------------------------------------------------------------
sync_cursor:
        push    ax
        push    bx
        push    dx
        push    di
        push    bp
        mov     al, [0x62]
        xor     ah, ah
        mov     bp, ax                  ; page
        mov     bx, ax
        shl     bx, 1
        mov     dx, [bx + 0x50]
        call    coff
        shr     di, 1                   ; char offset
        mov     bx, di
        mov     dx, [0x63]              ; CRTC base
        mov     al, 0x0E
        out     dx, al
        inc     dx
        mov     al, bh
        out     dx, al
        dec     dx
        mov     al, 0x0F
        out     dx, al
        inc     dx
        mov     al, bl
        out     dx, al
        pop     bp
        pop     di
        pop     dx
        pop     bx
        pop     ax
        ret

;----------------------------------------------------------------
; row_copy: copy one windowed row. AL=dst row, AH=src row; CL=left
; col, DL=right col. DS=0x0040, ES=regen, BP=page.
;----------------------------------------------------------------
row_copy:
        push    ax
        push    bx
        push    cx
        push    dx
        push    si
        push    di
        mov     bl, dl                  ; width = right - left + 1
        sub     bl, cl
        inc     bl
        push    ax
        mov     dh, ah                  ; src row
        mov     dl, cl                  ; left col
        call    coff
        mov     si, di                  ; src offset
        pop     ax
        mov     dh, al                  ; dst row
        mov     dl, cl
        call    coff                    ; di = dst offset
        mov     cl, bl                  ; word count
        xor     ch, ch
.rc_copy:
        mov     ax, [es:si]
        mov     [es:di], ax
        add     si, 2
        add     di, 2
        loop    .rc_copy
        pop     di
        pop     si
        pop     dx
        pop     cx
        pop     bx
        pop     ax
        ret

;----------------------------------------------------------------
; row_blank: blank one windowed row with spaces. AL=row; BH=attr;
; CL=left col, DL=right col. DS=0x0040, ES=regen, BP=page.
;----------------------------------------------------------------
row_blank:
        push    ax
        push    bx
        push    cx
        push    dx
        push    di
        mov     bl, dl                  ; width
        sub     bl, cl
        inc     bl
        mov     dh, al                  ; row
        mov     dl, cl                  ; left col
        push    bx
        call    coff
        pop     bx
        mov     al, 0x20                ; space
        mov     ah, bh                  ; attribute
        mov     cl, bl                  ; word count
        xor     ch, ch
.rb_fill:
        mov     [es:di], ax
        add     di, 2
        loop    .rb_fill
        pop     di
        pop     dx
        pop     cx
        pop     bx
        pop     ax
        ret

;----------------------------------------------------------------
; scroll_up_n: scroll a window up. AL=lines (0 = blank all), BH=attr,
; CH=top, CL=left, DH=bottom, DL=right. DS=0x0040, ES=regen, BP=page.
;----------------------------------------------------------------
scroll_up_n:
        push    ax
        push    si
        mov     bl, al                  ; line count
        mov     al, dh                  ; height = bottom - top + 1
        sub     al, ch
        inc     al
        test    bl, bl
        jz      .su_clr
        cmp     bl, al
        jae     .su_clr
        xor     ax, ax
        mov     al, ch
        mov     si, ax                  ; dst row = top
.su_mv:
        mov     ax, si
        mov     ah, al
        add     ah, bl                  ; src = dst + count
        cmp     ah, dh
        ja      .su_blank
        call    row_copy
        inc     si
        jmp     .su_mv
.su_blank:
        mov     ax, si
        cmp     al, dh
        ja      .su_done
        call    row_blank
        inc     si
        jmp     .su_blank
.su_clr:
        xor     ax, ax
        mov     al, ch
        mov     si, ax
.su_cl:
        mov     ax, si
        cmp     al, dh
        ja      .su_done
        call    row_blank
        inc     si
        jmp     .su_cl
.su_done:
        pop     si
        pop     ax
        ret

;----------------------------------------------------------------
; scroll_down_n: scroll a window down. Same register interface as
; scroll_up_n.
;----------------------------------------------------------------
scroll_down_n:
        push    ax
        push    si
        mov     bl, al
        mov     al, dh
        sub     al, ch
        inc     al
        test    bl, bl
        jz      .sd_clr
        cmp     bl, al
        jae     .sd_clr
        xor     ax, ax
        mov     al, dh
        mov     si, ax                  ; dst row = bottom
.sd_mv:
        mov     ax, si                  ; dst
        mov     ah, ch
        add     ah, bl                  ; top + count
        cmp     al, ah
        jb      .sd_blank               ; dst < top + count -> done moving
        mov     ah, al
        sub     ah, bl                  ; src = dst - count
        call    row_copy
        dec     si
        jmp     .sd_mv
.sd_blank:
        mov     ax, si
        cmp     al, ch
        jb      .sd_done
        call    row_blank
        dec     si
        jmp     .sd_blank
.sd_clr:
        xor     ax, ax
        mov     al, ch
        mov     si, ax
.sd_cl:
        mov     ax, si
        cmp     al, dh
        ja      .sd_done
        call    row_blank
        inc     si
        jmp     .sd_cl
.sd_done:
        pop     si
        pop     ax
        ret

;----------------------------------------------------------------
; scroll_one_up: scroll the active page's full screen up one line,
; blanking the new bottom line with attribute 0x07. DS=0x0040,
; ES=regen. Preserves DX (the caller's cursor position).
;----------------------------------------------------------------
scroll_one_up:
        push    ax
        push    bx
        push    cx
        push    dx
        push    bp
        mov     al, [0x62]
        xor     ah, ah
        mov     bp, ax                  ; active page
        mov     al, 1                   ; one line
        mov     bh, 0x07                ; blank attribute
        mov     ch, 0                   ; top row
        mov     cl, 0                   ; left col
        mov     dh, [0x84]              ; bottom = rows - 1
        mov     dl, [0x4A]
        dec     dl                      ; right = cols - 1
        call    scroll_up_n
        pop     bp
        pop     dx
        pop     cx
        pop     bx
        pop     ax
        ret

;----------------------------------------------------------------
; mode block layout (byte offsets into a block)
;----------------------------------------------------------------
MB_COLS         equ 0
MB_ROWS         equ 1
MB_CELL         equ 2
MB_PAGE         equ 3       ; word
MB_CRTCPORT     equ 5       ; word (0x3D4 or 0x3B4)
MB_MISC         equ 7
MB_SEQ          equ 8       ; SR1..SR4 (4 bytes)
MB_CRTC         equ 12      ; 0x00..0x18 (25 bytes)
MB_GC           equ 37      ; 0x00..0x08 (9 bytes)
MB_ATTR         equ 46      ; 0x00..0x14 (21 bytes)

; colour-text palette (AC 0x00..0x0F) and text mode-control tail
%define TEXT_PAL 0x00,0x01,0x02,0x03,0x04,0x05,0x14,0x07,\
                 0x38,0x39,0x3A,0x3B,0x3C,0x3D,0x3E,0x3F
%define TEXT_TAIL 0x0C,0x00,0x0F,0x08,0x00    ; mode, overscan, enable, pan, csel

; 16-colour graphics palette (AC 0x00..0x0F): faithful EGA default
%define GFX16_PAL 0x00,0x01,0x02,0x03,0x04,0x05,0x14,0x07,\
                  0x38,0x39,0x3A,0x3B,0x3C,0x3D,0x3E,0x3F
; graphics mode-control tail: mode(graphics), overscan, enable, pan, csel
%define GFX_TAIL 0x01,0x00,0x0F,0x00,0x00

;----------------------------------------------------------------
; mode 2/3: 80x25 colour text, 640x350 enhanced, 8x14 cell
;----------------------------------------------------------------
text80_block:
        db      80, 24, 14
        dw      0x1000
        dw      0x3D4
        db      0xA3                    ; MB_MISC
        db      0x01, 0x03, 0x00, 0x03  ; MB_SEQ
        db      0x5B,0x4F,0x53,0x37,0x51,0x5B,0x6C,0x1F
        db      0x00,0x0D,0x0B,0x0C,0x00,0x00,0x00,0x00
        db      0x5E,0x2B,0x5D,0x28,0x00,0x5E,0x8B,0xA3,0xFF
        db      0x00,0x00,0x00,0x00,0x00,0x10,0x0E,0x00,0xFF
        db      TEXT_PAL, TEXT_TAIL

;----------------------------------------------------------------
; mode 0/1: 40x25 colour text, 320x350 enhanced, 8x14 cell
;----------------------------------------------------------------
text40_block:
        db      40, 24, 14
        dw      0x0800
        dw      0x3D4
        db      0xA3
        db      0x01, 0x03, 0x00, 0x03
        db      0x5B,0x27,0x53,0x37,0x51,0x5B,0x6C,0x1F
        db      0x00,0x0D,0x0B,0x0C,0x00,0x00,0x00,0x00
        db      0x5E,0x2B,0x5D,0x14,0x00,0x5E,0x8B,0xA3,0xFF
        db      0x00,0x00,0x00,0x00,0x00,0x10,0x0E,0x00,0xFF
        db      TEXT_PAL, TEXT_TAIL

;----------------------------------------------------------------
; mode 7: 80x25 monochrome text, 720x350 (rendered 640x350), 8x14
; cell, mono CRTC at 3B4, B0000 aperture
;----------------------------------------------------------------
mono7_block:
        db      80, 24, 14
        dw      0x1000
        dw      0x3B4
        db      0xA2                    ; Misc: bit 0 = 0 -> mono CRTC at 3B4
        db      0x01, 0x03, 0x00, 0x03
        db      0x5B,0x4F,0x53,0x37,0x51,0x5B,0x6C,0x1F
        db      0x00,0x0D,0x0B,0x0C,0x00,0x00,0x00,0x00
        db      0x5E,0x2B,0x5D,0x28,0x00,0x5E,0x8B,0xA3,0xFF
        db      0x00,0x00,0x00,0x00,0x00,0x10,0x0A,0x00,0xFF
        ; monochrome palette: index 0 black, every other index white
        db      0x00,0x3F,0x3F,0x3F,0x3F,0x3F,0x3F,0x3F
        db      0x3F,0x3F,0x3F,0x3F,0x3F,0x3F,0x3F,0x3F
        db      0x0C,0x00,0x0F,0x00,0x00

;----------------------------------------------------------------
; mode 4: 320x200 four-colour CGA-compatible graphics (palette 1:
; cyan/magenta/white). The Graphics Controller chains odd/even and runs
; the shift register in CGA-interleave mode (GC Mode bit 5).
;----------------------------------------------------------------
mode4_block:
        db      40, 24, 8
        dw      0x4000
        dw      0x3D4
        db      0xA3
        db      0x09, 0x03, 0x00, 0x02  ; SEQ: map planes 0/1, odd/even memory
        db      0x38,0x27,0x2D,0x0A,0x6F,0x06,0xC7,0x00
        db      0x00,0x01,0x00,0x00,0x00,0x00,0x00,0x00
        db      0x9C,0x02,0xC7,0x14,0x00,0x96,0xB9,0xA2,0xFF
        db      0x00,0x00,0x00,0x00,0x00,0x30,0x0F,0x0F,0xFF
        ; palette: 0 black, then cyan / magenta / white
        db      0x00,0x03,0x05,0x07,0x04,0x05,0x14,0x07
        db      0x38,0x39,0x3A,0x3B,0x3C,0x3D,0x3E,0x3F
        db      0x01,0x00,0x0F,0x00,0x00

;----------------------------------------------------------------
; mode 5: 320x200 four-colour CGA-compatible graphics, the "BW"
; palette (cyan/red/white).
;----------------------------------------------------------------
mode5_block:
        db      40, 24, 8
        dw      0x4000
        dw      0x3D4
        db      0xA3
        db      0x09, 0x03, 0x00, 0x02
        db      0x38,0x27,0x2D,0x0A,0x6F,0x06,0xC7,0x00
        db      0x00,0x01,0x00,0x00,0x00,0x00,0x00,0x00
        db      0x9C,0x02,0xC7,0x14,0x00,0x96,0xB9,0xA2,0xFF
        db      0x00,0x00,0x00,0x00,0x00,0x30,0x0F,0x0F,0xFF
        db      0x00,0x03,0x04,0x07,0x04,0x05,0x14,0x07
        db      0x38,0x39,0x3A,0x3B,0x3C,0x3D,0x3E,0x3F
        db      0x01,0x00,0x0F,0x00,0x00

;----------------------------------------------------------------
; mode 6: 640x200 two-colour CGA-compatible graphics. One bit per
; pixel (shift register not interleaved), odd/even frame buffer.
;----------------------------------------------------------------
mode6_block:
        db      80, 24, 8
        dw      0x4000
        dw      0x3D4
        db      0xA3
        db      0x01, 0x03, 0x00, 0x02
        db      0x70,0x4F,0x59,0x0A,0x5F,0x06,0xC7,0x00
        db      0x00,0x01,0x00,0x00,0x00,0x00,0x00,0x00
        db      0x9C,0x02,0xC7,0x28,0x00,0x96,0xB9,0xC2,0xFF
        db      0x00,0x00,0x00,0x00,0x00,0x10,0x0F,0x0F,0xFF
        ; palette: 0 black, 1 white; the rest unused
        db      0x00,0x3F,0x00,0x00,0x00,0x00,0x00,0x00
        db      0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00
        db      0x01,0x00,0x0F,0x00,0x00

;----------------------------------------------------------------
; mode 0Dh: 320x200 16-colour planar graphics. Four bit planes, all
; writable; the Graphics Controller runs in native planar mode.
;----------------------------------------------------------------
mode0D_block:
        db      40, 24, 8
        dw      0x2000
        dw      0x3D4
        db      0xA3
        db      0x01, 0x0F, 0x00, 0x06  ; MB_SEQ: all planes, planar memory
        db      0x38,0x27,0x2D,0x0A,0x6F,0x06,0xC7,0x00
        db      0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00
        db      0x9C,0x02,0xC7,0x14,0x00,0x96,0xB9,0xE3,0xFF
        db      0x00,0x00,0x00,0x00,0x00,0x00,0x05,0x0F,0xFF
        db      GFX16_PAL
        db      GFX_TAIL

;----------------------------------------------------------------
; mode 0Eh: 640x200 16-colour planar graphics.
;----------------------------------------------------------------
mode0E_block:
        db      80, 24, 8
        dw      0x4000
        dw      0x3D4
        db      0xA3
        db      0x01, 0x0F, 0x00, 0x06
        db      0x70,0x4F,0x59,0x0A,0x5F,0x06,0xC7,0x00
        db      0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00
        db      0x9C,0x02,0xC7,0x28,0x00,0x96,0xB9,0xE3,0xFF
        db      0x00,0x00,0x00,0x00,0x00,0x00,0x05,0x0F,0xFF
        db      GFX16_PAL
        db      GFX_TAIL

;----------------------------------------------------------------
; mode 0Fh: 640x350 two-colour planar graphics (monochrome on the
; enhanced display). Any set pixel reads white; index 0 is black.
;----------------------------------------------------------------
mode0F_block:
        db      80, 24, 14
        dw      0x8000
        dw      0x3D4
        db      0xA3
        db      0x01, 0x0F, 0x00, 0x06
        db      0x5B,0x4F,0x53,0x37,0x51,0x5B,0x6C,0x1F
        db      0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00
        db      0x5E,0x2B,0x5D,0x28,0x0F,0x5E,0x8B,0xE3,0xFF
        db      0x00,0x00,0x00,0x00,0x00,0x00,0x05,0x0F,0xFF
        db      0x00,0x3F,0x3F,0x3F,0x3F,0x3F,0x3F,0x3F
        db      0x3F,0x3F,0x3F,0x3F,0x3F,0x3F,0x3F,0x3F
        db      GFX_TAIL

;----------------------------------------------------------------
; mode 10h: 640x350 16-colour planar graphics
;----------------------------------------------------------------
mode10_block:
        db      80, 24, 14
        dw      0x8000
        dw      0x3D4
        db      0xA3
        db      0x01, 0x0F, 0x00, 0x06  ; MB_SEQ
        db      0x5B,0x4F,0x53,0x37,0x51,0x5B,0x6C,0x1F
        db      0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00
        db      0x5E,0x2B,0x5D,0x28,0x0F,0x5E,0x8B,0xE3,0xFF
        db      0x00,0x00,0x00,0x00,0x00,0x00,0x05,0x0F,0xFF
        db      GFX16_PAL
        db      GFX_TAIL

;----------------------------------------------------------------
; mode 11h: 640x480 two-colour planar graphics (ATI enhanced, needs a
; multisync display). Any set pixel reads white; index 0 is black.
;----------------------------------------------------------------
mode11_block:
        db      80, 33, 14
        dw      0x9600
        dw      0x3D4
        db      0xA3
        db      0x01, 0x0F, 0x00, 0x06
        db      0x5B,0x4F,0x53,0x37,0x51,0x5B,0x6C,0x12
        db      0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00
        db      0x5E,0x2B,0xDF,0x28,0x0F,0x5E,0x8B,0xE3,0xFF
        db      0x00,0x00,0x00,0x00,0x00,0x00,0x05,0x0F,0xFF
        db      0x00,0x3F,0x3F,0x3F,0x3F,0x3F,0x3F,0x3F
        db      0x3F,0x3F,0x3F,0x3F,0x3F,0x3F,0x3F,0x3F
        db      GFX_TAIL

;----------------------------------------------------------------
; mode 12h: 640x480 16-colour planar graphics (ATI enhanced).
;----------------------------------------------------------------
mode12_block:
        db      80, 33, 14
        dw      0x9600
        dw      0x3D4
        db      0xA3
        db      0x01, 0x0F, 0x00, 0x06
        db      0x5B,0x4F,0x53,0x37,0x51,0x5B,0x6C,0x12
        db      0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00
        db      0x5E,0x2B,0xDF,0x28,0x0F,0x5E,0x8B,0xE3,0xFF
        db      0x00,0x00,0x00,0x00,0x00,0x00,0x05,0x0F,0xFF
        db      GFX16_PAL
        db      GFX_TAIL

;----------------------------------------------------------------
; mode 54h: 800x600 16-colour planar graphics (ATI enhanced, the
; Wonder 800's headline mode). 100 character clocks wide, 600 scan
; lines (vertical overflow bit 9 via reg 07h bit 6).
;----------------------------------------------------------------
mode54_block:
        db      100, 41, 14
        dw      0xEA60
        dw      0x3D4
        db      0xA3
        db      0x01, 0x0F, 0x00, 0x06
        db      0x5B,0x63,0x53,0x37,0x51,0x5B,0x6C,0x50
        db      0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00
        db      0x5E,0x2B,0x57,0x32,0x0F,0x5E,0x8B,0xE3,0xFF
        db      0x00,0x00,0x00,0x00,0x00,0x00,0x05,0x0F,0xFF
        db      GFX16_PAL
        db      GFX_TAIL

;----------------------------------------------------------------
; mode 23h: 132x25 colour text (1056x350, 8x14 cell). ATI enhanced
; wide text; 131 character clocks across, the 350-line raster.
;----------------------------------------------------------------
mode23_block:
        db      132, 24, 14
        dw      0x2000
        dw      0x3D4
        db      0xA3
        db      0x01, 0x03, 0x00, 0x03
        db      0x5B,0x83,0x53,0x37,0x51,0x5B,0x6C,0x1F
        db      0x00,0x0D,0x0B,0x0C,0x00,0x00,0x00,0x00
        db      0x5E,0x2B,0x5D,0x42,0x00,0x5E,0x8B,0xA3,0xFF
        db      0x00,0x00,0x00,0x00,0x00,0x10,0x0E,0x00,0xFF
        db      TEXT_PAL, TEXT_TAIL

;----------------------------------------------------------------
; mode 27h: 132x25 monochrome text, mono CRTC at 3B4h, B0000 window.
;----------------------------------------------------------------
mode27_block:
        db      132, 24, 14
        dw      0x2000
        dw      0x3B4
        db      0xA2
        db      0x01, 0x03, 0x00, 0x03
        db      0x5B,0x83,0x53,0x37,0x51,0x5B,0x6C,0x1F
        db      0x00,0x0D,0x0B,0x0C,0x00,0x00,0x00,0x00
        db      0x5E,0x2B,0x5D,0x42,0x00,0x5E,0x8B,0xA3,0xFF
        db      0x00,0x00,0x00,0x00,0x00,0x10,0x0A,0x00,0xFF
        db      0x00,0x3F,0x3F,0x3F,0x3F,0x3F,0x3F,0x3F
        db      0x3F,0x3F,0x3F,0x3F,0x3F,0x3F,0x3F,0x3F
        db      0x0C,0x00,0x0F,0x00,0x00

;----------------------------------------------------------------
; mode 33h: 132x44 colour text (1056x352, 8x8 cell). The tall wide
; text mode; 352 scan lines, cell height 8 gives 44 rows.
;----------------------------------------------------------------
mode33_block:
        db      132, 43, 8
        dw      0x3000
        dw      0x3D4
        db      0xA3
        db      0x01, 0x03, 0x00, 0x03
        db      0x5B,0x83,0x53,0x37,0x51,0x5B,0x6C,0x1F
        db      0x00,0x07,0x05,0x06,0x00,0x00,0x00,0x00
        db      0x5E,0x2B,0x5F,0x42,0x00,0x5E,0x8B,0xA3,0xFF
        db      0x00,0x00,0x00,0x00,0x00,0x10,0x0E,0x00,0xFF
        db      TEXT_PAL, TEXT_TAIL

;----------------------------------------------------------------
; mode 37h: 132x44 monochrome text, mono CRTC at 3B4h.
;----------------------------------------------------------------
mode37_block:
        db      132, 43, 8
        dw      0x3000
        dw      0x3B4
        db      0xA2
        db      0x01, 0x03, 0x00, 0x03
        db      0x5B,0x83,0x53,0x37,0x51,0x5B,0x6C,0x1F
        db      0x00,0x07,0x05,0x06,0x00,0x00,0x00,0x00
        db      0x5E,0x2B,0x5F,0x42,0x00,0x5E,0x8B,0xA3,0xFF
        db      0x00,0x00,0x00,0x00,0x00,0x10,0x0A,0x00,0xFF
        db      0x00,0x3F,0x3F,0x3F,0x3F,0x3F,0x3F,0x3F
        db      0x3F,0x3F,0x3F,0x3F,0x3F,0x3F,0x3F,0x3F
        db      0x0C,0x00,0x0F,0x00,0x00

;----------------------------------------------------------------
; static functionality table returned by INT 10h AH=1Bh. Advertises
; the standard IBM EGA capabilities (modes 0-7, 0Dh-10h; 200 and 350
; scan lines; two character blocks).
;----------------------------------------------------------------
func_table:
        db      0xFF, 0xE0, 0x01        ; modes 0-7, 0Dh, 0Eh, 0Fh, 10h
        db      0x00, 0x00, 0x00, 0x00  ; reserved
        db      0x03                    ; scan lines available: 200 + 350
        db      0x02                    ; total character blocks
        db      0x02                    ; maximum active character blocks
        db      0x00, 0x00              ; miscellaneous function flags
        db      0x00, 0x00              ; reserved
        db      0x00                    ; save-pointer function flags
        db      0x00                    ; reserved

;----------------------------------------------------------------
; the shared 8x8 CP437 font (256 glyphs * 8 scan lines)
;----------------------------------------------------------------
font_8x8:
        incbin  "font8x8.bin"

font_8x14:
        incbin  "font8x14.bin"

;================================================================
; pad to 32 KB; the last byte is the checksum slot (romsum sets it)
;================================================================
        times   0x7FFF-($-rom_start) db 0
        db      0x00                    ; 0x7FFF: checksum (filled by romsum)
