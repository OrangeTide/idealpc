; optromtest.asm - check idealpc's own BIOS runs adapter option ROMs at POST
;
; Booted by the ideal BIOS with an EGA adapter and its option ROM mapped at
; C0000h, this probe confirms the BIOS's POST scan found the ROM and called its
; init entry. The EGA ROM's init hooks INT 10h, so the INT 10h vector segment at
; 0000:0042 becomes C000h (the ROM) instead of F000h (the system BIOS). The
; probe reads that vector and reports OPTROM-OK, or OPTROM-FAIL if INT 10h still
; points into the system BIOS.

CPU 286
BITS 16
org 0x7C00
E9 equ 0xE9

start:
        xor     ax, ax
        mov     ds, ax
        mov     ss, ax
        mov     sp, 0x7C00

        ; INT 10h vector segment lives at 0000:0042
        mov     ax, [0x0042]
        cmp     ax, 0xC000              ; hooked by the option ROM?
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

msg_ok:   db 'OPTROM-OK', 0x0A, 0
msg_fail: db 'OPTROM-FAIL', 0x0A, 0

        times 510-($-$$) db 0
        dw 0xAA55
