; bios.asm - idealpc's own clean-room IBM PC/AT (5170) system BIOS
;
; A freely licensed (UNLICENSE) 64 KB system BIOS for the idealpc 286 emulator,
; written from public hardware specifications only (see docs/ideal-bios.md for
; the specification and the clean-room rules). It is mapped at F0000-FFFFF; the
; CPU resets to FFFF:0000 and the far jump there enters POST.
;
; Phase-1 bring-up path (docs/ideal-bios.md section 6.1): reset entry, the 8259
; PICs, the 8254 timer, the 8042 keyboard controller, the interrupt vector table
; and the BIOS data area built from CMOS, then a sign-on. Each POST step writes a
; checkpoint code to port 80h, which the emulator echoes with --debug=i, like a
; POST diagnostic card. The disk and boot path follow in later milestones.

.286p
_BIOS segment byte public use16 'CODE'
    assume  cs:_BIOS, ds:_BIOS, es:_BIOS, ss:_BIOS
    org     0

;================================================================
; Constants
;================================================================
POST_PORT       equ 80h             ; POST checkpoint latch (DMA page spare)

PIC1_CMD        equ 20h             ; master 8259A
PIC1_DATA       equ 21h
PIC2_CMD        equ 0A0h            ; slave 8259A
PIC2_DATA       equ 0A1h
EOI             equ 20h             ; non-specific end-of-interrupt

PIT_CH0         equ 40h             ; 8254 channel 0 (system tick)
PIT_CTRL        equ 43h

KBC_DATA        equ 60h             ; 8042 data port
KBC_CMD         equ 64h             ; 8042 command/status port

CMOS_INDEX      equ 70h
CMOS_DATA       equ 71h
CMOS_EQUIP      equ 14h             ; equipment byte
CMOS_BASE_LO    equ 15h             ; base memory KB (low/high)
CMOS_BASE_HI    equ 16h

BDA_SEG         equ 0040h           ; BIOS data area segment
VID_MONO        equ 0B000h          ; monochrome text regen buffer

ROM_SEG         equ 0F000h          ; this BIOS segment

STACK_SEG       equ 0000h
STACK_TOP       equ 7000h           ; early stack below the boot-sector area

;----------------------------------------------------------------
; POST checkpoint macro: write a code to port 80h.
;----------------------------------------------------------------
post    macro   code
        mov     al, code
        out     POST_PORT, al
        endm

bios_base:

;================================================================
; POST entry (reached from the reset far jump at FFFF:0000)
;================================================================
post_start:
        cli
        cld

        mov     ax, cs
        mov     ds, ax                  ; DS = F000 (ROM data)

        mov     ax, STACK_SEG           ; early real-mode stack
        mov     ss, ax
        mov     sp, STACK_TOP

        ; A warm reset keeps RAM and device state, so the CMOS shutdown
        ; byte says why we are here. Code 09h is the return from an INT
        ; 15h AH=87h block move; 00h (or anything else) is a cold boot.
        mov     al, 0Fh
        call    cmos_in
        push    ax                      ; preserve the code
        mov     al, 0Fh
        mov     ah, 00h
        call    cmos_out                ; clear it for the next reset
        pop     ax
        cmp     al, 09h
        je      blockmove_return

        call    post_cpuflags           ; CPU register and flag sanity
        post    01h                     ; CPU and stack alive

        call    init_pics
        post    02h

        call    init_pit
        post    03h

        call    init_kbc
        post    04h

        call    init_ivt
        post    05h

        call    init_bda
        post    06h

        call    post_selftest           ; ROM checksum diagnostic
        post    07h

        call    post_memtest            ; base memory pattern test
        post    08h

        call    post_extmem             ; extended memory check vs CMOS size
        post    09h

        call    post_rtcdma             ; RTC validity and DMA register test
        post    0Ah

        call    post_fdc                ; floppy controller self-test
        post    0Bh

        call    post_hdc                ; fixed-disk controller self-test
        post    0Ch

        call    init_option_roms        ; bring up adapter ROMs (video first)
        post    0Dh

        call    sign_on

        sti                             ; interrupts on: the timer tick runs
        post    0FFh                    ; POST complete

        call    post_irqtest            ; confirm the timer IRQ reaches INT 08h
        call    post_kbirq              ; confirm the keyboard IRQ reaches INT 09h
        call    post_rtcper             ; confirm the RTC periodic IRQ reaches INT 70h
        call    post_rtcupd             ; confirm the RTC update IRQ reaches INT 70h
        call    beep                    ; one short beep: POST succeeded

        call    post_cmoscheck          ; validate the CMOS configuration checksum
        call    post_errsummary         ; if soft errors, prompt F1 resume / F2 Setup
        or      al, al
        jnz     post_boot               ; errors handled: skip the optional offer
        call    setup_prompt            ; otherwise offer the in-ROM Setup (F1/serial)
post_boot:
        call    int19_boot              ; load and run the boot sector
        jmp     halt                    ; (only reached if the boot returns)

;================================================================
; post_cpuflags: a quick CPU sanity test before anything depends on it.
; Walk a pattern through the general registers and confirm the arithmetic
; flags (carry, zero, sign, overflow) behave. A failure latches C0h. Runs
; with interrupts off and no reliance on RAM beyond the stack.
;================================================================
post_cpuflags:
        mov     ax, 0AAAAh              ; walk AAAA through the GPRs
        mov     bx, ax
        mov     cx, bx
        mov     dx, cx
        mov     si, dx
        mov     di, si
        mov     bp, di
        cmp     bp, 0AAAAh
        jne     cpuf_fail
        mov     ax, 05555h              ; and the complement
        mov     bx, ax
        mov     cx, bx
        mov     dx, cx
        mov     si, dx
        mov     di, si
        mov     bp, di
        cmp     bp, 05555h
        jne     cpuf_fail
        stc                             ; carry set then clear
        jnc     cpuf_fail
        clc
        jc      cpuf_fail
        xor     ax, ax                  ; zero flag
        jnz     cpuf_fail
        mov     al, 0FFh
        add     al, 1                   ; -> 00, CF=1 ZF=1
        jnc     cpuf_fail
        jnz     cpuf_fail
        mov     al, 7Fh
        add     al, 1                   ; -> 80h, OF=1 SF=1
        jno     cpuf_fail
        jns     cpuf_fail
        ret
cpuf_fail:
        mov     al, 0C0h                ; CPU register/flag failure
        jmp     post_fatal

;================================================================
; init_pics: program the master and slave 8259A controllers. Master
; vectors base at 08h, slave at 70h, cascade on IRQ2. Unmask the
; timer, keyboard, cascade, and floppy lines on the master; mask the
; slave until its devices are brought up.
;================================================================
init_pics:
        mov     al, 11h                 ; ICW1: edge, cascade, ICW4 to follow
        out     PIC1_CMD, al
        out     PIC2_CMD, al
        mov     al, 08h                 ; ICW2 master: vector base 08h
        out     PIC1_DATA, al
        mov     al, 70h                 ; ICW2 slave: vector base 70h
        out     PIC2_DATA, al
        mov     al, 04h                 ; ICW3 master: slave on IRQ2 (bit 2)
        out     PIC1_DATA, al
        mov     al, 02h                 ; ICW3 slave: cascade identity 2
        out     PIC2_DATA, al
        mov     al, 01h                 ; ICW4: 8086 mode
        out     PIC1_DATA, al
        out     PIC2_DATA, al
        mov     al, 0FFh                ; OCW1 slave: all masked for now
        out     PIC2_DATA, al
        ; verify the master IMR latches writes: two patterns, read back
        mov     al, 0AAh
        out     PIC1_DATA, al
        in      al, PIC1_DATA
        cmp     al, 0AAh
        jne     pic_fail
        mov     al, 055h
        out     PIC1_DATA, al
        in      al, PIC1_DATA
        cmp     al, 055h
        jne     pic_fail
        mov     al, 0B8h                ; OCW1 master: unmask IRQ0,1,2,6
        out     PIC1_DATA, al
        ret
pic_fail:
        mov     al, 0C4h                ; interrupt controller failure
        jmp     post_fatal

;================================================================
; init_pit: program 8254 channel 0 for the 18.2 Hz system tick
; (mode 3, binary, 16-bit count 0 = 65536).
;================================================================
init_pit:
        mov     al, 36h                 ; ch0, LSB then MSB, mode 3, binary
        out     PIT_CTRL, al
        xor     al, al
        out     PIT_CH0, al             ; count LSB
        out     PIT_CH0, al             ; count MSB (0000h = 65536)
        ; verify channel 0 is counting: latch, read, spin, latch, read again
        mov     al, 00h                 ; latch counter 0
        out     PIT_CTRL, al
        in      al, PIT_CH0             ; count1 low
        mov     bl, al
        in      al, PIT_CH0             ; count1 high
        mov     bh, al
        mov     cx, 0100h               ; brief spin so the counter advances
pit_spin:
        loop    pit_spin
        mov     al, 00h
        out     PIT_CTRL, al
        in      al, PIT_CH0             ; count2 low
        mov     ah, al
        in      al, PIT_CH0             ; count2 high (AL = high, AH = low)
        cmp     al, bh
        jne     pit_counting
        cmp     ah, bl
        jne     pit_counting
        mov     al, 0C5h                ; timer not counting
        jmp     post_fatal
pit_counting:
        ret

;================================================================
; init_kbc: enable the keyboard interface and program the controller
; command byte for keyboard IRQ, the system flag, and set-2 to set-1
; scan-code translation so INT 09h receives set-1 codes.
;================================================================
init_kbc:
        ; controller self-test: 0AAh returns 55h on a good 8042
        call    kbc_wait_in
        mov     al, 0AAh
        out     KBC_CMD, al
        call    kbc_wait_in2            ; wait for the reply (OBF set)
        in      al, KBC_DATA
        cmp     al, 55h
        jne     kbc_fail
        ; keyboard interface test: 0ABh returns 00h when the line is good
        call    kbc_wait_in
        mov     al, 0ABh
        out     KBC_CMD, al
        call    kbc_wait_in2
        in      al, KBC_DATA
        test    al, al
        jnz     kbc_fail
        ; program the command byte with the keyboard disabled and IRQ1 off,
        ; so the reset replies below arrive by polling without an IRQ edge
        call    kbc_wait_in
        mov     al, 60h                 ; write controller command byte
        out     KBC_CMD, al
        call    kbc_wait_in
        mov     al, 54h                 ; translate | SYS | keyboard disabled
        out     KBC_DATA, al
        ; keyboard reset and stuck-key test: issue RESET (FFh) to the
        ; keyboard and confirm the ACK (FAh) and BAT-passed (AAh) replies;
        ; a bad reset means a dead keyboard. Then, with the keyboard still
        ; disabled, the output buffer must be empty: a byte there would be a
        ; stuck key feeding scan codes.
        call    kbc_wait_in
        mov     al, 0FFh                ; keyboard RESET
        out     KBC_DATA, al
        call    kbc_wait_in2
        in      al, KBC_DATA            ; ACK
        cmp     al, 0FAh
        jne     kbc_fail
        call    kbc_wait_in2
        in      al, KBC_DATA            ; BAT result
        cmp     al, 0AAh
        jne     kbc_fail
        in      al, KBC_CMD             ; status: OBF set would be a stuck key
        test    al, 01h
        jnz     kbc_fail
        ; bring the interface up and enable the keyboard IRQ
        call    kbc_wait_in
        mov     al, 0AEh                ; enable keyboard interface
        out     KBC_CMD, al
        call    kbc_wait_in
        mov     al, 60h                 ; write controller command byte
        out     KBC_CMD, al
        call    kbc_wait_in
        mov     al, 45h                 ; IRQ1 | SYS | translate
        out     KBC_DATA, al
        ret
kbc_fail:
        mov     al, 0C2h                ; 8042 / keyboard controller failure
        jmp     post_fatal

;================================================================
; post_selftest: diagnostic that sums the whole 64 KB ROM; a correct
; image (with the checksum byte fixed up at build time) sums to 0. On
; a mismatch it emits POST code C1h and continues, since idealpc does
; not gate execution on the system BIOS checksum.
;================================================================
post_selftest:
        push    ds
        push    si
        mov     ax, cs
        mov     ds, ax
        xor     si, si
        xor     bl, bl                  ; 8-bit running sum
        xor     cx, cx                  ; 0 -> 65536 iterations
pst_sum:
        mov     al, [si]
        add     bl, al
        inc     si
        loop    pst_sum
        test    bl, bl
        jz      pst_ok
        mov     al, 0C1h                ; ROM checksum error
        out     POST_PORT, al
pst_ok:
        pop     si
        pop     ds
        ret

;================================================================
; post_memtest: non-destructive pattern test of conventional memory.
; One word per 2 KB window across 0-640 KB is saved, written with two
; complementary patterns and read back, then restored, so the test is
; safe to run after the vectors and BDA are in place. A read-back
; mismatch is a RAM fault: POST code C3h, then halt.
;================================================================
post_memtest:
        push    es
        mov     bx, 0000h               ; current window (paragraphs)
mt_loop:
        mov     es, bx
        mov     dx, word ptr es:[0]     ; save the original word
        mov     word ptr es:[0], 0AA55h
        cmp     word ptr es:[0], 0AA55h
        jne     mt_fail
        mov     word ptr es:[0], 055AAh
        cmp     word ptr es:[0], 055AAh
        jne     mt_fail
        mov     word ptr es:[0], dx     ; restore
        add     bx, 0080h               ; next 2 KB window
        cmp     bx, 0A000h              ; past 640 KB?
        jb      mt_loop
        pop     es
        ret
mt_fail:
        mov     word ptr es:[0], dx     ; best effort restore
        mov     al, 0C3h                ; base memory failure
        jmp     post_fatal

;================================================================
; post_extmem: cross-check the CMOS extended-memory size against real
; RAM. If CMOS 30h/31h reports no extended memory the test is skipped.
; Otherwise it enables A20 and probes the base of extended memory (the
; HMA at physical 100000h, reachable in real mode as FFFF:0010) with a
; non-destructive save/pattern/restore. A20 is opened only for the probe
; and closed again, so the boot sees the AT default (A20 off, 1 MB
; wraparound) and HIMEM enables it later. A missing or faulty word latches
; CDh. This checks that declared extended memory is actually present; a
; full sweep is left to memory managers through the AH=87h path.
;================================================================
post_extmem:
        push    ds
        push    es
        mov     al, 31h
        call    cmos_in
        mov     ah, al
        mov     al, 30h
        call    cmos_in                 ; AX = extended KB
        test    ax, ax
        jz      xmem_done               ; none configured: nothing to check
        call    a20_enable_post
        mov     ax, 0FFFFh
        mov     es, ax                  ; ES:0010h = physical 100000h
        mov     bx, 0010h
        mov     dx, word ptr es:[bx]    ; save the original word
        mov     word ptr es:[bx], 05AA5h
        cmp     word ptr es:[bx], 05AA5h
        jne     xmem_fail
        mov     word ptr es:[bx], 0A55Ah
        cmp     word ptr es:[bx], 0A55Ah
        jne     xmem_fail
        mov     word ptr es:[bx], dx    ; restore the word
        call    a20_disable_post        ; restore the A20 boot default (off)
xmem_done:
        pop     es
        pop     ds
        ret
xmem_fail:
        mov     word ptr es:[bx], dx    ; best-effort restore
        call    a20_disable_post
        pop     es
        pop     ds
        mov     al, 0CDh                ; extended memory absent or faulty
        jmp     post_fatal

;----------------------------------------------------------------
; a20_enable_post / a20_disable_post: open or close the A20 gate through
; the 8042 output port. Preserve AX. Used by the extended-memory probe.
;----------------------------------------------------------------
a20_enable_post:
        push    ax
        call    kbc_wait_in
        mov     al, 0D1h                ; write 8042 output port
        out     KBC_CMD, al
        call    kbc_wait_in
        mov     al, 0DFh                ; reset high, A20 enabled
        out     KBC_DATA, al
        pop     ax
        ret
a20_disable_post:
        push    ax
        call    kbc_wait_in
        mov     al, 0D1h
        out     KBC_CMD, al
        call    kbc_wait_in
        mov     al, 0DDh                ; reset high, A20 disabled
        out     KBC_DATA, al
        pop     ax
        ret

;================================================================
; post_rtcdma: validate the MC146818 RTC and the 8237 DMA controller.
; The RTC must report valid time (status D bit 7) with its oscillator
; running (status A divider bits = 010). DMA channel 0's base address
; register must latch a written value and read it back through the
; byte-pointer flip-flop. Failures latch C9h (RTC) or C8h (DMA).
;================================================================
post_rtcdma:
        ; RTC: valid RAM/time flag
        mov     al, 0Dh
        call    cmos_in
        test    al, 80h                 ; VRT: battery/time valid?
        jz      rtc_fail
        ; RTC: oscillator on, 32.768 kHz divider (status A bits 6:4 = 010)
        mov     al, 0Ah
        call    cmos_in
        and     al, 70h
        cmp     al, 20h
        jne     rtc_fail
        ; DMA: channel 0 base address register read/write through the flip-flop
        out     0Ch, al                 ; clear byte-pointer flip-flop
        mov     al, 34h
        out     00h, al                 ; base address low
        mov     al, 12h
        out     00h, al                 ; base address high
        out     0Ch, al                 ; clear flip-flop again
        in      al, 00h                 ; read low
        cmp     al, 34h
        jne     dma_fail
        in      al, 00h                 ; read high
        cmp     al, 12h
        jne     dma_fail
        ret
rtc_fail:
        mov     al, 0C9h                ; real-time clock failure
        jmp     post_fatal
dma_fail:
        mov     al, 0C8h                ; DMA controller failure
        jmp     post_fatal

