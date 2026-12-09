; com1probe.asm - COM1 serial echo/beacon probe (real-mode .COM)
;
; Exercises the serial path end to end from inside DOS. It programs COM1
; (8N1), sends a greeting, then polls the receiver: every byte it receives it
; both echoes to the 0xE9 debug port (so the host sees what the guest got) and
; transmits back out COM1 (so a peer sees a reply). It exits when it receives
; '!' or after a bounded number of polls, so a headless run terminates.
;
; With idealpc's pipe backend (--com1 pipe:PATH) the guest's transmit lands in
; PATH.out on the host and bytes written to PATH.in reach the guest. That makes
; this probe enough to prove the serial transport both ways, and to drive a
; cross-emulator link once PATH is bridged to another emulator's serial pipe.

BITS 16
org 0x100

COM1    equ 0x3F8               ; COM1 base: THR/RBR, +1 IER, +3 LCR, +4 MCR,
                                ;            +5 LSR
E9      equ 0xE9

start:
        mov     ax, cs
        mov     ds, ax

        ; 8 data bits, no parity, 1 stop (LCR = 0x03), DLAB clear
        mov     dx, COM1 + 3
        mov     al, 0x03
        out     dx, al
        ; DTR, RTS, OUT2 asserted (MCR = 0x0B)
        mov     dx, COM1 + 4
        mov     al, 0x0B
        out     dx, al

        ; send the greeting
        mov     si, greet
.g:     lodsb
        test    al, al
        jz      .poll
        call    tx
        jmp     .g

        ; poll the receiver for a bounded span
.poll:
        mov     cx, 0           ; 65536 iterations, plenty of host time
.loop:
        mov     dx, COM1 + 5    ; LSR
        in      al, dx
        test    al, 0x01        ; data ready?
        jz      .next
        mov     dx, COM1        ; RBR
        in      al, dx
        mov     bl, al
        ; echo the received byte to 0xE9 so the host can see it
        mov     dx, E9
        out     dx, al
        ; echo it back out the serial line
        mov     al, bl
        call    tx
        cmp     bl, '!'         ; sentinel: stop
        je      .done
.next:
        loop    .loop

.done:
        mov     ax, 0x4C00
        int     0x21

; tx: wait for THRE then send AL out COM1
tx:
        push    ax
        push    dx
        mov     ah, al
.wait:
        mov     dx, COM1 + 5    ; LSR
        in      al, dx
        test    al, 0x20        ; transmitter holding register empty?
        jz      .wait
        mov     dx, COM1        ; THR
        mov     al, ah
        out     dx, al
        pop     dx
        pop     ax
        ret

greet:  db 'IDEALPC-COM1', 0x0A, 0
