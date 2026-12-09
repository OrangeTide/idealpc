; sbtest.asm - DOS Sound Blaster probe (real-mode .COM)
;
; A companion to the host-side unit checks in sbtest.c. Where sbtest.c drives
; the DSP core directly, this runs inside the guest and exercises the whole
; card over real port I/O: the reset handshake, the version query, an 8237 DMA
; block, and a real IRQ7 delivered to a hooked handler. It is the end-to-end
; path a game's SB driver takes.
;
; Results go to the Bochs 0xE9 debug port, which idealpc writes straight to the
; host stderr, so no video, keyboard, or screenshot is needed. A full pass
; prints:
;
;     SDV02.01PASSH
;
; where S = started, D = DSP detected (reset returned 0xAA), V02.01 = DSP
; version reported by command 0xE1, PASS = a normal single-cycle DMA block
; (command 0x14) played and its IRQ7 fired and was acknowledged, and the
; trailing H = a high-speed single-cycle block (0x48 block size then 0x91)
; did the same. PASS prints only when both blocks interrupt, so the leading
; SDV02.01PASS marker covers the whole probe. A normal block that never
; interrupts prints N!, a high-speed block H!, and a failed reset prints F?.
;
; Build and run (needs nasm, mtools, and a DOS boot floppy):
;     nasm -f bin -o SBTEST.COM tests/sbtest.asm
;     cp disks/demodisk.img /tmp/sbtest.img
;     mcopy -i /tmp/sbtest.img SBTEST.COM ::SBTEST.COM
;     # add a line "SBTEST" to the image's AUTOEXEC.BAT to auto-run it
; then boot the image headless with an AMI or Quadtel BIOS (the Award BIOS
; does not reach INT 19h headless) and read the 0xE9 output on stderr:
;     ./idealpc --sb --fda /tmp/sbtest.img ... 2>&1

BITS 16
org 0x100

SB_BASE equ 0x220
RESETP  equ SB_BASE + 0x06      ; 226h  DSP reset (write)
READP   equ SB_BASE + 0x0A      ; 22Ah  DSP read data
WRITEP  equ SB_BASE + 0x0C      ; 22Ch  DSP write cmd/data; read write-status
RSTATP  equ SB_BASE + 0x0E      ; 22Eh  read-buffer status; 8-bit IRQ ack
E9      equ 0xE9

start:
        mov     ax, cs
        mov     ds, ax
        mov     es, ax

        mov     al, 'S'
        call    putc

        call    sb_reset
        jc      .nofind
        mov     al, 'D'                 ; detected
        call    putc

        mov     al, 0xE1                ; DSP version
        call    dsp_write
        call    dsp_read
        mov     bl, al                  ; major
        call    dsp_read
        mov     bh, al                  ; minor
        mov     al, 'V'
        call    putc
        mov     al, bl
        call    puthex
        mov     al, '.'
        call    putc
        mov     al, bh
        call    puthex

        call    play_test
        jmp     .done

.nofind:
        mov     al, 'F'
        call    putc
        mov     al, '?'
        call    putc

.done:
        mov     al, 13
        call    putc
        mov     al, 10
        call    putc

        mov     ax, 0x4C00
        int     0x21

; ---- DSP reset handshake. CF set on failure, clear on 0xAA ----
sb_reset:
        mov     dx, RESETP
        mov     al, 1
        out     dx, al
        call    iodelay
        xor     al, al
        out     dx, al
        mov     cx, 0x2000
.wait:
        mov     dx, RSTATP
        in      al, dx
        test    al, 0x80
        jnz     .got
        loop    .wait
        stc
        ret
.got:
        mov     dx, READP
        in      al, dx
        cmp     al, 0xAA
        jne     .bad
        clc
        ret
.bad:
        stc
        ret

; ---- write AL to the DSP command port, respecting write-buffer status ----
dsp_write:
        push    ax
.poll:
        mov     dx, WRITEP
        in      al, dx
        test    al, 0x80
        jnz     .poll
        pop     ax
        mov     dx, WRITEP
        out     dx, al
        ret

; ---- read one DSP reply byte into AL ----
dsp_read:
        mov     dx, RSTATP
        in      al, dx
        test    al, 0x80
        jz      dsp_read
        mov     dx, READP
        in      al, dx
        ret