;================================================================
; post_fdc: floppy controller self-test. Pulse the DOR reset line
; with the IRQ/DMA enable off (so no stray IRQ6), wait for the main
; status register to show RQM, then issue SENSE INTERRUPT STATUS and
; check ST0 reports the post-reset polling state (top bits 11b). The
; controller is left idle with reset released and IRQ/DMA enabled.
; Failure latches CAh.
;================================================================
post_fdc:
        mov     dx, 3F2h                ; Digital Output Register
        xor     al, al
        out     dx, al                  ; enter reset (DOR bit 2 low)
        mov     al, 04h                 ; leave reset, IRQ/DMA off
        out     dx, al
        mov     dx, 3F4h                ; Main Status Register
        mov     cx, 1000h               ; wait for RQM
fdc_rqm:
        in      al, dx
        test    al, 80h
        jnz     fdc_sense
        loop    fdc_rqm
        jmp     fdc_fail
fdc_sense:
        mov     dx, 3F5h                ; data register
        mov     al, 08h                 ; SENSE INTERRUPT STATUS
        out     dx, al
        call    fdc_wait_rqm
        mov     dx, 3F5h
        in      al, dx                  ; ST0
        mov     bl, al
        call    fdc_wait_rqm
        mov     dx, 3F5h
        in      al, dx                  ; present cylinder (drain result)
        and     bl, 0C0h                ; interrupt code
        cmp     bl, 0C0h                ; reset/polling state?
        jne     fdc_fail
        mov     dx, 3F2h
        mov     al, 0Ch                 ; idle: reset released, IRQ/DMA on
        out     dx, al
        ret
fdc_fail:
        mov     al, 0CAh                ; floppy controller failure
        jmp     post_fatal

;----------------------------------------------------------------
; fdc_wait_rqm: spin until the FDC main status register shows RQM.
;----------------------------------------------------------------
fdc_wait_rqm:
        push    ax
        push    cx
        push    dx
        mov     dx, 3F4h
        mov     cx, 1000h
fwr_spin:
        in      al, dx
        test    al, 80h
        jnz     fwr_done
        loop    fwr_spin
fwr_done:
        pop     dx
        pop     cx
        pop     ax
        ret

;================================================================
; post_hdc: fixed-disk controller self-test. Select drive 0 and issue
; EXECUTE DEVICE DIAGNOSTIC (90h); the WD1003/ATA controller answers for
; the channel whether or not a drive is attached. A passing controller
; leaves 01h in the error register (1F1h), meaning drive 0 passed and
; drive 1 passed or is absent. Any other code latches C3h.
;================================================================
post_hdc:
        mov     dx, 1F6h                ; drive/head register
        mov     al, 0A0h                ; select drive 0, head 0
        out     dx, al
        call    hdc_wait_ready          ; wait for BSY to clear
        mov     dx, 1F7h                ; command register
        mov     al, 90h                 ; EXECUTE DEVICE DIAGNOSTIC
        out     dx, al
        call    hdc_wait_ready
        mov     dx, 1F1h                ; error register holds the result code
        in      al, dx
        cmp     al, 01h                 ; 01h = controller passed
        jne     hdc_fail
        ; The controller passed; now find out whether a drive answers. Issue
        ; IDENTIFY DEVICE and wait (bounded) for DRQ. A real drive asserts DRQ
        ; with its 256-word parameter block; an empty channel times out. Record
        ; the result in BDA 40:75 (fixed-disk count) so INT 13h and DOS never
        ; probe a drive that is not there.
        mov     dx, 1F6h
        mov     al, 0A0h                ; select drive 0
        out     dx, al
        call    hdd_wait_ready
        jc      phd_none
        mov     dx, 1F7h
        mov     al, 0ECh                ; IDENTIFY DEVICE
        out     dx, al
        call    hdd_wait_drq
        jc      phd_none
        mov     cx, 256                 ; drain the parameter block to clear DRQ
        mov     dx, 1F0h
phd_drain:
        in      ax, dx
        loop    phd_drain
        mov     cl, 1                   ; one fixed disk present
        jmp     phd_record
phd_none:
        xor     cl, cl                  ; no fixed disk
phd_record:
        push    ds
        mov     ax, BDA_SEG
        mov     ds, ax
        mov     byte ptr ds:[75h], cl
        pop     ds
        ret
hdc_fail:
        mov     al, 0CBh                ; fixed-disk controller failure
        jmp     post_fatal

;----------------------------------------------------------------
; hdc_wait_ready: spin until the fixed-disk status register (1F7h)
; shows BSY clear. With no drive attached the status reads 0, so the
; wait falls through at once. Preserves all registers.
;----------------------------------------------------------------
hdc_wait_ready:
        push    ax
        push    cx
        push    dx
        mov     dx, 1F7h
        mov     cx, 1000h
phwr_spin:
        in      al, dx
        test    al, 80h                 ; BSY?
        jz      phwr_done
        loop    phwr_spin
phwr_done:
        pop     dx
        pop     cx
        pop     ax
        ret

;================================================================
; post_fatal: an unrecoverable POST error. AL holds the diagnostic
; code; latch it to port 80h and halt. (A later phase sounds the
; matching beep code once the speaker path is wired in.)
;================================================================
post_fatal:
        out     POST_PORT, al           ; latch the diagnostic code
        mov     bl, al
        and     bl, 0Fh                 ; sound the low nibble as a beep code
        jz      pf_halt
        call    beep_code
pf_halt:
        hlt
        jmp     pf_halt

;================================================================
; beep: sound one short tone on the PC speaker. PIT channel 2 runs in
; mode 3 (square wave) at ~900 Hz, gated on through port 61h bits 1:0,
; held for a short interval, then gated off. Uses ports only, so it
; works during early POST with interrupts disabled. Preserves AX.
;================================================================
beep:
        push    ax
        mov     al, 0B6h                ; 8254: ch2, lo/hi byte, mode 3
        out     43h, al
        mov     al, 033h                ; reload 0533h -> ~896 Hz
        out     42h, al
        mov     al, 05h
        out     42h, al
        in      al, 61h                 ; gate the speaker on (bits 1:0)
        or      al, 03h
        out     61h, al
        call    beep_delay
        in      al, 61h                 ; gate the speaker off
        and     al, 0FCh
        out     61h, al
        pop     ax
        ret

;----------------------------------------------------------------
; beep_delay: a crude busy-wait sized for a short, audible interval.
; Preserves all registers.
;----------------------------------------------------------------
beep_delay:
        push    cx
        push    dx
        mov     dx, 0024h               ; outer passes (tuned for ~0.2 s at 6 MHz)
bd_outer:
        xor     cx, cx                  ; inner loop runs 65536 times
bd_inner:
        loop    bd_inner
        dec     dx
        jnz     bd_outer
        pop     dx
        pop     cx
        ret

;----------------------------------------------------------------
; beep_code: sound BL short beeps with a silent gap between, for a POST
; error code. Preserves AX.
;----------------------------------------------------------------
beep_code:
        call    beep
        call    beep_delay              ; silent gap between beeps
        dec     bl
        jnz     beep_code
        ret

;================================================================
; post_irqtest: confirm the timer interrupt is wired through to INT
; 08h by waiting for the BDA tick count at 40:6C to advance. HLT parks
; the CPU until the next hardware interrupt; a handful of ticks are
; allowed in case a non-timer IRQ wakes it first. A stuck tick means
; the IRQ path is broken: POST code C7h and halt.
;================================================================
post_irqtest:
        push    ds
        mov     ax, BDA_SEG
        mov     ds, ax
        mov     bx, word ptr ds:[6Ch]   ; tick snapshot
        mov     cx, 8                   ; bounded wait
irq_wait:
        sti
        hlt                             ; wake on the next interrupt
        mov     ax, word ptr ds:[6Ch]
        cmp     ax, bx
        jne     irq_ok
        loop    irq_wait
        mov     al, 0C7h                ; timer IRQ not reaching INT 08h
        jmp     post_fatal
irq_ok:
        pop     ds
        ret

;================================================================
; post_rtcper: confirm the MC146818 periodic interrupt reaches INT 70h.
; Arm the periodic-wait counter at 40:9C, set register A to rate 6
; (1024 Hz), clear any stale flag by reading register C, enable the
; periodic interrupt (status B bit 6), and unmask IRQ8 on the slave PIC.
; The INT 70h handler advances 40:9C on each periodic tick; wait for a
; couple of ticks. When done the RTC is left as found (PIE off, IRQ8
; masked). A stuck counter means the IRQ8 path is broken: code C6h.
;================================================================
post_rtcper:
        push    ds
        mov     ax, BDA_SEG
        mov     ds, ax
        mov     word ptr ds:[9Ch], 0    ; periodic tick counter
        mov     byte ptr ds:[0A0h], 1   ; mark a periodic wait active
        ; register A: keep the oscillator bits, select rate 6 (1024 Hz)
        mov     al, 0Ah
        call    cmos_in
        and     al, 0F0h
        or      al, 06h
        mov     ah, al
        mov     al, 0Ah
        call    cmos_out
        mov     al, 0Ch                 ; read register C to clear stale flags
        call    cmos_in
        ; status B: set PIE (bit 6), keep SET (bit 7) clear
        mov     al, 0Bh
        call    cmos_in
        or      al, 40h
        and     al, 7Fh
        mov     ah, al
        mov     al, 0Bh
        call    cmos_out
        in      al, PIC2_DATA           ; unmask IRQ8 on the slave
        and     al, 0FEh
        out     PIC2_DATA, al
        mov     cx, 0020h               ; bounded fallback
rtcp_wait:
        sti
        hlt                             ; wake on the next interrupt
        cmp     word ptr ds:[9Ch], 2
        jae     rtcp_ok
        loop    rtcp_wait
        call    rtcp_disable
        mov     al, 0C6h                ; RTC periodic interrupt not firing
        jmp     post_fatal
rtcp_ok:
        call    rtcp_disable
        pop     ds
        ret

;----------------------------------------------------------------
; rtcp_disable: turn the periodic interrupt off (status B bit 6),
; re-mask IRQ8, and clear the periodic-wait flag. Call with DS = BDA.
;----------------------------------------------------------------
rtcp_disable:
        mov     al, 0Bh
        call    cmos_in
        and     al, 0BFh                ; clear PIE
        mov     ah, al
        mov     al, 0Bh
        call    cmos_out
        in      al, PIC2_DATA           ; re-mask IRQ8
        or      al, 01h
        out     PIC2_DATA, al
        mov     byte ptr ds:[0A0h], 0
        ret

;================================================================
; post_kbirq: confirm the keyboard interrupt reaches INT 09h. Issue the
; keyboard ECHO command (EEh); the keyboard answers EEh, which raises
; IRQ1 now that the command byte enables it. The reply sits in the 8042
; output buffer until INT 09h reads it, so after enabling interrupts the
; output buffer must drain. If it stays full the IRQ1 path is broken:
; POST code CEh.
;================================================================
post_kbirq:
        cli                             ; hold INT 09h off so the reply is
        call    kbc_wait_in             ; latched (IRR) and visible to the poll
        mov     al, 0EEh                ; keyboard ECHO
        out     KBC_DATA, al
        call    kbc_wait_in2            ; wait for the echo reply (OBF set)
        mov     cx, 0020h               ; bounded wait
        sti                             ; now the latched IRQ1 can fire
kbi_wait:
        hlt                             ; wake on the next interrupt
        in      al, KBC_CMD             ; status port
        test    al, 01h                 ; OBF still set (reply not consumed)?
        jz      kbi_ok
        loop    kbi_wait
        mov     al, 0CEh                ; keyboard IRQ not reaching INT 09h
        jmp     post_fatal
kbi_ok:
        ret

;================================================================
; post_rtcupd: confirm the RTC update-ended interrupt reaches INT 70h.
; Arm the counter, enable the update-ended interrupt (status B bit 4),
; unmask IRQ8, and wait for the once-per-second update to advance the
; counter. On success the RTC is left as found. A stuck counter latches
; CCh. The INT 70h handler counts both periodic and update ticks.
;================================================================
post_rtcupd:
        push    ds
        mov     ax, BDA_SEG
        mov     ds, ax
        mov     word ptr ds:[9Ch], 0
        mov     byte ptr ds:[0A0h], 1
        mov     al, 0Ch                 ; clear stale flags
        call    cmos_in
        mov     al, 0Bh                 ; enable UIE (bit 4), keep SET clear
        call    cmos_in
        or      al, 10h
        and     al, 7Fh
        mov     ah, al
        mov     al, 0Bh
        call    cmos_out
        in      al, PIC2_DATA           ; unmask IRQ8
        and     al, 0FEh
        out     PIC2_DATA, al
        mov     cx, 0050h               ; bounded wait (update ticks ~1/s)
rtcu_wait:
        sti
        hlt
        cmp     word ptr ds:[9Ch], 1
        jae     rtcu_ok
        loop    rtcu_wait
        call    rtcu_disable
        mov     al, 0CCh                ; RTC update interrupt not firing
        jmp     post_fatal
rtcu_ok:
        call    rtcu_disable
        pop     ds
        ret

;----------------------------------------------------------------
; rtcu_disable: turn the update-ended interrupt off, re-mask IRQ8, and
; clear the wait flag. Call with DS = BDA.
;----------------------------------------------------------------
rtcu_disable:
        mov     al, 0Bh
        call    cmos_in
        and     al, 0EFh                ; clear UIE
        mov     ah, al
        mov     al, 0Bh
        call    cmos_out
        in      al, PIC2_DATA
        or      al, 01h
        out     PIC2_DATA, al
        mov     byte ptr ds:[0A0h], 0
        ret

;================================================================
; post_cmoscheck: validate the CMOS configuration checksum. Sum
; registers 10h-2Dh and compare with the stored value at 2Eh/2Fh. On a
; mismatch set the diagnostic-status bit (0Eh bit 6, "checksum bad").
; The condition is reported later by post_errsummary, with the other
; accumulated soft errors, so the operator can resume or run Setup.
;================================================================
post_cmoscheck:
        push    bx
        push    dx
        call    calc_cmos_cksum         ; DX = sum of 10h..2Dh
        mov     al, 2Eh
        call    cmos_in
        mov     bh, al                  ; stored high byte
        mov     al, 2Fh
        call    cmos_in
        mov     bl, al                  ; stored low byte
        cmp     dx, bx
        je      cck_ok
        mov     al, 0Eh                 ; diagnostic status
        call    cmos_in
        or      al, 40h                 ; bit 6: configuration checksum bad
        mov     ah, al
        mov     al, 0Eh
        call    cmos_out
cck_ok:
        pop     dx
        pop     bx
        ret

;================================================================
; post_errsummary: if POST recorded any soft errors in the CMOS
; diagnostic-status byte (0Eh), list them and stop with the standard
; "press F1 to resume, F2 for Setup" prompt, so the operator decides
; whether to boot or fix the configuration. Reported bits: 7 = battery
; or clock power lost (161), 6 = configuration checksum bad (162). With
; no recorded errors it returns AL=0 and the caller shows the ordinary
; optional Setup offer instead. Otherwise it handles the prompt (running
; Setup on F2 or serial ESC) and returns AL=1.
;================================================================
post_errsummary:
        mov     al, 0Eh
        call    cmos_in
        and     al, 0C0h                ; bit7 battery, bit6 checksum
        jnz     es_haveerr
        xor     al, al                  ; no soft errors recorded
        ret
es_haveerr:
        mov     bl, al                  ; keep the error bits
        mov     si, offset s_posterr
        call    con_puts
        test    bl, 80h
        jz      es_nobat
        mov     si, offset s_errbat
        call    con_puts
es_nobat:
        test    bl, 40h
        jz      es_nocks
        mov     si, offset s_errcks
        call    con_puts
es_nocks:
        mov     si, offset s_errask
        call    con_puts
es_wait:
        mov     dx, COM1_LSR            ; serial key?
        in      al, dx
        test    al, 01h
        jz      es_kbd
        mov     dx, COM1_THR
        in      al, dx
        cmp     al, 1Bh                 ; ESC over serial = run Setup
        je      es_setup
        jmp     es_continue             ; any other serial byte = resume
es_kbd:
        mov     ah, 01h                 ; keyboard key waiting?
        int     16h
        jz      es_wait
        cmp     ah, 3Ch                 ; F2 = run Setup
        je      es_f2
        mov     ah, 00h                 ; any other key: consume and resume
        int     16h
        jmp     es_continue
es_f2:
        mov     ah, 00h
        int     16h                     ; consume the F2
es_setup:
        call    setup_main
es_continue:
        mov     al, 1                   ; errors handled
        ret

;================================================================
; In-ROM Setup. A plain line-oriented menu (BBS style), not a
; full-screen editor, so it can be driven over the serial port as
; well as the console. Every character goes to both the display and
; COM1, and input is taken from the keyboard or COM1, whichever comes
; first. COM1 is the standard 3F8h port group.
;================================================================
COM1_THR        equ 3F8h                ; transmit / receive holding register
COM1_LSR        equ 3FDh                ; line status register

;----------------------------------------------------------------
; con_putc: send AL to the display (INT 10h teletype) and COM1.
;----------------------------------------------------------------
con_putc:
        push    ax
        push    bx
        push    dx
        push    ax
        mov     ah, 0Eh                 ; teletype to the display
        mov     bx, 0007h
        int     10h
        pop     ax
        mov     dx, COM1_LSR            ; wait for the transmitter to be ready
cpc_wait:
        push    ax
        in      al, dx
        test    al, 20h                 ; THRE?
        pop     ax
        jz      cpc_wait
        mov     dx, COM1_THR
        out     dx, al
        pop     dx
        pop     bx
        pop     ax
        ret

