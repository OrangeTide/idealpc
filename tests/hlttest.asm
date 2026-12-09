; hlttest.asm - DOS HLT wake-on-interrupt probe (real-mode .COM)
;
; Proves the machine wakes a halted CPU only when interrupts are enabled. A
; halted 286 resumes on an interrupt, but a maskable IRQ wakes it only when IF
; is set; with IF clear the IRQ is ignored and the CPU stays halted (no NMI is
; modeled, so a maskable IRQ is the only wake source). So "sti; hlt" wakes on
; the next timer tick and "cli; hlt" halts forever.
;
; Results go to the Bochs 0xE9 debug port, which idealpc forwards to host
; stderr, so no video or keyboard is needed. The probe prints:
;
;     S         started
;     WOKE1     the sti; hlt woke on a timer interrupt (IF set): correct
;     WOKE2     the cli; hlt woke even though IF was clear: WRONG
;
; A correct machine prints "S WOKE1" and then stays halted forever on the second
; hlt, so WOKE2 never appears and the run times out (the intended outcome). A
; machine that wakes a halted CPU with IF clear prints WOKE2 and exits. The
; runner treats WOKE1-without-WOKE2 as a pass and any WOKE2 as a failure.
;
; Build and run (needs nasm, mtools, and a DOS boot floppy); boot headless with
; an AMI or Quadtel BIOS and read 0xE9 on stderr.

BITS 16
org 0x100

E9      equ 0xE9

start:
        mov     ax, cs
        mov     ds, ax

        mov     al, 'S'
        call    putc

        ; Positive case: interrupts enabled, hlt must wake on the next timer
        ; IRQ (the BIOS runs IRQ0 at 18.2 Hz). If the machine never woke, this
        ; would hang here and WOKE1 would not appear.
        sti
        hlt
        mov     si, msg_woke1
        call    puts

        ; Negative case: interrupts disabled, hlt must NOT wake. A correct
        ; machine stays halted here forever. Reaching the line after the hlt
        ; means the halt woke with IF clear, which is the bug under test.
        cli
        hlt
        mov     si, msg_woke2
        call    puts

        sti                             ; unreachable on a correct machine
        mov     ax, 0x4C00
        int     0x21

; --- helpers ---------------------------------------------------------------

putc:
        push    dx
        mov     dx, E9
        out     dx, al
        pop     dx
        ret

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

msg_woke1:  db ' WOKE1', 0
msg_woke2:  db ' WOKE2', 0