; ---- run a normal and a high-speed single-cycle block, each with a real IRQ.
; Prints PASSH only if both blocks complete with a hardware interrupt; a normal
; block that never interrupts prints N!, a high-speed block H!. ----
play_test:
        ; physical address of buf: phys = (cs<<4)+buf
        mov     ax, cs
        mov     dx, ax
        shr     dx, 12                  ; dx = top 4 bits -> page bits
        shl     ax, 4                   ; ax = (seg<<4) & 0xFFFF
        add     ax, buf
        adc     dx, 0                   ; carry into page
        mov     [phys_lo], ax
        mov     [phys_pg], dl

        cli
        ; hook IRQ7 -> INT 0Fh
        mov     ax, 0x350F
        int     0x21                    ; ES:BX = old handler
        mov     [old_off], bx
        mov     [old_seg], es
        push    ds
        mov     ax, cs
        mov     ds, ax
        mov     dx, isr
        mov     ax, 0x250F
        int     0x21                    ; set INT 0Fh = isr
        pop     ds

        ; unmask IRQ7 at the master PIC
        in      al, 0x21
        and     al, 0x7F
        out     0x21, al
        sti

        mov     al, 0xD1                ; speaker on
        call    dsp_write

        ; --- normal single-cycle block (command 0x14, length in the command) ---
        call    prog_dma
        mov     al, 0x40                ; set time constant
        call    dsp_write
        mov     al, 0xA6                ; ~11 kHz
        call    dsp_write
        mov     byte [irqflag], 0
        mov     al, 0x14                ; single-cycle 8-bit DMA
        call    dsp_write
        mov     al, 0xFF                ; length-1 low (256-byte block)
        call    dsp_write
        xor     al, al                  ; length-1 high
        call    dsp_write
        call    wait_irq
        jc      .fail_n

        ; --- high-speed single-cycle block (0x48 block size, then 0x91) ---
        call    prog_dma
        mov     al, 0x40                ; set a high time constant
        call    dsp_write
        mov     al, 0xE9                ; tc 233 -> ~43 kHz, above normal mode
        call    dsp_write
        mov     al, 0x48                ; set DMA block size
        call    dsp_write
        mov     al, 0xFF                ; block size-1 low (256-byte block)
        call    dsp_write
        xor     al, al                  ; block size-1 high
        call    dsp_write
        mov     byte [irqflag], 0
        mov     al, 0x91                ; high-speed single-cycle 8-bit DMA
        call    dsp_write
        call    wait_irq
        ; high-speed mode locks the command port, so leave it with a DSP reset
        ; before judging the result (and regardless of pass or fail).
        jc      .hs_timeout
        call    dsp_exit_hs
        jmp     .ok
.hs_timeout:
        call    dsp_exit_hs
        jmp     .fail_h

.ok:
        mov     al, 'P'
        call    putc
        mov     al, 'A'
        call    putc
        mov     al, 'S'
        call    putc
        mov     al, 'S'
        call    putc
        mov     al, 'H'                 ; high-speed block also passed
        call    putc
        jmp     .restore

.fail_n:
        mov     al, 'N'
        call    putc
        mov     al, '!'
        call    putc
        jmp     .restore

.fail_h:
        mov     al, 'H'
        call    putc
        mov     al, '!'
        call    putc

.restore:
        cli
        ; mask IRQ7 again
        in      al, 0x21
        or      al, 0x80
        out     0x21, al
        ; restore INT 0Fh
        push    ds
        mov     dx, [old_off]
        mov     ax, [old_seg]
        mov     ds, ax
        mov     ax, 0x250F
        int     0x21
        pop     ds
        sti
        ret

; ---- program DMA channel 1 for a single-cycle 256-byte read of buf ----
prog_dma:
        mov     al, 0x05
        out     0x0A, al                ; mask channel 1
        xor     al, al
        out     0x0C, al                ; clear byte-pointer flip-flop
        mov     al, 0x49
        out     0x0B, al                ; mode: single, read (mem->dev), ch1
        mov     ax, [phys_lo]
        out     0x02, al                ; address low
        mov     al, ah
        out     0x02, al                ; address high
        mov     al, [phys_pg]
        out     0x83, al                ; page
        mov     al, 0xFF
        out     0x03, al                ; count low  (len-1 = 255)
        xor     al, al
        out     0x03, al                ; count high
        mov     al, 0x01
        out     0x0A, al                ; unmask channel 1
        ret

; ---- bounded busy-wait for the ISR flag. CF set on timeout, clear on IRQ ----
; Interrupts stay enabled; the bound is a few emulated seconds so a missing IRQ
; reports instead of hanging the machine.
wait_irq:
        mov     bp, 0x120               ; outer iterations
.wouter:
        xor     cx, cx                  ; inner = 65536
.winner:
        cmp     byte [irqflag], 1
        je      .ok
        loop    .winner
        dec     bp
        jnz     .wouter
        stc
        ret
.ok:
        clc
        ret

; ---- pulse the reset port to leave high-speed mode (no 0xAA wait needed) ----
dsp_exit_hs:
        mov     dx, RESETP
        mov     al, 1
        out     dx, al
        call    iodelay
        xor     al, al
        out     dx, al
        call    iodelay
        ret

; ---- IRQ7 handler ----
isr:
        push    ax
        push    dx
        mov     byte [cs:irqflag], 1
        mov     dx, RSTATP
        in      al, dx                  ; acknowledge the SB 8-bit interrupt
        mov     al, 0x20
        out     0x20, al                ; EOI to the master PIC
        pop     dx
        pop     ax
        iret

; ---- helpers ----
; emit AL to the 0xE9 debug port (idealpc forwards it to host stderr)
putc:
        push    dx
        mov     dx, E9
        out     dx, al
        pop     dx
        ret

puthex:
        push    ax
        mov     ah, al
        shr     al, 4
        call    .nib
        mov     al, ah
        call    .nib
        pop     ax
        ret
.nib:
        and     al, 0x0F
        add     al, '0'
        cmp     al, '9'
        jbe     .emit
        add     al, 7
.emit:
        call    putc
        ret

iodelay:
        push    cx
        mov     cx, 0x40
.l:     loop    .l
        pop     cx
        ret

; ---- data ----
irqflag: db 0
phys_lo: dw 0
phys_pg: db 0
old_off: dw 0
old_seg: dw 0

align 4
buf:    times 128 db 0xC0
        times 128 db 0x40