;----------------------------------------------------------------
; con_puts: send the null-terminated ROM string at CS:SI. The CS
; override means the caller need not set DS.
;----------------------------------------------------------------
con_puts:
        push    ax
        push    si
cps_next:
        mov     al, byte ptr cs:[si]
        test    al, al
        jz      cps_done
        call    con_putc
        inc     si
        jmp     cps_next
cps_done:
        pop     si
        pop     ax
        ret

;----------------------------------------------------------------
; con_getc: block until a character arrives from COM1 or the
; keyboard, returned in AL. Serial bytes win ties.
;----------------------------------------------------------------
con_getc:
        push    dx
cg_poll:
        mov     dx, COM1_LSR
        in      al, dx
        test    al, 01h                 ; serial data ready?
        jnz     cg_serial
        mov     ah, 01h                 ; keyboard key waiting?
        int     16h
        jz      cg_poll
        mov     ah, 00h
        int     16h                     ; AL = ASCII
        pop     dx
        ret
cg_serial:
        mov     dx, COM1_THR
        in      al, dx                  ; AL = received byte
        pop     dx
        ret

;----------------------------------------------------------------
; con_dec16: print AX in decimal via con_putc.
;----------------------------------------------------------------
con_dec16:
        push    ax
        push    bx
        push    cx
        push    dx
        mov     bx, 10
        xor     cx, cx
cd_div:
        xor     dx, dx
        div     bx                      ; AX / 10, DX = digit
        push    dx
        inc     cx
        test    ax, ax
        jnz     cd_div
cd_out:
        pop     dx
        mov     al, dl
        add     al, '0'
        call    con_putc
        loop    cd_out
        pop     dx
        pop     cx
        pop     bx
        pop     ax
        ret

;----------------------------------------------------------------
; con_hex16 / con_hex8: print AX / AL as hex via con_putc.
;----------------------------------------------------------------
con_hex16:
        push    ax
        mov     al, ah
        call    con_hex8
        pop     ax
        push    ax
        call    con_hex8
        pop     ax
        ret
con_hex8:
        push    ax
        push    cx
        mov     ah, al
        mov     cl, 4
        shr     al, cl
        call    con_nyb
        mov     al, ah
        call    con_nyb
        pop     cx
        pop     ax
        ret
con_nyb:
        and     al, 0Fh
        add     al, '0'
        cmp     al, '9'
        jbe     cn_out
        add     al, 7                   ; 'A'..'F'
cn_out:
        call    con_putc
        ret

;----------------------------------------------------------------
; setup_prompt: print the Setup invitation and wait about two
; seconds. F1 at the keyboard, or any byte on COM1, enters Setup. A
; COM1 byte is left unread so the menu reads it as the first choice.
;----------------------------------------------------------------
setup_prompt:
        mov     si, offset s_prompt
        call    con_puts
        push    ds
        mov     ax, BDA_SEG
        mov     ds, ax
        mov     cx, 37                  ; about two seconds of 18.2 Hz ticks
        mov     bx, word ptr ds:[6Ch]
spw_loop:
        mov     dx, COM1_LSR
        in      al, dx
        test    al, 01h                 ; serial byte waiting?
        jz      spw_kbd
        mov     dx, COM1_THR
        in      al, dx                  ; read it; ESC enters Setup
        cmp     al, 1Bh
        je      spw_enter
        jmp     spw_tick                ; any other serial byte: ignore
spw_kbd:
        mov     ah, 01h                 ; keyboard key waiting?
        int     16h
        jz      spw_tick
        cmp     ah, 3Bh                 ; F1?
        je      spw_f1
        mov     ah, 00h                 ; other key: consume and ignore
        int     16h
        jmp     spw_tick
spw_f1:
        mov     ah, 00h
        int     16h                     ; consume the F1
        jmp     spw_enter
spw_tick:
        mov     ax, word ptr ds:[6Ch]
        cmp     ax, bx
        je      spw_loop                ; same tick: keep polling
        mov     bx, ax
        dec     cx
        jnz     spw_loop
        pop     ds                      ; timed out: no Setup
        ret
spw_enter:
        pop     ds
        call    setup_main
        ret

;----------------------------------------------------------------
; setup_main: show the current configuration and a menu. This first
; version is read-only: any key returns to the boot. Field editing
; and saving follow.
;----------------------------------------------------------------
setup_main:
        call    setup_show
sm_menu:
        mov     si, offset s_menu
        call    con_puts
        call    con_getc
        cmp     al, '1'                 ; 1) set time
        je      sm_settime
        cmp     al, '2'                 ; 2) set diskette A
        je      sm_setflop
        cmp     al, '3'                 ; 3) set fixed disk 0
        je      sm_sethd0
        cmp     al, '4'                 ; 4) set date
        je      sm_setdate
        cmp     al, '5'                 ; 5) set video
        je      sm_setvideo
        cmp     al, '0'                 ; 0) exit and boot
        je      sm_exit
        cmp     al, 1Bh                 ; ESC also exits
        je      sm_exit
        jmp     sm_menu                 ; unknown choice: show the menu again
sm_settime:
        call    setup_set_time
        call    setup_show              ; redraw with the new time
        jmp     sm_menu
sm_setflop:
        call    setup_set_floppy
        call    setup_show              ; redraw with the new diskette type
        jmp     sm_menu
sm_sethd0:
        call    setup_set_hd0
        call    setup_show              ; redraw with the new fixed-disk type
        jmp     sm_menu
sm_setdate:
        call    setup_set_date
        call    setup_show
        jmp     sm_menu
sm_setvideo:
        call    setup_set_video
        call    setup_show
        jmp     sm_menu
sm_exit:
        mov     si, offset s_leave
        call    con_puts
        ret

;----------------------------------------------------------------
; setup_show: print the configuration summary (memory, equipment,
; and the RTC time) to the console.
;----------------------------------------------------------------
setup_show:
        mov     si, offset s_title
        call    con_puts
        ; base memory (BDA 40:13, in KB)
        mov     si, offset s_base
        call    con_puts
        push    es
        mov     ax, BDA_SEG
        mov     es, ax
        mov     ax, word ptr es:[13h]
        pop     es
        call    con_dec16
        mov     si, offset s_kb
        call    con_puts
        ; extended memory (CMOS 30h/31h, in KB)
        mov     si, offset s_ext
        call    con_puts
        mov     al, 31h
        call    cmos_in
        mov     ah, al
        mov     al, 30h
        call    cmos_in                 ; AX = ext KB (AH high, AL low)
        call    con_dec16
        mov     si, offset s_kb
        call    con_puts
        ; equipment word (BDA 40:10)
        mov     si, offset s_equip
        call    con_puts
        push    es
        mov     ax, BDA_SEG
        mov     es, ax
        mov     ax, word ptr es:[10h]
        pop     es
        call    con_hex16
        mov     si, offset s_crlf
        call    con_puts
        ; RTC time HH:MM:SS (CMOS 4/2/0, BCD printed as hex digits)
        mov     si, offset s_time
        call    con_puts
        mov     al, 04h
        call    cmos_in
        call    con_hex8
        mov     al, ':'
        call    con_putc
        mov     al, 02h
        call    cmos_in
        call    con_hex8
        mov     al, ':'
        call    con_putc
        mov     al, 00h
        call    cmos_in
        call    con_hex8
        mov     si, offset s_crlf
        call    con_puts
        ; diskette A type (CMOS 10h high nibble), shown as a capacity label
        mov     si, offset s_flopa
        call    con_puts
        mov     al, 10h
        call    cmos_in
        mov     cl, 4
        shr     al, cl                  ; high nibble = drive A type
        call    setup_put_floptype
        mov     si, offset s_crlf
        call    con_puts
        ; fixed disk 0 type (CMOS 12h high nibble, or 19h when that nibble is Fh)
        mov     si, offset s_hd0
        call    con_puts
        call    setup_get_hd0type       ; AL = type number
        xor     ah, ah
        call    con_dec16
        mov     si, offset s_crlf
        call    con_puts
        ; for a user-defined type (47) show the stored geometry
        call    setup_get_hd0type
        cmp     al, 47
        jne     show_nogeom
        mov     si, offset s_geom
        call    con_puts
        mov     al, 1Ch
        call    cmos_in
        mov     ah, al                  ; cyl high
        mov     al, 1Bh
        call    cmos_in                 ; AX = cylinders
        call    con_dec16
        mov     al, '/'
        call    con_putc
        mov     al, 1Dh
        call    cmos_in                 ; heads
        xor     ah, ah
        call    con_dec16
        mov     al, '/'
        call    con_putc
        mov     al, 23h
        call    cmos_in                 ; sectors
        xor     ah, ah
        call    con_dec16
        mov     si, offset s_crlf
        call    con_puts
show_nogeom:
        ; date MM/DD/YY (CMOS 8/7/9, BCD)
        mov     si, offset s_date
        call    con_puts
        mov     al, 08h
        call    cmos_in
        call    con_hex8
        mov     al, '/'
        call    con_putc
        mov     al, 07h
        call    cmos_in
        call    con_hex8
        mov     al, '/'
        call    con_putc
        mov     al, 09h
        call    cmos_in
        call    con_hex8
        mov     si, offset s_crlf
        call    con_puts
        ; primary display type (CMOS 14h bits 5:4)
        mov     si, offset s_video
        call    con_puts
        mov     al, 14h
        call    cmos_in
        mov     cl, 4
        shr     al, cl
        and     al, 03h                 ; bits 5:4 -> 0..3
        call    setup_put_vmode
        mov     si, offset s_crlf
        call    con_puts
        ret

;----------------------------------------------------------------
; setup_put_vmode: print the primary-display label for code AL (0-3).
;----------------------------------------------------------------
setup_put_vmode:
        push    bx
        and     al, 03h
        xor     ah, ah
        mov     bx, ax
        shl     bx, 1
        mov     si, word ptr cs:vmode_names[bx]
        call    con_puts
        pop     bx
        ret

;----------------------------------------------------------------
; setup_get_hd0type: return drive 0's fixed-disk type in AL. The CMOS
; 12h high nibble holds types 0-14; Fh means the real type is in the
; extended byte at 19h (how types >= 15, like the user type 47, fit).
;----------------------------------------------------------------
setup_get_hd0type:
        mov     al, 12h
        call    cmos_in
        mov     cl, 4
        shr     al, cl                  ; high nibble
        cmp     al, 0Fh
        jne     ght_done
        mov     al, 19h
        call    cmos_in                 ; extended type byte
ght_done:
        ret

;----------------------------------------------------------------
; setup_put_floptype: print the diskette capacity label for the type
; code in AL (0-5); anything else prints as "None".
;----------------------------------------------------------------
setup_put_floptype:
        push    bx
        cmp     al, 5
        jbe     spf_ok
        xor     al, al
spf_ok:
        xor     ah, ah
        mov     bx, ax
        shl     bx, 1                   ; word table index
        mov     si, word ptr cs:flop_names[bx]
        call    con_puts
        pop     bx
        ret

;----------------------------------------------------------------
; setup_cmos_cksum: recompute the CMOS configuration checksum (sum of
; registers 10h-2Dh) and store it at 2Eh/2Fh, as the emulator does.
;----------------------------------------------------------------
setup_cmos_cksum:
        push    cx
        push    dx
        call    calc_cmos_cksum         ; DX = sum of 10h..2Dh
        mov     ah, dh                  ; high byte -> 2Eh
        mov     al, 2Eh
        call    cmos_out
        mov     ah, dl                  ; low byte -> 2Fh
        mov     al, 2Fh
        call    cmos_out
        pop     dx
        pop     cx
        ret

;----------------------------------------------------------------
; calc_cmos_cksum: sum CMOS registers 10h-2Dh into DX. Preserves the
; other registers (AX is scratch and restored).
;----------------------------------------------------------------
calc_cmos_cksum:
        push    ax
        push    cx
        xor     dx, dx
        mov     cl, 10h
ccks_loop:
        mov     al, cl
        call    cmos_in                 ; AL = CMOS[cl]
        xor     ah, ah
        add     dx, ax
        inc     cl
        cmp     cl, 2Eh                 ; through 2Dh inclusive
        jb      ccks_loop
        pop     cx
        pop     ax
        ret

;----------------------------------------------------------------
; setup_set_floppy: set drive A's diskette type (CMOS 10h high nibble)
; from a digit, keeping drive B, then fix the configuration checksum.
;----------------------------------------------------------------
setup_set_floppy:
        mov     si, offset s_askf
        call    con_puts
        call    con_getc
        call    con_putc                ; echo
        and     al, 0Fh
        cmp     al, 5
        jbe     ssf_ok
        xor     al, al                  ; out of range: None
ssf_ok:
        mov     cl, 4
        shl     al, cl                  ; into the high nibble
        mov     bl, al
        mov     al, 10h
        call    cmos_in
        and     al, 0Fh                 ; keep drive B's nibble
        or      al, bl
        mov     ah, al
        mov     al, 10h
        call    cmos_out                ; write the diskette type byte
        call    setup_cmos_cksum        ; the type is inside the checksum range
        mov     si, offset s_crlf
        call    con_puts
        ret

;----------------------------------------------------------------
; setup_set_hd0: set drive 0's fixed-disk type (0-99) from the
; console. Types below 15 go in the CMOS 12h high nibble with the
; extended byte cleared; 15 and up set the nibble to Fh and store the
; type in 19h. The checksum is recomputed afterward.
;----------------------------------------------------------------
setup_set_hd0:
        mov     si, offset s_askhd
        call    con_puts
        call    read_dec2               ; AL = type 0-99
        mov     bl, al                  ; requested type
        mov     bh, bl                  ; nibble value (types 0-14)
        xor     dl, dl                  ; extended byte (0)
        cmp     bl, 0Fh
        jb      shd_store
        mov     bh, 0Fh                 ; type >= 15: nibble Fh
        mov     dl, bl                  ; extended byte = type
shd_store:
        mov     al, 12h
        call    cmos_in
        and     al, 0Fh                 ; keep drive 1's nibble
        mov     ch, bh
        mov     cl, 4
        shl     ch, cl                  ; type into the high nibble
        or      al, ch
        mov     ah, al
        mov     al, 12h
        call    cmos_out
        mov     ah, dl                  ; extended type byte
        mov     al, 19h
        call    cmos_out
        ; a user-defined type (47) carries its own geometry
        cmp     bl, 47
        jne     shd_cksum
        call    setup_set_geom
shd_cksum:
        call    setup_cmos_cksum
        mov     si, offset s_crlf
        call    con_puts
        ret

;----------------------------------------------------------------
; setup_set_video: set the primary-display code (0-3) in CMOS 14h
; bits 5:4, keeping the other equipment bits, then fix the checksum.
;----------------------------------------------------------------
setup_set_video:
        mov     si, offset s_askv
        call    con_puts
        call    con_getc
        call    con_putc                ; echo
        and     al, 03h                 ; 0..3
        mov     cl, 4
        shl     al, cl                  ; into bits 5:4
        mov     bl, al
        mov     al, 14h
        call    cmos_in
        and     al, 0CFh                ; clear bits 5:4
        or      al, bl
        mov     ah, al
        mov     al, 14h
        call    cmos_out
        call    setup_cmos_cksum
        mov     si, offset s_crlf
        call    con_puts
        ret

;----------------------------------------------------------------
; setup_set_date: prompt for MMDDYY and write the RTC date registers
; (month 08h, day 07h, year 09h) with the update bit held, then read
; them back to confirm (as with the time, the emulator otherwise
; slaves the RTC to the host). The date registers are outside the
; checksum range.
;----------------------------------------------------------------
setup_set_date:
        mov     si, offset s_askd
        call    con_puts
        mov     al, 0Bh
        call    cmos_in
        push    ax
        or      al, 80h
        mov     ah, al
        mov     al, 0Bh
        call    cmos_out
        call    read_bcd2               ; month
        mov     ah, al
        mov     al, 08h
        call    cmos_out
        call    read_bcd2               ; day
        mov     ah, al
        mov     al, 07h
        call    cmos_out
        call    read_bcd2               ; year
        mov     ah, al
        mov     al, 09h
        call    cmos_out
        mov     si, offset s_setto
        call    con_puts
        mov     al, 08h
        call    cmos_in
        call    con_hex8
        mov     al, '/'
        call    con_putc
        mov     al, 07h
        call    cmos_in
        call    con_hex8
        mov     al, '/'
        call    con_putc
        mov     al, 09h
        call    cmos_in
        call    con_hex8
        mov     si, offset s_crlf
        call    con_puts
        pop     ax
        mov     ah, al
        mov     al, 0Bh
        call    cmos_out
        ret

;----------------------------------------------------------------
; read_dec2: read two decimal digits from the console (echoed) and
; return the binary value (0-99) in AL.
;----------------------------------------------------------------
read_dec2:
        push    bx
        push    cx
        call    con_getc
        call    con_putc                ; echo
        and     al, 0Fh                 ; first digit
        mov     cl, 10
        mul     cl                      ; AX = digit * 10
        mov     bl, al
        call    con_getc
        call    con_putc
        and     al, 0Fh                 ; second digit
        add     al, bl
        pop     cx
        pop     bx
        ret

;----------------------------------------------------------------
; read_dec4: read four decimal digits (echoed) and return the binary
; value (0-9999) in AX.
;----------------------------------------------------------------
read_dec4:
        push    bx
        push    cx
        push    dx
        xor     bx, bx                  ; accumulator
        mov     cx, 4
rd4_loop:
        call    con_getc
        call    con_putc
        and     al, 0Fh
        xor     ah, ah                  ; AX = this digit
        push    ax
        mov     ax, bx
        mov     dx, 10
        mul     dx                      ; AX = accumulator * 10
        mov     bx, ax
        pop     ax
        add     bx, ax
        loop    rd4_loop
        mov     ax, bx
        pop     dx
        pop     cx
        pop     bx
        ret

