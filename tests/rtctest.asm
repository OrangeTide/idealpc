; rtctest.asm - DOS INT 15h AH=86h probe (real-mode .COM)
;
; Proves the RTC IRQ8 path end to end. A stock AT BIOS services INT 15h AH=86h
; (wait) by enabling the MC146818 periodic interrupt and halting until its
; INT 70h handler, driven by IRQ8, counts the interval down. With no IRQ8 the
; call never returns and this probe hangs, so the runner times out and fails.
; When IRQ8 works the call returns and the probe reports a pass.
;
; Results go to the Bochs 0xE9 debug port, which idealpc writes straight to the
; host stderr, so no video or keyboard is needed. A full pass prints:
;
;     SRTC86PASS NNNN Cx
;
; where S = started, RTC86PASS = INT 15h AH=86h returned after real emulated
; time elapsed (the wait blocked rather than returning at once), NNNN = the hex
; BIOS-tick delta across the wait (0040:006C, the 18.2 Hz timer, which is driven
; by IRQ0/PIT and so is independent of the RTC), and Cx = the carry flag on
; return (reported, not required: some BIOSes set carry even on success). The
; elapsed BIOS tick is the ground truth: it can only advance if the 86h call
; blocked, which it can only do if the RTC periodic interrupt is delivered on
; IRQ8. A return with no elapsed time prints RTC86UNSUP (carry set, unsupported
; or busy) or RTC86NOWAIT (carry clear, returned instantly).
;
; Build and run (needs nasm, mtools, and a DOS boot floppy):
;     nasm -f bin -o RTCTEST.COM tests/rtctest.asm
;     cp disks/demodisk.img /tmp/rtctest.img
;     mcopy -i /tmp/rtctest.img RTCTEST.COM ::RTCTEST.COM
;     # add a line "RTCTEST" to the image's AUTOEXEC.BAT to auto-run it
; then boot the image headless with an AMI or Quadtel BIOS and read 0xE9 on
; stderr:
;     ./idealpc --fda /tmp/rtctest.img <bios-even> <bios-odd> 2>&1

BITS 16
org 0x100

E9      equ 0xE9
BDA_TICK equ 0x46C              ; 0040:006C timer tick, low word, linear address

; INT 15h AH=86h interval, in microseconds: 0x001E8480 = 2000000 (2 s), long
; enough that several 18.2 Hz ticks elapse so the delta is robustly non-zero
; regardless of where the wait starts within a tick.
WAIT_CX equ 0x001E
WAIT_DX equ 0x8480

start:
        mov     ax, cs
        mov     ds, ax
        mov     es, ax

        mov     al, 'S'
        call    putc

        ; BIOS tick before the wait. The 286 has no FS/GS, so reach the BIOS
        ; data area at segment 0 through DS, saved and restored around the read.
        push    ds
        xor     ax, ax
        mov     ds, ax
        mov     ax, [BDA_TICK]
        pop     ds
        mov     [tick0], ax

        ; INT 15h AH=86h: wait WAIT_CX:WAIT_DX microseconds
        mov     ah, 0x86
        mov     cx, WAIT_CX
        mov     dx, WAIT_DX
        int     0x15
        sbb     bp, bp                  ; bp = 0xFFFF if CF set, else 0

        ; BIOS tick after
        push    ds
        xor     ax, ax
        mov     ds, ax
        mov     ax, [BDA_TICK]
        pop     ds
        mov     [tick1], ax

        ; The BIOS tick (IRQ0/PIT, 18.2 Hz) is independent of the RTC, so a
        ; non-zero delta proves the 86h call actually blocked for the interval
        ; rather than returning at once. CF semantics vary by BIOS, so the
        ; elapsed time is the ground truth; CF is reported as a suffix.
        mov     ax, [tick1]
        sub     ax, [tick0]
        mov     [delta], ax
        jz      .nowait

        mov     si, msg_pass
        call    puts
        mov     ax, [delta]
        call    puthex16
        mov     al, ' '
        call    putc
        mov     al, 'C'                 ; report the carry state
        call    putc
        mov     al, '0'
        test    bp, bp
        jz      .cf0
        mov     al, '1'
.cf0:
        call    putc
        mov     al, 0x0A
        call    putc
        jmp     .done

.nowait:
        ; no time elapsed: distinguish an unsupported/busy return (CF set) from
        ; an instant successful return (CF clear)
        mov     si, msg_nowait
        test    bp, bp
        jz      .emit_nw
        mov     si, msg_unsup
.emit_nw:
        call    puts
        mov     al, 0x0A
        call    putc

.done:
        mov     ax, 0x4C00
        int     0x21

; --- helpers ---------------------------------------------------------------

; putc: write AL to the 0xE9 debug port
putc:
        push    dx
        mov     dx, E9
        out     dx, al
        pop     dx
        ret

; puts: write the 0-terminated string at DS:SI to 0xE9
puts:
        push    ax
        push    si
.loop:
        lodsb
        test    al, al
        jz      .end
        call    putc
        jmp     .loop
.end:
        pop     si
        pop     ax
        ret

; puthex16: write AX as four hex digits to 0xE9
puthex16:
        push    ax
        push    cx
        mov     cx, 4
.digit:
        rol     ax, 4
        push    ax
        and     al, 0x0F
        add     al, '0'
        cmp     al, '9'
        jbe     .emit
        add     al, 7           ; 'A'..'F'
.emit:
        call    putc
        pop     ax
        loop    .digit
        pop     cx
        pop     ax
        ret

msg_pass:   db 'RTC86PASS ', 0
msg_unsup:  db 'RTC86UNSUP', 0
msg_nowait: db 'RTC86NOWAIT', 0

tick0:  dw 0
tick1:  dw 0
delta:  dw 0
