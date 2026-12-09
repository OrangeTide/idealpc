; vrfytest.asm - DOS INT 13h AH=04h (verify sectors) probe (real-mode .COM)
;
; Proves the floppy verify path end to end. The 5170 AT's 8272A FDC has no
; VERIFY command of its own, so the BIOS serves INT 13h AH=04h by programming
; DMA channel 2 for a verify transfer and issuing an ordinary FDC READ: the
; controller reads the track and checks each sector's CRC, while the DMA counts
; the bytes through without storing them in memory. If idealpc honours the DMA
; verify transfer type the call returns success; if it instead wrote the sectors
; into the programmed buffer, or failed to reach terminal count, the verify
; would corrupt memory or report an error.
;
; Results go to the Bochs 0xE9 debug port, which idealpc forwards to host
; stderr, so no video or keyboard is needed. A pass prints:
;
;     SVRFY04PASS
;
; where S = started and VRFY04PASS = INT 13h AH=04h verified track 0, returned
; with carry clear, AND left the caller's buffer untouched (a verify transfer
; moves no data to the host). A failure prints VRFY04FAIL AA, with AA either the
; returned AH status (carry set) or 0xDA when the call succeeded but overwrote
; the buffer, which means the DMA verify transfer type was ignored and the read
; stored the sector into memory.
;
; Build and run (needs nasm, mtools, and a DOS boot floppy):
;     nasm -f bin -o VRFYTEST.COM tests/vrfytest.asm
; then boot the image headless with an AMI or Quadtel BIOS and read 0xE9.

BITS 16
org 0x100

E9      equ 0xE9

start:
        mov     ax, cs
        mov     ds, ax
        mov     es, ax

        mov     al, 'S'
        call    putc

        ; Fill the scratch buffer with a sentinel. A verify transfer must leave
        ; it untouched; if the sectors land here, verify mode was ignored.
        mov     di, buffer
        mov     cx, 512
        mov     al, 0xE5
        rep     stosb

        ; Reset the disk system first so the controller is in a known state.
        xor     ax, ax                  ; AH=00h reset
        xor     dx, dx                  ; DL=0, drive A
        int     0x13

        ; INT 13h AH=04h: verify sectors. Verify one sector at track 0, head 0,
        ; sector 1 of drive A. ES:BX points at a scratch buffer; a verify moves
        ; nothing into it, which is the behaviour under test.
        mov     bx, buffer
        mov     ax, 0x0401              ; AH=04h verify, AL=1 sector
        mov     cx, 0x0001              ; CH=0 track, CL=1 sector
        xor     dx, dx                  ; DH=0 head, DL=0 drive A
        int     0x13
        mov     [status], ah            ; AH = returned status
        sbb     bp, bp                  ; bp = 0xFFFF if CF set, else 0

        jc      .fail

        ; The call succeeded. Confirm the buffer is still all sentinel: a verify
        ; transfer stores nothing, so any changed byte means the sector was
        ; written into memory and the DMA verify type was ignored.
        mov     si, buffer
        mov     cx, 512
.scan:
        lodsb
        cmp     al, 0xE5
        jne     .clobbered
        loop    .scan

        mov     si, msg_pass
        call    puts
        mov     al, 0x0A
        call    putc
        jmp     .done

.clobbered:
        mov     byte [status], 0xDA     ; success but buffer overwritten
        jmp     .fail

.fail:
        mov     si, msg_fail
        call    puts
        mov     al, ' '
        call    putc
        mov     al, [status]            ; the AH status byte
        call    puthex8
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

; puthex8: write AL as two hex digits to 0xE9
puthex8:
        push    ax
        push    cx
        mov     cx, 2
.digit:
        rol     al, 4                   ; high nibble first
        push    ax
        and     al, 0x0F
        add     al, '0'
        cmp     al, '9'
        jbe     .emit
        add     al, 7                   ; 'A'..'F'
.emit:
        call    putc
        pop     ax
        loop    .digit
        pop     cx
        pop     ax
        ret

msg_pass:   db 'VRFY04PASS', 0
msg_fail:   db 'VRFY04FAIL', 0

status:     db 0
buffer:     times 512 db 0