;----------------------------------------------------------------
; setup_set_geom: prompt for the user-defined (type 47) fixed-disk 0
; geometry and store it in the CMOS drive-0 parameter block: cylinders
; 1Bh/1Ch, heads 1Dh, write precomp 1Eh/1Fh, control 20h, landing zone
; 21h/22h, sectors 23h. The checksum is recomputed by the caller.
;----------------------------------------------------------------
setup_set_geom:
        mov     si, offset s_askcyl
        call    con_puts
        call    read_dec4               ; cylinders
        mov     bx, ax
        mov     ah, bl
        mov     al, 1Bh
        call    cmos_out                ; cyl low
        mov     ah, bh
        mov     al, 1Ch
        call    cmos_out                ; cyl high
        mov     si, offset s_askhead
        call    con_puts
        call    read_dec2               ; heads
        mov     ah, al
        mov     al, 1Dh
        call    cmos_out
        mov     si, offset s_asksec
        call    con_puts
        call    read_dec2               ; sectors
        mov     ah, al
        mov     al, 23h
        call    cmos_out
        mov     si, offset s_askwpc
        call    con_puts
        call    read_dec4               ; write precompensation
        mov     bx, ax
        mov     ah, bl
        mov     al, 1Eh
        call    cmos_out
        mov     ah, bh
        mov     al, 1Fh
        call    cmos_out
        mov     si, offset s_asklz
        call    con_puts
        call    read_dec4               ; landing zone
        mov     bx, ax
        mov     ah, bl
        mov     al, 21h
        call    cmos_out
        mov     ah, bh
        mov     al, 22h
        call    cmos_out
        xor     ah, ah                  ; control byte (0: emulator uses IDENTIFY)
        mov     al, 20h
        call    cmos_out
        ret

;----------------------------------------------------------------
; setup_set_time: prompt for HHMMSS and write the RTC. The update bit
; (status B bit 7) is set while the hour, minute, and second
; registers are written, then restored. The time registers are
; outside the CMOS checksum range, so no checksum fixup is needed.
;----------------------------------------------------------------
setup_set_time:
        mov     si, offset s_askt
        call    con_puts
        mov     al, 0Bh                 ; halt RTC updates during the write
        call    cmos_in
        push    ax                      ; save original status B
        or      al, 80h
        mov     ah, al
        mov     al, 0Bh
        call    cmos_out
        call    read_bcd2               ; hours
        mov     ah, al
        mov     al, 04h
        call    cmos_out
        call    read_bcd2               ; minutes
        mov     ah, al
        mov     al, 02h
        call    cmos_out
        call    read_bcd2               ; seconds
        mov     ah, al
        mov     al, 00h
        call    cmos_out
        ; confirm: read the registers back while updates are still halted, so
        ; the written values show (the emulator otherwise slaves the RTC to the
        ; host clock on every read)
        mov     si, offset s_setto
        call    con_puts
        mov     al, 04h
        call    cmos_in
        call    con_hex8
        mov     al, ':'
        call    con_putc
        mov     al, 02h
        call    cmos_in
        call    con_hex8
        mov     al, ':'
        call    con_putc
        mov     al, 00h
        call    cmos_in
        call    con_hex8
        mov     si, offset s_crlf
        call    con_puts
        pop     ax                      ; restore status B (resume updates)
        mov     ah, al
        mov     al, 0Bh
        call    cmos_out
        ret

;----------------------------------------------------------------
; read_bcd2: read two decimal digits from the console (echoed) and
; return the packed BCD byte in AL.
;----------------------------------------------------------------
read_bcd2:
        push    bx
        push    cx
        call    con_getc
        call    con_putc                ; echo
        and     al, 0Fh
        mov     cl, 4
        shl     al, cl
        mov     bl, al                  ; high nibble
        call    con_getc
        call    con_putc
        and     al, 0Fh
        or      al, bl
        pop     cx
        pop     bx
        ret

;================================================================
; init_option_roms: scan C0000h-E0000h for adapter option ROMs and
; run each one's init entry, the way the AT POST brings up a video
; BIOS and other adapters before boot. A ROM starts on a 2 KB
; boundary with the signature 55h AAh, a length in 512-byte blocks at
; offset 2, and a body whose bytes sum to 0 mod 256. A valid ROM's
; init entry at offset 3 is reached with a far call; it may hook
; interrupt vectors (a video ROM takes over INT 10h) and must return
; with RETF. Scanning resumes past the ROM's length, rounded up to
; the next 2 KB window.
;================================================================
init_option_roms:
        push    ax
        push    bx
        push    cx
        push    dx
        push    si
        push    di
        push    bp
        push    ds
        push    es
        mov     bp, 0C000h              ; first option-ROM window
ior_next:
        cmp     bp, 0E000h
        jae     ior_done
        mov     es, bp
        cmp     word ptr es:[0], 0AA55h ; option-ROM signature?
        jne     ior_skip
        mov     dl, byte ptr es:[2]     ; length in 512-byte blocks
        test    dl, dl
        jz      ior_skip
        ; checksum the DL*512 bytes; a valid ROM sums to 0 mod 256
        xor     bx, bx
        xor     ah, ah
        mov     dh, dl                  ; blocks remaining
ior_ck_blk:
        mov     cx, 512
ior_ck_byte:
        mov     al, byte ptr es:[bx]
        add     ah, al
        inc     bx
        loop    ior_ck_byte
        dec     dh
        jnz     ior_ck_blk
        test    ah, ah
        jnz     ior_skip                ; bad checksum: not a usable ROM
        ; advance distance in paragraphs: blocks*32 rounded up to 2 KB
        mov     al, dl
        xor     ah, ah
        mov     cl, 5
        shl     ax, cl                  ; blocks * 32 paragraphs
        add     ax, 007Fh
        and     ax, 0FF80h              ; round up to the 2 KB window
        ; far-call the init entry at ES:0003, parking the scan state and
        ; the return address so the ROM's RETF lands back at ior_ret.
        push    ax                      ; parked advance (paragraphs)
        push    bp                      ; parked current window
        push    cs                      ; ROM return segment
        mov     ax, offset ior_ret
        push    ax                      ; ROM return offset
        push    es                      ; init entry segment
        push    3                       ; init entry offset
        retf                            ; = far call to ES:0003
ior_ret:
        pop     bp                      ; current window
        pop     ax                      ; advance (paragraphs)
        add     bp, ax
        jmp     ior_next
ior_skip:
        add     bp, 0080h               ; next 2 KB window (128 paragraphs)
        jmp     ior_next
ior_done:
        pop     es
        pop     ds
        pop     bp
        pop     di
        pop     si
        pop     dx
        pop     cx
        pop     bx
        pop     ax
        ret

;----------------------------------------------------------------
; kbc_wait_in: spin until the 8042 input buffer is empty (64h bit 1).
;----------------------------------------------------------------
kbc_wait_in:
        push    ax
kwi_spin:
        in      al, KBC_CMD
        test    al, 02h
        jnz     kwi_spin
        pop     ax
        ret

;================================================================
; init_ivt: fill all 256 real-mode vectors with the default IRET
; handler, then install the hardware handlers this phase provides.
; Vectors live at 0000:0000.
;================================================================
init_ivt:
        push    ds
        xor     ax, ax
        mov     es, ax                  ; ES = 0000 (IVT)
        xor     di, di
        mov     cx, 256
        mov     dx, ROM_SEG
iv_fill:
        mov     ax, offset int_ignore
        stosw                           ; offset
        mov     ax, dx
        stosw                           ; segment = F000
        loop    iv_fill

        ; install specific handlers (vector n at 0:n*4)
        mov     bx, 08h*4               ; INT 08h: system timer
        mov     word ptr es:[bx], offset int08_timer
        mov     word ptr es:[bx+2], ROM_SEG
        mov     bx, 09h*4               ; INT 09h: keyboard
        mov     word ptr es:[bx], offset int09_kbd
        mov     word ptr es:[bx+2], ROM_SEG
        mov     bx, 0Eh*4               ; INT 0Eh: diskette IRQ6
        mov     word ptr es:[bx], offset int0E_disk
        mov     word ptr es:[bx+2], ROM_SEG
        mov     bx, 10h*4               ; INT 10h: video
        mov     word ptr es:[bx], offset int10_video
        mov     word ptr es:[bx+2], ROM_SEG
        mov     bx, 11h*4               ; INT 11h: equipment
        mov     word ptr es:[bx], offset int11_equip
        mov     word ptr es:[bx+2], ROM_SEG
        mov     bx, 12h*4               ; INT 12h: memory size
        mov     word ptr es:[bx], offset int12_memsize
        mov     word ptr es:[bx+2], ROM_SEG
        mov     bx, 13h*4               ; INT 13h: disk
        mov     word ptr es:[bx], offset int13_disk
        mov     word ptr es:[bx+2], ROM_SEG
        mov     bx, 14h*4               ; INT 14h: serial
        mov     word ptr es:[bx], offset int14_serial
        mov     word ptr es:[bx+2], ROM_SEG
        mov     bx, 15h*4               ; INT 15h: system services
        mov     word ptr es:[bx], offset int15_sys
        mov     word ptr es:[bx+2], ROM_SEG
        mov     bx, 17h*4               ; INT 17h: printer
        mov     word ptr es:[bx], offset int17_printer
        mov     word ptr es:[bx+2], ROM_SEG
        mov     bx, 16h*4               ; INT 16h: keyboard
        mov     word ptr es:[bx], offset int16_kbd
        mov     word ptr es:[bx+2], ROM_SEG
        mov     bx, 19h*4               ; INT 19h: bootstrap
        mov     word ptr es:[bx], offset int19_boot
        mov     word ptr es:[bx+2], ROM_SEG
        mov     bx, 1Ah*4               ; INT 1Ah: time of day
        mov     word ptr es:[bx], offset int1A_time
        mov     word ptr es:[bx+2], ROM_SEG
        mov     bx, 70h*4               ; INT 70h: real-time clock (IRQ8)
        mov     word ptr es:[bx], offset int70_rtc
        mov     word ptr es:[bx+2], ROM_SEG
        ; INT 1Fh is a data pointer to the user 8x8 graphics font (CP437
        ; 128-255), not a callable handler. The ROM carries only 00h-7Fh,
        ; so leave this null until DOS GRAFTABL fills it, the AT default.
        mov     bx, 1Fh*4
        xor     ax, ax
        mov     word ptr es:[bx], ax
        mov     word ptr es:[bx+2], ax
        pop     ds
        ret

;================================================================
; init_bda: build the BIOS data area at 0040:0000 from CMOS.
;================================================================
init_bda:
        push    ds
        mov     ax, BDA_SEG
        mov     ds, ax

        ; 40:10 equipment word: low byte from CMOS, high byte 0 for now
        mov     al, CMOS_EQUIP
        call    cmos_in
        mov     ah, 0
        mov     word ptr ds:[10h], ax

        ; reflect the live math-coprocessor detection into equipment bit 1
        call    detect_287
        test    al, al
        jz      bda_no287
        or      byte ptr ds:[10h], 02h  ; 80287 present
        jmp     bda_287done
bda_no287:
        and     byte ptr ds:[10h], 0FDh ; no coprocessor
bda_287done:

        ; 40:13 base memory size in KB from CMOS 15h/16h
        mov     al, CMOS_BASE_LO
        call    cmos_in
        mov     bl, al
        mov     al, CMOS_BASE_HI
        call    cmos_in
        mov     bh, al
        mov     word ptr ds:[13h], bx

        ; 40:6C timer tick count = 0, 40:70 midnight flag = 0
        xor     ax, ax
        mov     word ptr ds:[6Ch], ax
        mov     word ptr ds:[6Eh], ax
        mov     byte ptr ds:[70h], al
        mov     byte ptr ds:[0A0h], al  ; RTC periodic-wait flag off
        mov     byte ptr ds:[0A1h], al  ; E1 (Pause) sequence state idle

        ; serial and parallel port base addresses
        mov     word ptr ds:[00h], 03F8h ; COM1
        mov     word ptr ds:[02h], 02F8h ; COM2
        mov     word ptr ds:[08h], 0378h ; LPT1

        ; keyboard: empty ring buffer at 40:1E, cleared shift state
        mov     word ptr ds:[1Ah], 1Eh          ; buffer head
        mov     word ptr ds:[1Ch], 1Eh          ; buffer tail
        mov     byte ptr ds:[17h], 0            ; shift flags
        mov     byte ptr ds:[18h], 0            ; left ctrl/alt (extended) flags
        mov     byte ptr ds:[96h], 10h          ; kbd mode: 101/102-key installed

        ; video defaults: mode 7 (mono text), 80 columns, mono CRTC base
        mov     byte ptr ds:[49h], 07h          ; current video mode
        mov     word ptr ds:[4Ah], 80           ; columns
        mov     word ptr ds:[50h], 0            ; page-0 cursor at 0,0
        mov     byte ptr ds:[62h], 0            ; active page
        mov     word ptr ds:[63h], 03B4h        ; CRTC I/O base

        pop     ds
        ret

;================================================================
; detect_287: probe for an 80287 math coprocessor. Preset a scratch
; word to a sentinel, run FNINIT then FNSTCW, and see whether the
; coprocessor wrote back a control word. With no coprocessor the ESC
; instructions have no effect and the sentinel survives. Returns AL=1
; when present, AL=0 when absent. The FPU opcodes are emitted as bytes
; so the .286p source needs no coprocessor directive.
;================================================================
detect_287:
        push    bp
        mov     bp, sp
        sub     sp, 2
        mov     word ptr [bp-2], 0A5A5h ; sentinel (not a valid control word)
        db      0DBh, 0E3h              ; FNINIT
        db      0D9h, 07Eh, 0FEh        ; FNSTCW [bp-2]
        mov     ax, word ptr [bp-2]
        mov     sp, bp
        pop     bp
        cmp     ax, 0A5A5h              ; unchanged -> no coprocessor wrote it
        je      d287_absent
        mov     al, 1
        ret
d287_absent:
        xor     al, al
        ret

;================================================================
; cmos_in: read CMOS register AL, returning the value in AL.
;================================================================
cmos_in:
        out     CMOS_INDEX, al
        in      al, CMOS_DATA
        ret

;================================================================
; cmos_out: write AH to CMOS register AL. Preserves AX.
;================================================================
cmos_out:
        out     CMOS_INDEX, al
        xchg    al, ah
        out     CMOS_DATA, al
        xchg    al, ah
        ret

;================================================================
; Interrupt handlers
;================================================================

; INT 08h: system timer. Advance the tick count at 40:6C, roll it over
; at midnight, chain INT 1Ch, and send EOI.
int08_timer:
        push    ds
        push    ax
        mov     ax, BDA_SEG
        mov     ds, ax
        add     word ptr ds:[6Ch], 1
        adc     word ptr ds:[6Eh], 0
        ; midnight: 1573040 ticks = 0x0018_00B0
        cmp     word ptr ds:[6Eh], 018h
        jb      t_done
        cmp     word ptr ds:[6Ch], 0B0h
        jb      t_done
        xor     ax, ax
        mov     word ptr ds:[6Ch], ax
        mov     word ptr ds:[6Eh], ax
        mov     byte ptr ds:[70h], 1    ; set the midnight flag
t_done:
        int     1Ch                     ; user timer-tick hook
        mov     al, EOI
        out     PIC1_CMD, al
        pop     ax
        pop     ds
        iret

; INT 70h: real-time clock (IRQ8). Read register C to acknowledge the
; MC146818 and clear its interrupt flags. When a POST interrupt wait is
; active (40:A0 set) a periodic or update-ended tick advances the counter
; at 40:9C. Send EOI to both the slave and the master (cascade on IRQ2),
; then return.
int70_rtc:
        push    ds
        push    ax
        mov     ax, BDA_SEG
        mov     ds, ax
        mov     al, 0Ch                 ; register C: reading clears PF/UF/AF
        call    cmos_in
        test    al, 50h                 ; periodic (bit6) or update (bit4) flag?
        jz      i70_eoi
        cmp     byte ptr ds:[0A0h], 0   ; a POST interrupt wait active?
        je      i70_eoi
        inc     word ptr ds:[9Ch]       ; count the serviced RTC tick
i70_eoi:
        mov     al, EOI
        out     PIC2_CMD, al            ; EOI to the slave
        out     PIC1_CMD, al            ; EOI to the master (cascade)
        pop     ax
        pop     ds
        iret

; INT 09h: keyboard (IRQ1). Read the set-1 scan code, track the shift
; and lock state, translate make codes to ASCII, and enqueue them in
; the BDA ring buffer. Modifier keys update 40:17 instead of enqueuing.
int09_kbd:
        push    ax
        push    bx
        push    si
        push    ds
        mov     ax, BDA_SEG
        mov     ds, ax
        in      al, KBC_DATA            ; set-1 scan code
        ; The Pause key is the only E1-prefixed key: its make is E1 1D 45 and
        ; its break is E1 9D C5. A small state machine in 40:A1 swallows the
        ; whole sequence so the 1D/45 (which alias to left-Ctrl and Num Lock)
        ; are not mistaken for real keys. Pause carries no ASCII and is not
        ; enqueued; the screen-pause wait that a real BIOS performs is omitted
        ; (it is a busy wait of little value and no software depends on it).
        cmp     byte ptr ds:[0A1h], 0   ; mid-E1-sequence?
        jne     k9_e1_active
        cmp     al, 0E1h                ; Pause prefix?
        jne     k9_not_e1
        mov     byte ptr ds:[0A1h], 1   ; saw E1
        jmp     k9_eoi
