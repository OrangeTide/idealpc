; pmswtest.asm - exercise idealpc's own BIOS INT 15h AH=89h mode switch
;
; Booted by the ideal BIOS, this probe builds the 8-descriptor GDT that INT 15h
; AH=89h expects (all code/data/stack selectors based at 0, so protected-mode
; offsets match the real-mode addresses), then calls the service. If the switch
; works the probe resumes in protected mode at the instruction after the INT,
; confirms the PE bit is set, and prints PMODE-OK on the 0xE9 debug channel.
; Failing to switch leaves PE clear and prints nothing, so the runner's
; "marker present" check fails.

CPU 286
BITS 16
org 0x7C00
E9 equ 0xE9
GDT equ 0x0500          ; 8 descriptors = 64 bytes

start:
        cli
        xor     ax, ax
        mov     ds, ax
        mov     es, ax
        mov     ss, ax
        mov     sp, 0x7C00

        ; zero the GDT
        mov     di, GDT
        mov     cx, 32
        xor     ax, ax
        rep     stosw

        ; +08 GDT descriptor: base = GDT linear, limit = 63, data/rw
        mov     word [GDT+0x08], 0x003F
        mov     word [GDT+0x0A], GDT
        mov     byte [GDT+0x0C], 0x00
        mov     byte [GDT+0x0D], 0x93
        ; +10 IDT descriptor left zero (limit 0): no interrupts are taken
        ; +18 DS, +20 ES, +28 SS: base 0, limit FFFFh, data/rw
        mov     word [GDT+0x18], 0xFFFF
        mov     byte [GDT+0x1D], 0x93
        mov     word [GDT+0x20], 0xFFFF
        mov     byte [GDT+0x25], 0x93
        mov     word [GDT+0x28], 0xFFFF
        mov     byte [GDT+0x2D], 0x93
        ; +30 CS: base 0, limit FFFFh, code/read
        mov     word [GDT+0x30], 0xFFFF
        mov     byte [GDT+0x35], 0x9B

        xor     ax, ax
        mov     es, ax                  ; ES:SI -> GDT
        mov     si, GDT
        mov     bh, 0x08                ; master PIC base (IRQ0 -> 08h)
        mov     bl, 0x70                ; slave PIC base (IRQ8 -> 70h)
        mov     ah, 0x89
        int     0x15
        ; execution resumes here in protected mode, CS = selector 30h

        smsw    ax
        test    al, 1                   ; PE set?
        jz      stop                    ; not protected: print nothing
        mov     si, msg_ok
pm_puts:
        lodsb
        test    al, al
        jz      stop
        mov     dx, E9
        out     dx, al
        jmp     pm_puts
stop:
        cli
        hlt
        jmp     stop

msg_ok: db 'PMODE-OK', 0x0A, 0

        times 510-($-$$) db 0
        dw 0xAA55