k9_not_e1:
        cmp     al, 0E0h                ; extended-key prefix?
        jne     k9_notpfx
        or      byte ptr ds:[96h], 02h  ; remember: the next code is extended
        jmp     k9_eoi
k9_e1_active:
        mov     bl, byte ptr ds:[0A1h]  ; sequence position
        mov     byte ptr ds:[0A1h], 0   ; default: sequence ends here
        cmp     bl, 1                   ; state 1: expect 1D (make) or 9D (break)
        jne     k9_eoi                  ; state 2/other: last tail byte, consumed
        cmp     al, 1Dh
        je      k9_e1_more              ; make tail: wait for 45
        cmp     al, 9Dh
        je      k9_e1_more              ; break tail: wait for C5
        jmp     k9_eoi                  ; malformed: abort the sequence
k9_e1_more:
        mov     byte ptr ds:[0A1h], 2   ; one more tail byte to swallow
        jmp     k9_eoi
k9_notpfx:
        mov     bl, al                  ; keep the raw code
        test    byte ptr ds:[96h], 02h  ; did an E0 just precede this code?
        jz      k9_normal
        and     byte ptr ds:[96h], 0FDh ; consume the E0 flag
        jmp     k9_ext

; --- normal (non-extended) make/break codes -----------------------
k9_normal:
        test    al, 80h                 ; break (key release)?
        jnz     k9_break

        ; make codes: modifiers first
        cmp     al, 2Ah                 ; left shift
        je      k9_shift_on
        cmp     al, 36h                 ; right shift
        je      k9_shift_on
        cmp     al, 1Dh                 ; left ctrl
        je      k9_lctrl_on
        cmp     al, 38h                 ; left alt
        je      k9_lalt_on
        cmp     al, 3Ah                 ; caps lock (toggle)
        je      k9_caps
        cmp     al, 45h                 ; num lock (toggle)
        je      k9_num
        cmp     al, 46h                 ; scroll lock (toggle)
        je      k9_scroll
        cmp     al, 47h                 ; numeric keypad (47h-53h)?
        jb      k9_printable
        cmp     al, 53h
        jbe     k9_keypad

; printable key: look up ASCII and enqueue. Entered from the normal
; path, and from the extended path for gray keys that carry ASCII.
k9_printable:
        cmp     al, 58h                 ; beyond our table?
        ja      k9_eoi
        xor     bh, bh
        mov     si, bx                  ; SI = scan code index
        mov     ah, byte ptr ds:[17h]   ; shift flags
        test    ah, 03h                 ; either shift down?
        jnz     k9_upper
        mov     al, byte ptr cs:key_lower[si]
        jmp     k9_haveascii
k9_upper:
        mov     al, byte ptr cs:key_upper[si]
k9_haveascii:
        test    al, al                  ; no ASCII (function/keypad)?
        jz      k9_store_scan
        test    byte ptr ds:[17h], 40h  ; caps lock on?
        jz      k9_store
        mov     ah, al                  ; flip case for letters only
        and     ah, 0DFh
        cmp     ah, 'A'
        jb      k9_store
        cmp     ah, 'Z'
        ja      k9_store
        xor     al, 20h
k9_store:
        mov     ah, bl                  ; AH = scan code, AL = ASCII
        call    kbd_enqueue
        jmp     k9_eoi

; Function keys (F1-F10) and the keypad/navigation keys carry no ASCII;
; the BIOS still enqueues them so software can read AH = scan code with
; AL = 0 through INT 16h. (The caller detects AL = 0 and dispatches on AH.)
k9_store_scan:
        mov     ah, bl                  ; AH = scan code
        xor     al, al                  ; AL = 0 (non-ASCII key)
        call    kbd_enqueue
        jmp     k9_eoi

k9_shift_on:
        or      byte ptr ds:[17h], 02h
        jmp     k9_eoi
k9_lctrl_on:
        or      byte ptr ds:[18h], 01h  ; left ctrl down
        or      byte ptr ds:[17h], 04h  ; ctrl (either side) down
        jmp     k9_eoi
k9_lalt_on:
        or      byte ptr ds:[18h], 02h  ; left alt down
        or      byte ptr ds:[17h], 08h  ; alt (either side) down
        jmp     k9_eoi
; Lock keys (Caps, Num, Scroll) toggle their state bit in 40:17 once per
; press. The matching "pressed" bit in 40:18 guards against typematic
; repeat flipping the state while the key is held down.
k9_caps:
        mov     bh, 40h                 ; 40:17 active mask
        mov     bl, 40h                 ; 40:18 held mask
        jmp     k9_lock
k9_num:
        mov     bh, 20h
        mov     bl, 20h
        jmp     k9_lock
k9_scroll:
        mov     bh, 10h
        mov     bl, 10h
k9_lock:
        test    byte ptr ds:[18h], bl   ; already held? (typematic repeat)
        jnz     k9_eoi
        or      byte ptr ds:[18h], bl   ; mark held
        xor     byte ptr ds:[17h], bh   ; toggle the lock state
        jmp     k9_eoi

; Numeric keypad keys (non-extended 47h-53h). Gray minus (4Ah) and gray
; plus (4Eh) always produce their symbol. The digit/navigation keys
; produce the ASCII digit when Num Lock is active, with Shift reversing
; that choice; otherwise they fall through as navigation keys that carry
; the scan code with AL = 0 (the existing k9_store_scan path).
k9_keypad:
        cmp     al, 4Ah                 ; gray minus: always '-'
        je      k9_kp_char
        cmp     al, 4Eh                 ; gray plus: always '+'
        je      k9_kp_char
        mov     ah, byte ptr ds:[17h]   ; shift/lock flags
        test    ah, 20h                 ; Num Lock active?
        jz      k9_kp_numoff
        test    ah, 03h                 ; shift reverses to navigation
        jnz     k9_store_scan
        jmp     k9_kp_char
k9_kp_numoff:
        test    ah, 03h                 ; shift reverses to a digit
        jz      k9_store_scan
k9_kp_char:
        mov     ah, bl                  ; AH = scan code
        sub     bl, 47h                 ; index into the keypad table
        xor     bh, bh
        mov     si, bx
        mov     al, byte ptr cs:kp_chars[si]
        call    kbd_enqueue
        jmp     k9_eoi

k9_break:
        and     al, 7Fh                 ; make code of the released key
        cmp     al, 2Ah
        je      k9_shift_off
        cmp     al, 36h
        je      k9_shift_off
        cmp     al, 1Dh
        je      k9_lctrl_off
        cmp     al, 38h
        je      k9_lalt_off
        cmp     al, 3Ah                 ; caps lock released
        je      k9_caps_up
        cmp     al, 45h                 ; num lock released
        je      k9_num_up
        cmp     al, 46h                 ; scroll lock released
        je      k9_scroll_up
        jmp     k9_eoi
k9_caps_up:
        and     byte ptr ds:[18h], 0BFh ; clear caps held
        jmp     k9_eoi
k9_num_up:
        and     byte ptr ds:[18h], 0DFh ; clear num held
        jmp     k9_eoi
k9_scroll_up:
        and     byte ptr ds:[18h], 0EFh ; clear scroll held
        jmp     k9_eoi
k9_shift_off:
        and     byte ptr ds:[17h], 0FDh
        jmp     k9_eoi
k9_lctrl_off:
        and     byte ptr ds:[18h], 0FEh ; left ctrl up
        test    byte ptr ds:[96h], 04h  ; right ctrl still down?
        jnz     k9_eoi
        and     byte ptr ds:[17h], 0FBh ; neither ctrl down now
        jmp     k9_eoi
k9_lalt_off:
        and     byte ptr ds:[18h], 0FDh ; left alt up
        test    byte ptr ds:[96h], 08h  ; right alt still down?
        jnz     k9_eoi
        and     byte ptr ds:[17h], 0F7h
        jmp     k9_eoi

; --- extended (E0-prefixed) make/break codes ----------------------
; The gray cursor pad and the right-hand Ctrl/Alt arrive as E0 then a
; set-1 code. Right Ctrl and right Alt are tracked in 40:96 bits 2 and
; 3 (distinct from the left keys in 40:18) while also driving the
; combined Ctrl/Alt bits in 40:17. The remaining gray keys are stored
; in the enhanced-keyboard form: gray Enter as E0:0D, gray / as E0:2F,
; and every gray cursor/editing key as scan:E0. The enhanced INT 16h
; read (AH=10h) returns that form verbatim, while the standard read
; (AH=00h) folds it back to the keypad-equivalent code the way the
; 101-key AT BIOS does.
k9_ext:
        test    al, 80h                 ; extended break?
        jnz     k9_ext_break
        cmp     al, 1Dh                 ; E0 1D = right ctrl
        je      k9_rctrl_on
        cmp     al, 38h                 ; E0 38 = right alt
        je      k9_ralt_on
        cmp     al, 1Ch                 ; E0 1C = gray Enter -> E0:0D
        je      k9_ext_enter
        cmp     al, 35h                 ; E0 35 = gray / -> E0:2F
        je      k9_ext_slash
        mov     ah, al                  ; gray nav/edit key: AH = scan code
        mov     al, 0E0h                ; AL = E0 enhanced marker
        call    kbd_enqueue
        jmp     k9_eoi
k9_ext_enter:
        mov     ax, 0E00Dh              ; AH=E0, AL=0Dh (gray keypad Enter)
        call    kbd_enqueue
        jmp     k9_eoi
k9_ext_slash:
        mov     ax, 0E02Fh              ; AH=E0, AL=2Fh (gray keypad /)
        call    kbd_enqueue
        jmp     k9_eoi
k9_rctrl_on:
        or      byte ptr ds:[96h], 04h  ; right ctrl down
        or      byte ptr ds:[17h], 04h  ; ctrl (either side) down
        jmp     k9_eoi
k9_ralt_on:
        or      byte ptr ds:[96h], 08h  ; right alt down
        or      byte ptr ds:[17h], 08h
        jmp     k9_eoi
k9_ext_break:
        and     al, 7Fh
        cmp     al, 1Dh
        je      k9_rctrl_off
        cmp     al, 38h
        je      k9_ralt_off
        jmp     k9_eoi
k9_rctrl_off:
        and     byte ptr ds:[96h], 0FBh ; right ctrl up
        test    byte ptr ds:[18h], 01h  ; left ctrl still down?
        jnz     k9_eoi
        and     byte ptr ds:[17h], 0FBh
        jmp     k9_eoi
k9_ralt_off:
        and     byte ptr ds:[96h], 0F7h ; right alt up
        test    byte ptr ds:[18h], 02h  ; left alt still down?
        jnz     k9_eoi
        and     byte ptr ds:[17h], 0F7h

k9_eoi:
        mov     al, EOI
        out     PIC1_CMD, al
        pop     ds
        pop     si
        pop     bx
        pop     ax
        iret

;----------------------------------------------------------------
; kbd_enqueue: store AX (AH=scan, AL=ASCII) in the ring buffer unless
; it is full. DS = BDA on entry.
;----------------------------------------------------------------
kbd_enqueue:
        push    bx
        push    si
        mov     si, word ptr ds:[1Ch]   ; tail
        mov     bx, si
        add     bx, 2                   ; next tail
        cmp     bx, 3Eh                 ; past the buffer end?
        jb      ke_nowrap
        mov     bx, 1Eh                 ; wrap to the start
ke_nowrap:
        cmp     bx, word ptr ds:[1Ah]   ; would collide with head? (full)
        je      ke_full
        mov     word ptr ds:[si], ax    ; store the key
        mov     word ptr ds:[1Ch], bx   ; advance the tail
ke_full:
        pop     si
        pop     bx
        ret

; Default handler for every other vector.
int_ignore:
        iret

;================================================================
; INT 10h video services (text mode, page 0). Implements the calls
; the boot path and DOS text output use: set mode, cursor shape, set
; and get cursor, scroll up, write char/attr, teletype, get mode.
;================================================================
int10_video:
        cmp     ah, 0Eh
        je      i10_tty
        cmp     ah, 02h
        je      i10_setcur
        cmp     ah, 03h
        je      i10_getcur
        cmp     ah, 09h
        je      i10_wrcell
        cmp     ah, 0Ah
        je      i10_wrcell
        cmp     ah, 06h
        je      i10_scroll
        cmp     ah, 0Fh
        je      i10_getmode
        cmp     ah, 00h
        je      i10_setmode
        cmp     ah, 01h
        je      i10_setcshape
        cmp     ah, 11h
        je      i10_charinfo
        iret

;---- AH=11h AL=30h get font information: ES:BP = font, CX = points,
; DL = rows-1. BH selects which pointer. We carry the ROM 8x8 font for
; CP437 00h-7Fh at F000:FA6E; the user 8x8 (128-255) comes from INT 1Fh
; (null until DOS GRAFTABL loads it). Other AL subfunctions (font load)
; are ignored. When an EGA/VGA option ROM is present it hooks INT 10h
; and answers AH=11h itself; this path serves the CGA/MDA machine. ----
i10_charinfo:
        cmp     al, 30h                 ; AL=30h = get font information
        jne     i10_ci_ret
        cmp     bh, 00h                 ; INT 1Fh pointer (user 8x8, 128-255)
        je      i10_ci_int1f
        ; BH=02h..07h ROM fonts: we only carry the 8x8 ROM set, so every
        ; ROM request returns F000:FA6E.
        push    cs
        pop     es
        mov     bp, offset font8x8_rom
        jmp     i10_ci_common
i10_ci_int1f:
        push    ds
        xor     ax, ax
        mov     ds, ax
        les     bp, dword ptr ds:[7Ch]  ; ES:BP = INT 1Fh vector (font ptr)
        pop     ds
i10_ci_common:
        mov     cx, 8                   ; bytes per character (scan lines)
        mov     dl, 24                  ; CRT rows - 1 (25-row text)
i10_ci_ret:
        iret

;---- AH=0Eh teletype: AL = char ----
i10_tty:
        push    ax
        push    bx
        push    cx
        push    dx
        push    di
        push    es
        push    ds
        mov     bl, al                  ; save char
        mov     ax, BDA_SEG
        mov     ds, ax
        mov     dx, word ptr ds:[50h]   ; DL=col, DH=row (page 0)
        cmp     bl, 0Dh
        je      tty_cr
        cmp     bl, 0Ah
        je      tty_lf
        cmp     bl, 08h
        je      tty_bs
        cmp     bl, 07h
        je      tty_store
        call    get_vseg
        mov     es, ax
        mov     al, dh                  ; offset = (row*cols + col) * 2
        mul     byte ptr ds:[4Ah]
        mov     cl, dl
        xor     ch, ch
        add     ax, cx
        shl     ax, 1
        mov     di, ax
        mov     al, bl
        mov     ah, 07h
        mov     es:[di], ax
        inc     dl                      ; advance column
        cmp     dl, byte ptr ds:[4Ah]
        jb      tty_store
        mov     dl, 0
        inc     dh
        jmp     tty_scroll
tty_cr:
        mov     dl, 0
        jmp     tty_store
tty_lf:
        inc     dh
        jmp     tty_scroll
tty_bs:
        cmp     dl, 0
        je      tty_store
        dec     dl
        jmp     tty_store
tty_scroll:
        cmp     dh, 25
        jb      tty_store
        call    scroll_up_one
        mov     dh, 24
tty_store:
        mov     word ptr ds:[50h], dx
        call    set_hw_cursor
        pop     ds
        pop     es
        pop     di
        pop     dx
        pop     cx
        pop     bx
        pop     ax
        iret

;---- AH=02h set cursor position: DH=row, DL=col ----
i10_setcur:
        push    ds
        push    ax
        mov     ax, BDA_SEG
        mov     ds, ax
        mov     word ptr ds:[50h], dx
        call    set_hw_cursor
        pop     ax
        pop     ds
        iret

;---- AH=03h get cursor position: return DX=row/col, CX=shape ----
i10_getcur:
        push    ds
        mov     ax, BDA_SEG
        mov     ds, ax
        mov     dx, word ptr ds:[50h]
        mov     cx, word ptr ds:[60h]
        pop     ds
        iret

;---- AH=09h/0Ah write char (+attr) at cursor, CX times, no advance ----
i10_wrcell:
        push    ax
        push    bx
        push    cx
        push    dx
        push    di
        push    es
        push    ds
        mov     bl, al                  ; save char
        mov     ax, BDA_SEG
        mov     ds, ax
        mov     dx, word ptr ds:[50h]   ; DH=row, DL=col
        call    get_vseg
        mov     es, ax
        mov     al, dh                  ; offset = (row*cols + col) * 2
        mul     byte ptr ds:[4Ah]
        mov     dh, 0                   ; DX = col
        add     ax, dx
        shl     ax, 1
        mov     di, ax
        mov     al, bl                  ; char
        mov     ah, 07h                 ; attribute (fixed for mono)
        jcxz    wc_done                 ; CX is the caller's repeat count
wc_loop:
        mov     es:[di], ax
        add     di, 2
        loop    wc_loop
wc_done:
        pop     ds
        pop     es
        pop     di
        pop     dx
        pop     cx
        pop     bx
        pop     ax
        iret

;---- AH=06h scroll up: AL=lines (0 = clear window) ----
; Minimal: clear the whole screen and home nothing (window args ignored).
i10_scroll:
        push    ax
        call    scroll_clear
        pop     ax
        iret

;---- AH=0Fh get video mode: AL=mode, AH=cols, BH=page ----
i10_getmode:
        push    ds
        mov     ax, BDA_SEG
        mov     ds, ax
        mov     ah, byte ptr ds:[4Ah]
        mov     bh, byte ptr ds:[62h]
        mov     al, byte ptr ds:[49h]
        pop     ds
        iret

;---- AH=00h set mode: AL=mode. Store it and clear the screen. ----
i10_setmode:
        push    ds
        push    ax
        mov     bx, BDA_SEG
        mov     ds, bx
        mov     byte ptr ds:[49h], al
        call    scroll_clear
        xor     dx, dx                  ; home the cursor
        mov     word ptr ds:[50h], dx
        call    set_hw_cursor
        pop     ax
        pop     ds
        iret

;---- AH=01h set cursor shape: CH=start line, CL=end line ----
i10_setcshape:
        push    ds
        push    ax
        push    dx
        mov     ax, BDA_SEG
        mov     ds, ax
        mov     word ptr ds:[60h], cx   ; remember the shape
        mov     dx, word ptr ds:[63h]   ; CRTC index port
        mov     al, 0Ah
        out     dx, al
        inc     dx
        mov     al, ch
        out     dx, al
        dec     dx
        mov     al, 0Bh
        out     dx, al
        inc     dx
        mov     al, cl
        out     dx, al
        pop     dx
        pop     ax
        pop     ds
        iret

;----------------------------------------------------------------
; get_vseg: AX = the text regen segment from the CRTC base (40:63).
;----------------------------------------------------------------
get_vseg:
        push    ds
        push    bx
        mov     ax, BDA_SEG
        mov     ds, ax
        mov     bx, word ptr ds:[63h]
        mov     ax, 0B800h
        cmp     bx, 03B4h
        jne     gv_done
        mov     ax, VID_MONO
gv_done:
        pop     bx
        pop     ds
        ret

;----------------------------------------------------------------
; set_hw_cursor: program the 6845 cursor from DH=row, DL=col.
;----------------------------------------------------------------
set_hw_cursor:
        push    ax
        push    bx
        push    cx
        push    dx
        push    ds
        mov     ax, BDA_SEG
        mov     ds, ax
        mov     al, dh
        mul     byte ptr ds:[4Ah]       ; AX = row * cols
        mov     bl, dl
        xor     bh, bh
        add     ax, bx                  ; AX = row*cols + col
        mov     cx, ax
        mov     dx, word ptr ds:[63h]   ; CRTC index port
        mov     al, 0Eh
        out     dx, al
        inc     dx
        mov     al, ch
        out     dx, al
        dec     dx
        mov     al, 0Fh
        out     dx, al
        inc     dx
        mov     al, cl
        out     dx, al
        pop     ds
        pop     dx
        pop     cx
        pop     bx
        pop     ax
        ret

;----------------------------------------------------------------
; scroll_up_one: scroll the 80x25 text screen up one line and blank
; the bottom line.
;----------------------------------------------------------------
scroll_up_one:
        push    ax
        push    cx
        push    si
        push    di
        push    ds
        push    es
        call    get_vseg
        mov     ds, ax
        mov     es, ax
        mov     si, 160                 ; line 1
        xor     di, di                  ; line 0
        mov     cx, 24*80
        rep     movsw
        mov     cx, 80                  ; blank the last line
        mov     ax, 0720h
        rep     stosw
        pop     es
        pop     ds
        pop     di
        pop     si
        pop     cx
        pop     ax
        ret

;----------------------------------------------------------------
; scroll_clear: blank the whole 80x25 screen.
;----------------------------------------------------------------
scroll_clear:
        push    ax
        push    cx
        push    di
        push    es
        call    get_vseg
        mov     es, ax
        xor     di, di
        mov     cx, 25*80
        mov     ax, 0720h
        rep     stosw
        pop     es
        pop     di
        pop     cx
        pop     ax
        ret

;================================================================
; INT 11h: equipment list -> AX from BDA 40:10.
;================================================================
int11_equip:
        push    ds
        mov     ax, BDA_SEG
        mov     ds, ax
        mov     ax, word ptr ds:[10h]
        pop     ds
        iret

;================================================================
; INT 12h: base memory size in KB -> AX from BDA 40:13.
;================================================================
int12_memsize:
        push    ds
        mov     ax, BDA_SEG
        mov     ds, ax
        mov     ax, word ptr ds:[13h]
        pop     ds
        iret

;================================================================
; INT 14h: serial port services through the 8250/16450 at the base in
; the BDA (DX selects the port). AH=00 init, 01 send, 02 receive, 03
; status. Returns the line status in AH (and modem status in AL for
; init/status).
;================================================================
int14_serial:
        push    ds
        push    si
        push    bx
        mov     si, dx
        shl     si, 1
        mov     bx, BDA_SEG
        mov     ds, bx
        mov     dx, word ptr ds:[si]    ; UART base for this port
        test    dx, dx
        jz      i14_noport
        cmp     ah, 00h
        je      i14_init
        cmp     ah, 01h
        je      i14_send
        cmp     ah, 02h
        je      i14_recv
        cmp     ah, 03h
        je      i14_status
i14_noport:
        xor     ax, ax
        jmp     i14_done
i14_init:
        ; program 9600-N-8-1 regardless of AL for simplicity
        push    ax
        add     dx, 3                   ; LCR
        mov     al, 80h                 ; DLAB
        out     dx, al
        sub     dx, 3                   ; divisor low (base+0)
        mov     al, 0Ch                 ; 115200/12 = 9600
        out     dx, al
        inc     dx                      ; divisor high (base+1)
        xor     al, al
        out     dx, al
        add     dx, 2                   ; LCR
        mov     al, 03h                 ; 8N1, DLAB off
        out     dx, al
        pop     ax
        jmp     i14_status
i14_send:
        push    ax
        add     dx, 5                   ; LSR
i14_stx:
        in      al, dx
        test    al, 20h                 ; THR empty?
        jz      i14_stx
        sub     dx, 5                   ; THR
        pop     ax
        out     dx, al
        jmp     i14_status
i14_recv:
        add     dx, 5                   ; LSR
i14_srx:
        in      al, dx
        test    al, 01h                 ; data ready?
        jz      i14_srx
        mov     ah, al                  ; line status
        sub     dx, 5
        in      al, dx                  ; received byte
        jmp     i14_done
i14_status:
        mov     bx, dx
        add     dx, 5                   ; LSR
        in      al, dx
        mov     ah, al                  ; AH = line status
        add     bx, 6
        mov     dx, bx                  ; MSR (base+6)
        in      al, dx                  ; AL = modem status
i14_done:
        pop     bx
        pop     si
        pop     ds
        sti
        retf    2

;================================================================
; INT 17h: parallel printer at the BDA base (DX selects the printer).
; AH=00 print AL, 01 initialise, 02 status. Returns AH = printer
; status (ready and selected).
;================================================================
int17_printer:
        push    ds
        push    si
        push    bx
        mov     si, dx
        shl     si, 1
        mov     bx, BDA_SEG
        mov     ds, bx
        mov     dx, word ptr ds:[si+8]  ; LPT base
        test    dx, dx
        jz      i17_done
        cmp     ah, 00h
        jne     i17_done
        ; write the byte and pulse the strobe
        out     dx, al                  ; data (base+0)
        add     dx, 2                   ; control (base+2)
        in      al, dx
        or      al, 01h                 ; strobe high
        out     dx, al
        and     al, 0FEh                ; strobe low
        out     dx, al
i17_done:
        mov     ah, 90h                 ; selected, not busy, no error
        pop     bx
        pop     si
        pop     ds
        sti
        retf    2

;================================================================
; INT 15h: system services. AH=24h A20 gate, AH=88h extended memory
; size, AH=C0h system configuration. Unsupported functions return
; CF=1 with AH=86h, the AT convention. Returns use RETF 2 after STI so
; the status flag reaches the caller with interrupts left enabled.
;================================================================
int15_sys:
        cmp     ah, 24h
        je      i15_a20
        cmp     ah, 87h
        je      i15_blockmove
        cmp     ah, 89h
        je      i15_pmswitch
        cmp     ah, 88h
        je      i15_extmem
        cmp     ah, 86h
        je      i15_wait
        cmp     ah, 0C0h
        je      i15_config
        jmp     i15_unsup

i15_a20:
        cmp     al, 00h
        je      i15_a20_off
        cmp     al, 01h
        je      i15_a20_on
        cmp     al, 02h
        je      i15_a20_get
        cmp     al, 03h
        je      i15_a20_sup
        jmp     i15_unsup
i15_a20_on:
        push    ax
        call    kbc_wait_in
        mov     al, 0D1h                ; write 8042 output port
        out     KBC_CMD, al
        call    kbc_wait_in
        mov     al, 0DFh                ; reset high, A20 enabled
        out     KBC_DATA, al
        pop     ax
        xor     ah, ah
        jmp     i15_ok
i15_a20_off:
        push    ax
        call    kbc_wait_in
        mov     al, 0D1h
        out     KBC_CMD, al
        call    kbc_wait_in
        mov     al, 0DDh                ; reset high, A20 disabled
        out     KBC_DATA, al
        pop     ax
        xor     ah, ah
        jmp     i15_ok
i15_a20_get:
        call    kbc_wait_in
        mov     al, 0D0h                ; read 8042 output port
        out     KBC_CMD, al
        call    kbc_wait_in2            ; wait for output buffer full
        in      al, KBC_DATA
        shr     al, 1                   ; bit 1 (A20) -> bit 0
        and     al, 01h
        xor     ah, ah
        jmp     i15_ok
i15_a20_sup:
        mov     bx, 0002h               ; A20 via the 8042 only
        xor     ah, ah
        jmp     i15_ok

i15_extmem:
        mov     al, 30h                 ; CMOS 30h/31h: POST-sized ext KB
        call    cmos_in
        mov     bl, al                  ; low byte
        mov     al, 31h
        call    cmos_in                 ; high byte
        mov     ah, al
        mov     al, bl                  ; AX = extended KB
        jmp     i15_ok

i15_config:
        push    ds
        mov     ax, cs
        mov     es, ax
        mov     bx, offset sys_config
        pop     ds
        xor     ah, ah
        jmp     i15_ok

; AH=86h WAIT: block for CX:DX microseconds using the RTC periodic interrupt.
; The periodic rate is 6 (1024 Hz, ~976 us per tick); the number of ticks to
; wait is CX:DX / 1024, a close approximation that avoids a 32-bit divide and
; is accurate to within a few percent, which is all a timing wait needs. The
; INT 70h handler advances the tick counter at 40:9C while the wait is active
; (40:A0), and this loop idles with HLT until the count reaches the target so
; the rest of the machine (the PIT tick included) keeps running meanwhile.
i15_wait:
        push    ds
        push    ax
        push    bx
        push    cx
        push    dx
        mov     ax, BDA_SEG
        mov     ds, ax
        ; target ticks (BX) = CX:DX >> 10, clamped to 16 bits
        mov     ax, cx                  ; high word of the microsecond count
        mov     bx, dx                  ; low word
        mov     cx, 10
i15w_shr:
        shr     ax, 1
        rcr     bx, 1
        loop    i15w_shr
        test    ax, ax                  ; anything left above 16 bits?
        jz      i15w_arm
        mov     bx, 0FFFFh              ; clamp an enormous wait
i15w_arm:
        mov     word ptr ds:[9Ch], 0    ; periodic tick counter
        mov     byte ptr ds:[0A0h], 1   ; mark a periodic wait active
        mov     al, 0Ah                 ; register A: keep oscillator, rate 6
        call    cmos_in
        and     al, 0F0h
        or      al, 06h
        mov     ah, al
        mov     al, 0Ah
        call    cmos_out
        mov     al, 0Ch                 ; clear any stale interrupt flags
        call    cmos_in
        mov     al, 0Bh                 ; status B: set PIE (bit 6), clear SET
        call    cmos_in
        or      al, 40h
        and     al, 7Fh
        mov     ah, al
        mov     al, 0Bh
        call    cmos_out
        in      al, PIC2_DATA           ; unmask IRQ8 on the slave
        and     al, 0FEh
        out     PIC2_DATA, al
i15w_loop:
        sti
        hlt                             ; wake on the next interrupt
        mov     ax, word ptr ds:[9Ch]
        cmp     ax, bx
        jb      i15w_loop
        call    rtcp_disable            ; PIE off, re-mask IRQ8, clear 40:A0
        pop     dx
        pop     cx
        pop     bx
        pop     ax
        pop     ds
        xor     ah, ah
        jmp     i15_ok

i15_unsup:
        mov     ah, 86h
        stc
        sti
        retf    2
i15_ok:
        clc
        sti
        retf    2

;----------------------------------------------------------------
; kbc_wait_in2: spin until the 8042 output buffer is full (64h bit 0).
;----------------------------------------------------------------
kbc_wait_in2:
        push    ax
kwi2_spin:
        in      al, KBC_CMD
        test    al, 01h
        jz      kwi2_spin
        pop     ax
        ret

;================================================================
; INT 15h AH=87h: move CX words between conventional and extended
; memory using the caller's GDT at ES:SI. The 286 cannot leave
; protected mode by clearing PE, so the AT does the copy in protected
; mode and returns to real mode through a CPU reset: the real-mode
; stack is parked in the BDA, CMOS shutdown byte 0Fh is set to 09h,
; and the POST entry dispatches on it back to blockmove_return.
;
; The caller fills GDT descriptors 2 (source, +10h) and 3 (dest,
; +18h), each with limit 2*CX-1, a 24-bit base, and access 93h. This
; routine fills descriptor 1 (the GDT itself, +08h, which doubles as
; the LGDT operand) and descriptor 4 (BIOS code, +20h). A20 is saved,
; forced on for the move, and restored on return.
;----------------------------------------------------------------
i15_blockmove:
        cli
        push    ds
        push    es                      ; ES:SI (the GDT) stays live below
        pusha                           ; caller registers to restore on return

        ; save and force-enable A20
        call    kbc_wait_in
        mov     al, 0D0h                ; read 8042 output port
        out     KBC_CMD, al
        call    kbc_wait_in2
        in      al, KBC_DATA
        shr     al, 1                   ; bit 1 (A20) -> bit 0
        and     al, 01h
        xor     ah, ah
        push    ax                      ; parked A20 state (0/1)
        call    kbc_wait_in
        mov     al, 0D1h
        out     KBC_CMD, al
        call    kbc_wait_in
        mov     al, 0DFh                ; A20 enabled
        out     KBC_DATA, al

        ; descriptor 1 (+08h): the GDT itself, also the LGDT operand.
        ; base = ES*16 + SI (24-bit physical), limit = 47.
        mov     ax, es
        rol     ax, 4                   ; (ES<<4) | (ES>>12)
        mov     dx, ax
        and     dx, 000Fh               ; ES>>12 -> base bits 16..19
        and     ax, 0FFF0h              ; (ES<<4) low 16 bits
        add     ax, si                  ; + offset
        adc     dx, 0                   ; carry into high bits
        mov     word ptr es:[si+08h], 002Fh     ; GDT limit (6*8-1)
        mov     word ptr es:[si+0Ah], ax        ; base bits 0..15
        mov     byte ptr es:[si+0Ch], dl        ; base bits 16..23
        mov     byte ptr es:[si+0Dh], 00h       ; LGDT pad / entry access

        ; descriptor 4 (+20h): BIOS code segment, base F0000h.
        mov     word ptr es:[si+20h], 0FFFFh    ; limit
        mov     word ptr es:[si+22h], 0000h     ; base bits 0..15
        mov     byte ptr es:[si+24h], 0Fh       ; base bits 16..23 (F0000h)
        mov     byte ptr es:[si+25h], 9Bh       ; present, code, read/exec
        mov     word ptr es:[si+26h], 0000h     ; reserved (286: must be 0)

        ; arm the shutdown-byte return and park the real-mode stack
        mov     al, 0Fh
        mov     ah, 09h                 ; shutdown code 9 = block move
        call    cmos_out
        mov     ax, ss
        mov     bx, sp                  ; SP points at the parked frame
        mov     dx, BDA_SEG
        mov     ds, dx
        mov     word ptr ds:[67h], bx   ; parked SP
        mov     word ptr ds:[69h], ax   ; parked SS

        ; enter protected mode and jump to the copy loop. CX (the word
        ; count) and ES:SI are carried across LMSW unchanged.
        lgdt    fword ptr es:[si+08h]
        smsw    ax
        or      ax, 1                   ; set PE
        lmsw    ax
        db      0EAh                    ; JMP FAR 0020h:pm_blockmove
        dw      pm_blockmove
        dw      0020h

;----------------------------------------------------------------
; pm_blockmove: protected mode, CS = selector 20h (base F0000h).
; DS = source (10h), ES = dest (18h), copy CX words, then reset.
;----------------------------------------------------------------
pm_blockmove:
        mov     ax, 0010h
        mov     ds, ax                  ; source descriptor
        mov     ax, 0018h
        mov     es, ax                  ; destination descriptor
        xor     si, si
        xor     di, di
        rep     movsw                   ; CX words carried from real mode
        mov     al, 0FEh                ; pulse the 8042 CPU-reset line
        out     KBC_CMD, al
pm_reset_wait:
        jmp     pm_reset_wait           ; spin until the reset takes

;================================================================
; INT 15h AH=89h: switch to protected mode and hand control to the
; caller. BH/BL give the new master/slave PIC vector bases (so the
; hardware IRQs do not collide with the CPU exception vectors), and
; ES:SI points at an 8-descriptor GDT the caller has filled in:
;
;   +00 dummy (null)        +20 ES selector 20h
;   +08 GDT descriptor      +28 SS selector 28h
;   +10 IDT descriptor      +30 CS selector 30h (caller resumes here)
;   +18 DS selector 18h     +38 reserved
;
; This is a one-way trip: the PICs are reprogrammed, the GDT and IDT
; are loaded, PE is set, the data/stack selectors are loaded, and a
; far return drops the caller at 30h:<offset after the INT> in
; protected mode with interrupts disabled. All registers are
; destroyed except that AH returns 0.
;----------------------------------------------------------------
i15_pmswitch:
        cli
        ; reprogram the PICs to the caller's vector bases, keeping the
        ; current interrupt masks.
        in      al, PIC1_DATA
        mov     dl, al                  ; saved master IMR
        in      al, PIC2_DATA
        mov     dh, al                  ; saved slave IMR
        mov     al, 11h                 ; ICW1: cascade, ICW4 to follow
        out     PIC1_CMD, al
        mov     al, bh                  ; ICW2 master: new vector base
        out     PIC1_DATA, al
        mov     al, 04h                 ; ICW3 master: slave on IRQ2
        out     PIC1_DATA, al
        mov     al, 01h                 ; ICW4: 8086 mode
        out     PIC1_DATA, al
        mov     al, 11h
        out     PIC2_CMD, al
        mov     al, bl                  ; ICW2 slave: new vector base
        out     PIC2_DATA, al
        mov     al, 02h                 ; ICW3 slave: cascade identity 2
        out     PIC2_DATA, al
        mov     al, 01h
        out     PIC2_DATA, al
        mov     al, dl                  ; restore master IMR
        out     PIC1_DATA, al
        mov     al, dh                  ; restore slave IMR
        out     PIC2_DATA, al

        ; rewrite the saved CS on the interrupt frame to selector 30h,
        ; so the far return drops the caller into its code descriptor.
        mov     bp, sp
        mov     word ptr ss:[bp+2], 0030h

        ; load the caller's descriptor tables, enter protected mode,
        ; and load the data/stack selectors. ES:SI must stay valid for
        ; LGDT/LIDT, so ES is reloaded last.
        lgdt    fword ptr es:[si+08h]
        lidt    fword ptr es:[si+10h]
        smsw    ax
        or      ax, 1                   ; set PE
        lmsw    ax
        mov     ax, 0028h
        mov     ss, ax                  ; SS selector (same linear stack)
        mov     ax, 0018h
        mov     ds, ax                  ; DS selector
        mov     ax, 0020h
        mov     es, ax                  ; ES selector
        xor     ax, ax                  ; AH = 00h
        clc
        retf    2                       ; -> 30h:caller, in protected mode

;================================================================
; INT 16h: keyboard services. AH=00 read (blocking), AH=01 status
; (peek, ZF set when empty), AH=02 shift flags.
;================================================================
int16_kbd:
        cmp     ah, 00h                 ; read key (standard)
        je      k16_read_std
        cmp     ah, 10h                 ; read key (enhanced)
        je      k16_read_enh
        cmp     ah, 01h                 ; status (standard)
        je      k16_status_std
        cmp     ah, 11h                 ; status (enhanced)
        je      k16_status_enh
        cmp     ah, 02h                 ; shift flags
        je      k16_flags
        cmp     ah, 12h                 ; extended shift flags
        je      k16_flags12
        iret

; The standard read/status fold the enhanced-keyboard encoding back to the
; legacy form (gray Enter E0:0D -> 1C:0D, gray / E0:2F -> 35:2F, a gray
; cursor/edit key scan:E0 -> scan:00); the enhanced calls return it verbatim.
k16_read_std:
        call    k16_dequeue
        call    k16_downcvt
        iret
k16_read_enh:
        call    k16_dequeue
        iret

; k16_dequeue: block until the ring buffer holds a key, then remove and return
; it in AX (AH = scan, AL = char). Preserves BX (the INT 16h contract) and DS.
k16_dequeue:
        push    bx
        push    ds
        mov     bx, BDA_SEG
        mov     ds, bx
k16_dq_wait:
        mov     bx, word ptr ds:[1Ah]   ; head
        cmp     bx, word ptr ds:[1Ch]   ; tail
        jne     k16_dq_get
        sti
        hlt                             ; idle until a key interrupt
        jmp     k16_dq_wait
k16_dq_get:
        mov     ax, word ptr ds:[bx]    ; AH = scan, AL = char
        add     bx, 2
        cmp     bx, 3Eh
        jb      k16_dq_store
        mov     bx, 1Eh
k16_dq_store:
        mov     word ptr ds:[1Ah], bx   ; advance head
        pop     ds
        pop     bx
        ret

k16_status_std:
        call    k16_peek                ; ZF = 1 when empty, else AX = raw key
        jz      k16_stat_ret            ; empty: return with ZF set
        call    k16_downcvt             ; fold to legacy form (clobbers flags)
        push    ax                      ; force ZF = 0 (key waiting) regardless
        mov     al, 1                   ; of the key value, which may be 0
        or      al, al
        pop     ax
        sti
        retf    2
k16_status_enh:
        call    k16_peek                ; ZF and AX straight from the buffer
        sti
        retf    2
k16_stat_ret:
        sti                             ; RETF 2 keeps flags; restore caller IF
        retf    2                       ; ZF = 1 no key, ZF = 0 key waiting

; k16_peek: look at the head key without removing it. ZF = 1 if the buffer is
; empty, else ZF = 0 and AX = the raw key. Preserves BX, CX, and DS.
k16_peek:
        push    ds
        push    bx
        push    cx
        mov     cx, BDA_SEG
        mov     ds, cx
        mov     bx, word ptr ds:[1Ah]
        cmp     bx, word ptr ds:[1Ch]   ; ZF = 1 when the buffer is empty
        je      k16_peek_done
        mov     ax, word ptr ds:[bx]    ; peek (MOV leaves ZF = 0 from the CMP)
k16_peek_done:
        pop     cx
        pop     bx
        pop     ds
        ret

; k16_downcvt: fold the enhanced-keyboard encoding in AX to the legacy form.
k16_downcvt:
        cmp     ah, 0E0h                ; gray Enter/slash carry E0 in the scan
        jne     k16_dc_nav
        cmp     al, 0Dh
        jne     k16_dc_slash
        mov     ah, 1Ch                 ; gray Enter E0:0D -> 1C:0D
        ret
k16_dc_slash:
        mov     ah, 35h                 ; gray / E0:2F -> 35:2F
        ret
k16_dc_nav:
        cmp     al, 0E0h                ; gray cursor/edit key marker?
        jne     k16_dc_done
        xor     al, al                  ; scan:E0 -> scan:00
k16_dc_done:
        ret
k16_flags:
        push    ds
        mov     ax, BDA_SEG
        mov     ds, ax
        mov     al, byte ptr ds:[17h]
        pop     ds
        iret
; AH=12h: enhanced shift status. AL = 40:17 (standard flags), AH = 40:18
; (the left Ctrl/Alt extended flags).
k16_flags12:
        push    ds
        mov     ax, BDA_SEG
        mov     ds, ax
        mov     ah, byte ptr ds:[18h]
        mov     al, byte ptr ds:[17h]
        pop     ds
        iret

;================================================================
; INT 0Eh: diskette hardware interrupt (IRQ6). Flag completion in
; BDA 40:3E bit 7 and acknowledge the PIC.
;================================================================
int0E_disk:
        push    ds
        push    ax
        mov     ax, BDA_SEG
        mov     ds, ax
        or      byte ptr ds:[3Eh], 80h
        mov     al, EOI
        out     PIC1_CMD, al
        pop     ax
        pop     ds
        iret

;================================================================
; INT 1Ah: time of day. AH=00 reads the tick count; AH=02/04 read the
; RTC time and date from CMOS in BCD.
;================================================================
int1A_time:
        cmp     ah, 00h
        je      i1a_tick
        cmp     ah, 02h
        je      i1a_rtctime
        cmp     ah, 04h
        je      i1a_rtcdate
        iret
i1a_tick:
        push    ds
        mov     ax, BDA_SEG
        mov     ds, ax
        mov     al, byte ptr ds:[70h]   ; midnight-rollover flag
        mov     cx, word ptr ds:[6Eh]   ; high word
        mov     dx, word ptr ds:[6Ch]   ; low word
        mov     byte ptr ds:[70h], 0
        pop     ds
        iret
i1a_rtctime:
        push    ax
        mov     al, 04h
        call    cmos_in
        mov     ch, al                  ; hours (BCD)
        mov     al, 02h
        call    cmos_in
        mov     cl, al                  ; minutes
        mov     al, 00h
        call    cmos_in
        mov     dh, al                  ; seconds
        pop     ax
        mov     dl, 0                   ; no daylight saving
        clc
        iret
i1a_rtcdate:
        push    ax
        mov     al, 32h                 ; century (CMOS 32h, BCD)
        call    cmos_in
        mov     ch, al
        mov     al, 09h                 ; year
        call    cmos_in
        mov     cl, al
        mov     al, 08h                 ; month
        call    cmos_in
        mov     dh, al
        mov     al, 07h                 ; day of month
        call    cmos_in
        mov     dl, al
        pop     ax
        clc
        iret

;================================================================
; INT 13h: disk services for floppy drive 0 through the NEC 765 and
; DMA channel 2. Implemented: AH=00 reset, AH=01 last status, AH=02
; read sectors, AH=08 drive parameters. Returns CF/AH per the BIOS
; convention using RETF 2 so the status flag reaches the caller.
;================================================================
int13_disk:
        sti
        test    dl, 80h                 ; fixed disk?
        jnz     i13_hdd
        cmp     ah, 02h
        je      i13_read
        cmp     ah, 04h                 ; verify: same path, DMA in verify mode
        je      i13_read
        cmp     ah, 00h
        je      i13_reset
        cmp     ah, 01h
        je      i13_status
        cmp     ah, 08h
        je      i13_getparm
        xor     ah, ah                  ; other calls: report success
        clc
        retf    2

i13_reset:
        push    ax
        push    dx
        mov     dx, 3F2h
        xor     al, al
        out     dx, al                  ; pulse controller reset
        mov     al, 1Ch
        out     dx, al                  ; release: motor0, DMA/IRQ, drive 0
        pop     dx
        pop     ax
        push    ds
        mov     ax, BDA_SEG
        mov     ds, ax
        mov     byte ptr ds:[41h], 0
        pop     ds
        xor     ah, ah
        clc
        retf    2

i13_status:
        push    ds
        mov     ax, BDA_SEG
        mov     ds, ax
        mov     ah, byte ptr ds:[41h]
        pop     ds
        clc
        retf    2

i13_getparm:
        mov     bl, 04h                 ; drive type 4 = 1.44 MB 3.5"
        mov     ch, 79                  ; max cylinder (low 8 bits)
        mov     cl, 18                  ; sectors per track; cyl hi bits = 0
        mov     dh, 1                   ; max head number
        mov     dl, 1                   ; one floppy drive
        xor     ah, ah
        clc
        retf    2

i13_read:
        push    ds
        push    es
        push    bx
        push    cx
        push    dx
        push    si
        push    di
        push    bp
        ; stash the request in the BDA FDC scratch (40:42..40:46)
        push    ax
        mov     ax, BDA_SEG
        mov     ds, ax
        pop     ax
        ; DMA transfer mode from the function: AH=02 read writes to memory
        ; (mode 46h), AH=04 verify checks the media without a memory write
        ; (mode 42h). BP carries it to the DMA programming below; it was just
        ; saved on the stack, so overwriting it here is safe.
        mov     bp, 0046h
        cmp     ah, 04h
        jne     i13_havemode
        mov     bp, 0042h
i13_havemode:
        mov     byte ptr ds:[45h], al   ; sector count
        mov     byte ptr ds:[42h], ch   ; cylinder
        mov     byte ptr ds:[44h], cl   ; sector
        mov     byte ptr ds:[43h], dh   ; head
        mov     byte ptr ds:[46h], dl   ; drive
        and     byte ptr ds:[3Eh], 7Fh  ; clear the completion flag

        ; --- program DMA channel 2 for ES:BX, count = sectors*512 ---
        mov     ax, es
        mov     cx, ax
        shr     cx, 12                  ; CX = page (address bits 16-19)
        shl     ax, 4
        add     ax, bx
        adc     cx, 0
        mov     di, ax                  ; DI = DMA offset (bits 0-15)
        mov     al, 06h
        out     0Ah, al                 ; mask channel 2
        out     0Ch, al                 ; clear byte-pointer flip-flop
        mov     ax, bp                  ; DMA mode (46h read, 42h verify)
        out     0Bh, al                 ; mode: single, transfer type, ch2
        mov     ax, di
        out     04h, al                 ; address low
        mov     al, ah
        out     04h, al                 ; address high
        mov     al, cl
        out     81h, al                 ; channel-2 page register
        mov     al, byte ptr ds:[45h]
        xor     ah, ah
        mov     cl, 9
        shl     ax, cl                  ; AX = count * 512
        dec     ax                      ; DMA count is bytes - 1
        out     05h, al                 ; count low
        mov     al, ah
        out     05h, al                 ; count high
        mov     al, 02h
        out     0Ah, al                 ; unmask channel 2

        ; --- motor on, controller enabled ---
        mov     dx, 3F2h
        mov     al, 1Ch
        out     dx, al

        ; --- issue the 9-byte READ DATA command ---
        mov     al, 0E6h                ; MT | MFM | SK | READ DATA
        call    fdc_out
        mov     al, byte ptr ds:[43h]   ; head
        mov     cl, 2
        shl     al, cl
        or      al, byte ptr ds:[46h]   ; (head<<2) | drive
        call    fdc_out
        mov     al, byte ptr ds:[42h]   ; cylinder
        call    fdc_out
        mov     al, byte ptr ds:[43h]   ; head
        call    fdc_out
        mov     al, byte ptr ds:[44h]   ; sector
        call    fdc_out
        mov     al, 02h                 ; N = 2 (512-byte sectors)
        call    fdc_out
        mov     al, 18                  ; EOT (last sector on a 1.44 MB track)
        call    fdc_out
        mov     al, 1Bh                 ; GPL
        call    fdc_out
        mov     al, 0FFh                ; DTL
        call    fdc_out

        ; --- wait for IRQ6 completion ---
        mov     cx, 0
i13_wait:
        test    byte ptr ds:[3Eh], 80h
        jnz     i13_result
        loop    i13_wait
        mov     byte ptr ds:[41h], 80h  ; timeout
        jmp     i13_fail

i13_result:
        call    fdc_in                  ; ST0
        mov     bl, al
        call    fdc_in                  ; ST1
        call    fdc_in                  ; ST2
        call    fdc_in                  ; C
        call    fdc_in                  ; H
        call    fdc_in                  ; R
        call    fdc_in                  ; N
        test    bl, 0C0h                ; ST0 bits 6-7: 00 = normal
        jnz     i13_err
        mov     byte ptr ds:[41h], 0
        mov     al, byte ptr ds:[45h]   ; sectors transferred
        pop     bp
        pop     di
        pop     si
        pop     dx
        pop     cx
        pop     bx
        pop     es
        pop     ds
        xor     ah, ah
        clc
        retf    2
i13_err:
        mov     byte ptr ds:[41h], 20h  ; controller / address-mark error
i13_fail:
        pop     bp
        pop     di
        pop     si
        pop     dx
        pop     cx
        pop     bx
        pop     es
        pop     ds
        mov     ah, 20h
        stc
        retf    2

;----------------------------------------------------------------
; fdc_out: send AL to the 765 data register once RQM=1 and DIO=0.
;----------------------------------------------------------------
fdc_out:
        push    bx
        push    dx
        mov     bl, al
fo_wait:
        mov     dx, 3F4h
        in      al, dx
        and     al, 0C0h
        cmp     al, 80h
        jne     fo_wait
        mov     dx, 3F5h
        mov     al, bl
        out     dx, al
        pop     dx
        pop     bx
        ret

;----------------------------------------------------------------
; fdc_in: read AL from the 765 data register once RQM=1 and DIO=1.
;----------------------------------------------------------------
fdc_in:
        push    dx
fi_wait:
        mov     dx, 3F4h
        in      al, dx
        and     al, 0C0h
        cmp     al, 0C0h
        jne     fi_wait
        mov     dx, 3F5h
        in      al, dx
        pop     dx
        ret

;================================================================
; INT 13h hard-disk path (DL >= 80h) over the AT task-file interface
; at 1F0h-1F7h, PIO. AH=02 read, AH=08 geometry, AH=00/01/0Ch/10h/15h.
;================================================================
i13_hdd:
        ; refuse any drive the POST detection did not find, so an absent disk
        ; returns an error instead of stalling on the task-file registers.
        push    ds
        push    cx
        mov     cx, BDA_SEG
        mov     ds, cx
        mov     cl, byte ptr ds:[75h]   ; fixed-disk count
        mov     ch, dl
        and     ch, 7Fh                 ; drive index (0-based)
        cmp     ch, cl
        pop     cx
        pop     ds
        jae     hdd_absent
        cmp     ah, 02h
        je      hdd_read
        cmp     ah, 01h
        je      hdd_lastst
        cmp     ah, 08h
        je      hdd_params
        cmp     ah, 15h
        je      hdd_disktype
        jmp     hdd_ok                  ; reset, seek, test-ready: success

; No such fixed disk. AH=15h reports "no drive" with CF clear; everything
; else returns the invalid-drive error with CF set.
hdd_absent:
        cmp     ah, 15h
        je      hdd_absent_type
        mov     ah, 01h                 ; bad command / no such drive
        xor     dl, dl                  ; no fixed disks
        stc
        sti
        retf    2
hdd_absent_type:
        xor     ax, ax                  ; AH=00h: drive not present
        xor     dl, dl
        clc
        sti
        retf    2

hdd_ok:
        xor     ah, ah
        call    hdd_setstatus
        clc
        sti
        retf    2
hdd_lastst:
        push    ds
        mov     ax, BDA_SEG
        mov     ds, ax
        mov     ah, byte ptr ds:[74h]
        pop     ds
        clc
        sti
        retf    2
hdd_disktype:
        mov     ah, 03h                 ; fixed disk present
        clc
        sti
        retf    2

hdd_setstatus:                          ; store AH in BDA 40:74
        push    ds
        push    ax
        mov     ax, BDA_SEG
        mov     ds, ax
        pop     ax
        mov     byte ptr ds:[74h], ah
        pop     ds
        ret

hdd_read:
        push    bx
        push    cx
        push    dx
        push    si
        push    di
        push    es
        mov     di, bx                  ; ES:DI destination
        push    ax                      ; keep sector count in AL
        call    hdd_wait_ready
        jc      hdd_rerr0               ; drive not ready: fail the read
        mov     dx, 1F2h
        pop     ax
        push    ax
        out     dx, al                  ; sector count
        mov     dx, 1F3h
        mov     al, cl
        and     al, 3Fh
        out     dx, al                  ; sector number
        mov     dx, 1F4h
        mov     al, ch
        out     dx, al                  ; cylinder low
        mov     dx, 1F5h
        mov     al, cl
        shr     al, 6
        out     dx, al                  ; cylinder high (CL bits 6-7)
        mov     dx, 1F6h
        mov     al, dl
        and     al, 01h                 ; drive select from DL bit 0
        shl     al, 4
        mov     ah, dh
        and     ah, 0Fh                 ; head
        or      al, ah
        or      al, 0A0h                ; obsolete bits 5 and 7
        out     dx, al
        mov     dx, 1F7h
        mov     al, 20h                 ; READ SECTORS
        out     dx, al
        pop     ax
        mov     cl, al                  ; sectors remaining
hdd_rsec:
        call    hdd_wait_drq
        jc      hdd_rerr
        mov     dx, 1F0h
        push    cx
        mov     cx, 256
        rep     insw                    ; 256 words -> ES:DI
        pop     cx
        dec     cl
        jnz     hdd_rsec
        pop     es
        pop     di
        pop     si
        pop     dx
        pop     cx
        pop     bx
        xor     ah, ah
        call    hdd_setstatus
        clc
        sti
        retf    2
hdd_rerr0:                              ; wait_ready timed out: drop saved count
        pop     ax
hdd_rerr:
        pop     es
        pop     di
        pop     si
        pop     dx
        pop     cx
        pop     bx
        mov     ah, 0Ch                 ; controller/ECC error
        call    hdd_setstatus
        stc
        sti
        retf    2

;---- AH=08 geometry via ATA IDENTIFY (words 1 cyl, 3 heads, 6 sect) ----
hdd_params:
        push    ds
        push    si
        push    bx
        mov     ax, BDA_SEG
        mov     ds, ax
        call    hdd_wait_ready
        jc      hdd_pfail
        mov     dx, 1F6h
        mov     al, 0A0h                ; select drive 0
        out     dx, al
        mov     dx, 1F7h
        mov     al, 0ECh                ; IDENTIFY DEVICE
        out     dx, al
        call    hdd_wait_drq
        jc      hdd_pfail
        xor     si, si                  ; word index
hdd_pid:
        mov     dx, 1F0h
        in      ax, dx
        cmp     si, 1
        je      hdd_pcyl
        cmp     si, 3
        je      hdd_phead
        cmp     si, 6
        je      hdd_psec
        jmp     hdd_pnext
hdd_pcyl:
        mov     word ptr ds:[42h], ax   ; scratch: cylinders
        jmp     hdd_pnext
hdd_phead:
        mov     word ptr ds:[44h], ax   ; scratch: heads
        jmp     hdd_pnext
hdd_psec:
        mov     word ptr ds:[46h], ax   ; scratch: sectors/track
hdd_pnext:
        inc     si
        cmp     si, 256
        jb      hdd_pid
        ; build the AH=08 return values
        mov     ax, word ptr ds:[42h]   ; cylinders
        dec     ax                      ; max cylinder
        mov     ch, al                  ; cyl low 8 bits
        mov     cl, ah                  ; cyl high 2 bits -> need to shift
        shl     cl, 6                   ; into bits 6-7
        mov     al, byte ptr ds:[46h]   ; sectors/track (low byte)
        and     al, 3Fh
        or      cl, al                  ; CL = sector count | cyl-hi
        mov     ax, word ptr ds:[44h]   ; heads
        dec     ax
        mov     dh, al                  ; max head
        mov     dl, 1                   ; one fixed disk
        pop     bx
        pop     si
        pop     ds
        xor     ah, ah
        clc
        sti
        retf    2
hdd_pfail:
        pop     bx
        pop     si
        pop     ds
        mov     ah, 0Ch
        stc
        sti
        retf    2

; hdd_wait_ready: wait for BSY (1F7h bit 7) to clear, bounded so an absent
; drive (status floating at FFh) cannot hang the machine. CF=1 on timeout.
hdd_wait_ready:
        push    ax
        push    cx
        push    dx
        mov     dx, 1F7h
        xor     cx, cx                  ; 65536 polls
hwr_spin:
        in      al, dx
        test    al, 80h                 ; BSY?
        jz      hwr_ok
        loop    hwr_spin
        pop     dx                      ; timed out: BSY stuck
        pop     cx
        pop     ax
        stc
        ret
hwr_ok:
        pop     dx
        pop     cx
        pop     ax
        clc
        ret

; hdd_wait_drq: wait for BSY=0 then DRQ=1, bounded. CF=1 on ERR or timeout
; (an absent drive leaves DRQ clear forever, so the poll count caps the wait).
hdd_wait_drq:
        push    cx
        push    dx
        mov     dx, 1F7h
        xor     cx, cx                  ; 65536 polls
hwd_poll:
        in      al, dx
        test    al, 80h                 ; BSY still set? keep waiting
        jnz     hwd_next
        test    al, 01h                 ; ERR?
        jnz     hwd_err
        test    al, 08h                 ; DRQ set? ready
        jnz     hwd_ok
hwd_next:
        loop    hwd_poll
hwd_err:                                ; error or timeout
        pop     dx
        pop     cx
        stc
        ret
hwd_ok:
        pop     dx
        pop     cx
        clc
        ret

;================================================================
; INT 19h: bootstrap. Read the boot sector from floppy A into
; 0000:7C00, check the 55AA signature, and jump to it.
;================================================================
int19_boot:
        mov     dl, 0                   ; try floppy A: first
        call    boot_try
        mov     dl, 80h                 ; then fixed disk C:
        call    boot_try
        ; neither booted
        mov     ax, cs
        mov     ds, ax
        mov     si, offset msg_bootfail
        call    puts_si
        jmp     halt

;----------------------------------------------------------------
; boot_try: read drive DL's first sector to 0000:7C00; if it carries
; the 55AA signature, jump to it (never returns). Otherwise return.
;----------------------------------------------------------------
boot_try:
        push    dx
        xor     ax, ax
        mov     es, ax
        mov     bx, 7C00h
        mov     ax, 0201h               ; read 1 sector
        mov     cx, 0001h               ; cyl 0, sector 1
        xor     dh, dh                  ; head 0 (DL already set)
        int     13h
        pop     dx
        jc      bt_ret
        xor     ax, ax
        mov     es, ax
        cmp     word ptr es:[7DFEh], 0AA55h
        jne     bt_ret
        db      0EAh                    ; JMP FAR 0000:7C00 (DL = boot drive)
        dw      7C00h
        dw      0000h
bt_ret:
        ret

;================================================================
; puts_si: write the null-terminated string at DS:SI via INT 10h.
;================================================================
puts_si:
        push    ax
        push    bx
        push    si
ps_next:
        mov     al, [si]
        test    al, al
        jz      ps_done
        mov     ah, 0Eh
        mov     bx, 0007h
        int     10h
        inc     si
        jmp     ps_next
ps_done:
        pop     si
        pop     bx
        pop     ax
        ret

;================================================================
; sign_on: write the sign-on line to the monochrome text buffer.
; DS = F000 on entry.
;================================================================
sign_on:
        mov     si, offset msg_signon
        call    puts_si
        ret

;================================================================
; halt: idle with interrupts enabled so the timer tick keeps running.
;================================================================
halt:
halt_spin:
        hlt
        jmp     halt_spin

;================================================================
; blockmove_return: reached from the POST entry when the CMOS
; shutdown byte is 09h, i.e. the CPU reset that ends an INT 15h
; AH=87h move. Reload the parked real-mode stack, restore the saved
; A20 state and caller registers, and return success to the caller.
;================================================================
blockmove_return:
        cli
        mov     ax, BDA_SEG
        mov     ds, ax
        mov     bx, word ptr ds:[69h]   ; parked SS
        mov     dx, word ptr ds:[67h]   ; parked SP
        mov     ss, bx
        mov     sp, dx

        pop     ax                      ; parked A20 state (0/1)
        cmp     al, 01h
        je      bmr_a20_on
        call    kbc_wait_in             ; restore A20 = off
        mov     al, 0D1h
        out     KBC_CMD, al
        call    kbc_wait_in
        mov     al, 0DDh
        out     KBC_DATA, al
        jmp     bmr_a20_done
bmr_a20_on:
        call    kbc_wait_in             ; restore A20 = on
        mov     al, 0D1h
        out     KBC_CMD, al
        call    kbc_wait_in
        mov     al, 0DFh
        out     KBC_DATA, al
bmr_a20_done:
        popa                            ; caller registers
        pop     es
        pop     ds
        xor     ah, ah                  ; AH = 00h: move succeeded
        clc
        sti
        retf    2

;================================================================
; Read-only data
;================================================================
msg_signon      db 'idealpc BIOS - phase 1 bring-up', 0Dh, 0Ah, 0
msg_bootfail    db 0Dh, 0Ah, 'No bootable disk. System halted.', 0Dh, 0Ah, 0

;----------------------------------------------------------------
; In-ROM Setup strings.
;----------------------------------------------------------------
s_prompt        db 0Dh, 0Ah, 'Press F1 for SETUP (serial: ESC)...', 0Dh, 0Ah, 0
s_posterr       db 0Dh, 0Ah, 'POST errors:', 0Dh, 0Ah, 0
s_errbat        db '  161 - CMOS battery or clock power lost', 0Dh, 0Ah, 0
s_errcks        db '  162 - CMOS configuration checksum bad', 0Dh, 0Ah, 0
s_errask        db 'Press F1 to resume boot, F2 to run SETUP', 0Dh, 0Ah, 0
s_title         db 0Dh, 0Ah, '=== idealpc SETUP ===', 0Dh, 0Ah, 0Dh, 0Ah, 0
s_base          db 'Base memory     : ', 0
s_ext           db 'Extended memory : ', 0
s_equip         db 'Equipment       : ', 0
s_time          db 'Time            : ', 0
s_flopa         db 'Diskette A      : ', 0
s_hd0           db 'Fixed disk 0    : type ', 0
s_geom          db '  C/H/S         : ', 0
s_date          db 'Date (MM/DD/YY) : ', 0
s_video         db 'Primary display : ', 0
s_kb            db ' KB', 0Dh, 0Ah, 0
s_crlf          db 0Dh, 0Ah, 0
s_menu          db 0Dh, 0Ah, '1) Set time', 0Dh, 0Ah, '2) Set diskette A', 0Dh, 0Ah, '3) Set fixed disk 0', 0Dh, 0Ah, '4) Set date', 0Dh, 0Ah, '5) Set display', 0Dh, 0Ah, '0) Exit and boot', 0Dh, 0Ah, 'Choice: ', 0
s_askt          db 0Dh, 0Ah, 'Enter time HHMMSS: ', 0
s_setto         db 0Dh, 0Ah, 'Set to: ', 0
s_askf          db 0Dh, 0Ah, 'Diskette A type 0=None 1=360K 2=1.2M 3=720K 4=1.44M 5=2.88M: ', 0
s_askhd         db 0Dh, 0Ah, 'Fixed disk 0 type (00-99): ', 0
s_askcyl        db 0Dh, 0Ah, 'Cylinders (0000-9999): ', 0
s_askhead       db 0Dh, 0Ah, 'Heads (00-99): ', 0
s_asksec        db 0Dh, 0Ah, 'Sectors (00-99): ', 0
s_askwpc        db 0Dh, 0Ah, 'Write precomp (0000-9999): ', 0
s_asklz         db 0Dh, 0Ah, 'Landing zone (0000-9999): ', 0
s_askd          db 0Dh, 0Ah, 'Enter date MMDDYY: ', 0
s_askv          db 0Dh, 0Ah, 'Display 0=EGA/VGA 1=CGA40 2=CGA80 3=MDA: ', 0
s_leave         db 0Dh, 0Ah, 'Exiting SETUP.', 0Dh, 0Ah, 0

;----------------------------------------------------------------
; Primary-display labels, indexed by CMOS 14h bits 5:4 (0-3).
;----------------------------------------------------------------
vmode_names     dw s_vm0, s_vm1, s_vm2, s_vm3
s_vm0           db 'EGA/VGA', 0
s_vm1           db 'CGA 40x25', 0
s_vm2           db 'CGA 80x25', 0
s_vm3           db 'MDA 80x25', 0

;----------------------------------------------------------------
; Diskette capacity labels, indexed by the CMOS type nibble (0-5).
;----------------------------------------------------------------
flop_names      dw s_flop0, s_flop1, s_flop2, s_flop3, s_flop4, s_flop5
s_flop0         db 'None', 0
s_flop1         db '360 KB', 0
s_flop2         db '1.2 MB', 0
s_flop3         db '720 KB', 0
s_flop4         db '1.44 MB', 0
s_flop5         db '2.88 MB', 0

;----------------------------------------------------------------
; System configuration table returned by INT 15h AH=C0h (ES:BX).
;----------------------------------------------------------------
sys_config:
        dw      8                       ; bytes following
        db      0FCh                    ; model: PC/AT
        db      000h                    ; submodel
        db      000h                    ; BIOS revision
        db      070h                    ; feature 1: 2nd 8259, RTC, INT 15h/4Fh
        db      000h, 000h, 000h, 000h  ; feature 2-5 (reserved)

;----------------------------------------------------------------
; US keyboard set-1 scan-code to ASCII tables (indices 00h-58h).
; A zero entry has no ASCII (modifier, function, or keypad key).
;----------------------------------------------------------------
key_lower:
        db      000h, 01Bh, '1', '2', '3', '4', '5', '6'
        db      '7', '8', '9', '0', '-', '=', 008h, 009h
        db      'q', 'w', 'e', 'r', 't', 'y', 'u', 'i'
        db      'o', 'p', '[', ']', 00Dh, 000h, 'a', 's'
        db      'd', 'f', 'g', 'h', 'j', 'k', 'l', ';'
        db      027h, 060h, 000h, 05Ch, 'z', 'x', 'c', 'v'
        db      'b', 'n', 'm', ',', '.', '/', 000h, '*'
        db      000h, 020h, 000h, 000h, 000h, 000h, 000h, 000h
        db      000h, 000h, 000h, 000h, 000h, 000h, 000h, 000h
        db      000h, 000h, 000h, 000h, 000h, 000h, 000h, 000h
        db      000h, 000h, 000h, 000h, 000h, 000h, 000h, 000h
        db      000h

key_upper:
        db      000h, 01Bh, '!', '@', '#', '$', '%', '^'
        db      '&', '*', '(', ')', '_', '+', 008h, 009h
        db      'Q', 'W', 'E', 'R', 'T', 'Y', 'U', 'I'
        db      'O', 'P', '{', '}', 00Dh, 000h, 'A', 'S'
        db      'D', 'F', 'G', 'H', 'J', 'K', 'L', ':'
        db      '"', '~', 000h, '|', 'Z', 'X', 'C', 'V'
        db      'B', 'N', 'M', '<', '>', '?', 000h, '*'
        db      000h, 020h, 000h, 000h, 000h, 000h, 000h, 000h
        db      000h, 000h, 000h, 000h, 000h, 000h, 000h, 000h
        db      000h, 000h, 000h, 000h, 000h, 000h, 000h, 000h
        db      000h, 000h, 000h, 000h, 000h, 000h, 000h, 000h
        db      000h

;----------------------------------------------------------------
; Numeric-keypad ASCII for scan codes 47h-53h, indexed by (code-47h).
; Gray minus (4Ah) and gray plus (4Eh) sit in their table slots and
; are selected unconditionally; the rest are the Num Lock digits.
;----------------------------------------------------------------
kp_chars:
        db      '7', '8', '9', '-', '4', '5', '6', '+'
        db      '1', '2', '3', '0', '.'

;----------------------------------------------------------------
; 8x8 graphics font for CP437 code points 00h-7Fh. It sits at the
; de-facto F000:FA6E address: INT 10h AH=1130h BH=03h returns a
; pointer to it, and period software that wants the ROM font in CGA
; graphics modes reads it there directly. 128 glyphs x 8 bytes.
; Generated from the public-domain unscii-8 set (see section 13 of
; docs/ideal-bios.md); the build emits font8x8.inc.
;----------------------------------------------------------------
        org     0FA6Eh
font8x8_rom:
        include font8x8.inc

;================================================================
; Reset vector and BIOS identity at the top of the image.
;================================================================
        org     0FFF0h
reset_vector:
        db      0EAh                    ; JMP FAR ptr
        dw      post_start              ; offset in the F000 segment
        dw      ROM_SEG                 ; segment
        org     0FFF5h
bios_date:
        db      '12/08/26'              ; release date MM/DD/YY (FFFF5-FFFFC)
        org     0FFFEh
        db      0FCh                    ; system model byte: FCh = PC/AT
        db      000h                    ; FFFFF: submodel / checksum placeholder

_BIOS ends
        end
