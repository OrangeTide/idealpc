# BIOS interface matrix: IBM PC/AT vs Quadtel 3.05.01

This compares the interfaces the Quadtel Enhanced 286 BIOS provides (from
`quadtel-bios-scope.md`) against the IBM PC/AT (5170) baseline and the later
AT and PS/2 era additions that became de-facto standards. It exists to show
where Quadtel is a plain AT, where it adds vendor extensions, and where it
lacks interfaces that later software came to expect. Use it with
`ideal-bios.md` to decide what idealpc's own BIOS must implement.

All five local reference ROMs in `bios/` (IBM-class AMI, Award, Phoenix A286,
and Quadtel) are 5170-class system BIOSes and implement the same AT baseline.
idealpc boots on any of them. The comparison below therefore treats "IBM 5170"
as the shared baseline that all of them meet.

## Legend

- **Yes**: present and standard.
- **No**: not present.
- **Later**: not in the original 1984 5170 ROM; added in a later AT revision
  or the PS/2 line, then widely copied.
- **(unconf.)**: the Quadtel column entry comes from a comment in the
  disassembly, not confirmed by reading code. See the gaps in
  `quadtel-bios-scope.md` section 8.

## INT 15h system services

| AH | Function | IBM 5170 (1984) | Later AT / PS/2 | Quadtel 3.05.01 |
|---|---|---|---|---|
| 4Fh | Keyboard intercept hook | Yes | Yes | Yes (called from INT 09h) |
| 80h | Device open | Yes | Yes | Yes (no-op) |
| 81h | Device close | Yes | Yes | Yes (no-op) |
| 82h | Program termination | Yes | Yes | Yes (no-op) |
| 83h | Event wait (set/cancel) | Yes | Yes | Yes |
| 84h | Read joystick | Yes | Yes | Yes (port 201h) |
| 85h | SysReq key pressed/released | Yes | Yes | Yes (no-op success) |
| 86h | Wait (microseconds) | Yes | Yes | Yes |
| 87h | Move block to extended memory | Yes | Yes | Yes (8042 A20 gating) |
| 88h | Extended memory size (KB) | Yes | Yes | Yes (from CMOS 30h/31h) |
| 89h | Switch to protected mode | Yes | Yes | Yes (builds descriptors) |
| 8Ah-8Fh | Reserved | undefined | undefined | Return CF set |
| 90h | Device busy hook | Yes | Yes | Yes (default success) |
| 91h | Interrupt complete hook | Yes | Yes | Yes (default return) |
| C0h | Get system configuration pointer | No | Later (AT mdl 339, 1/1986+) | Yes (unconf.) |
| C1h | Get extended BIOS data area segment | No | Later (PS/2) | No |
| C2h | PS/2 pointing device (mouse) | No | Later (PS/2) | No |
| 24h | A20 gate control (AL=00-03) | No | Later (1990s / PS/2 era) | No (confirmed absent) |
| 53h | APM power management | No | Later (1993+) | No |

## INT 16h keyboard services

| AH | Function | IBM 5170 (1984) | Later AT / PS/2 | Quadtel 3.05.01 |
|---|---|---|---|---|
| 00h | Read key (84-key) | Yes | Yes | Yes |
| 01h | Peek key | Yes | Yes | Yes |
| 02h | Shift status | Yes | Yes | Yes |
| 03h | Set typematic rate and delay | Yes | Yes | Yes |
| 05h | Push keystroke into buffer | No | Later (enhanced kbd) | Yes |
| 09h | Get keyboard functionality | No | Later (enhanced kbd) | Not seen |
| 10h | Read key (enhanced, 101/102-key) | No | Later (enhanced kbd) | Not confirmed (unconf.) |
| 11h | Peek key (enhanced) | No | Later (enhanced kbd) | Not confirmed (unconf.) |
| 12h | Extended shift status | No | Later (enhanced kbd) | Not confirmed (unconf.) |

The enhanced functions (05h, 09h, 10h-12h) arrived with the 101-key keyboard
on later AT models. Software detects them through AH=09h bit 5. Quadtel
provides 05h; whether it provides 10h-12h is unconfirmed.

## INT 13h disk services

Quadtel implements the full AT floppy and fixed-disk set. The IBM 5170 baseline
is the same. No entry here is a Quadtel extension or a Quadtel gap.

| Area | Functions | IBM 5170 | Quadtel 3.05.01 |
|---|---|---|---|
| Diskette | AH=00-05, 08, 15-18 | Yes | Yes |
| Fixed disk | AH=00-05, 08-14, 19, 0A-0D | Yes | Yes |
| INT 40h diskette revector | Yes | Yes | Yes |
| EDD extensions (AH=41h+, LBA) | No | No (1994+, out of era) | No |

## Other software interrupts

| INT | IBM 5170 | Quadtel 3.05.01 | Notes |
|---|---|---|---|
| 05h print screen | Yes | Yes | Legacy fixed entry at F000:FF54. |
| 08h timer (IRQ0) | Yes | Yes | 18.2 Hz tick, midnight rollover. |
| 09h keyboard (IRQ1) | Yes | Yes | Translate and queue; calls 4Fh/85h. |
| 0Eh diskette (IRQ6) | Yes | Yes | Completion flag. |
| 10h video | Yes | Yes | Standard AH=00-13h; no VESA (out of era). |
| 11h equipment | Yes | Yes | From BDA 40:10. |
| 12h memory size | Yes | Yes | From BDA 40:13. |
| 14h serial | Yes | Yes | AH=00-03. |
| 17h printer | Yes | Yes | AH=00-02. |
| 18h ROM BASIC | Yes (cassette BASIC) | Stub | No IBM BASIC in clones; IRET stub. |
| 19h bootstrap | Yes | Yes | Floppy then fixed disk; boot signature. |
| 1Ah RTC | Yes | Yes | AH=00-07. |
| 1Bh/1Ch | Yes | Stub | User hooks, IRET stubs. |
| 1Dh/1Eh/1Fh | Yes | Yes/Yes/zero | Video, diskette, graphics-font table pointers. |
| 70h-77h (IRQ8-15) | Yes | Yes | RTC, NPX (IRQ13), fixed disk (IRQ14). |

## Hardware, BDA, and CMOS conformance (summary)

At the hardware and data-structure level Quadtel is a plain AT. These are facts
dictated by the 5170 hardware, so Quadtel, IBM, AMI, Award, and Phoenix all
match. The matrix here is only the divergences worth noting.

| Area | IBM 5170 baseline | Quadtel divergence |
|---|---|---|
| I/O ports (PIC, PIT, 8042, RTC, DMA, FDC, HDC, UART, LPT, video) | Standard AT map | None. Same ports. |
| A20 control | Through 8042 output port | Same (no INT 15h 24h service). |
| BDA at 0040:0000 | Standard IBM AT layout | Standard, plus ROM-private use of 40:67, 40:69, 40:8B, 40:97. |
| CMOS 00h-33h | Standard AT assignments | Standard for 00h-1Ah, 2Fh, 30h-33h. |
| CMOS private area | n/a | Quadtel config and feature bytes at 90h-AEh and others. |
| Fixed-disk type table | 47 types, 16-byte records | Same format and count. |
| Built-in Setup / Format | IBM: separate diagnostic diskette | Quadtel: built into ROM (vendor-specific). |
| Extra chipset ports | n/a | Board ports 88h, 8Ch/8Dh, 8Fh (vendor-specific). |

## What this means for idealpc's BIOS

- The AT baseline (every "Yes" in the IBM 5170 column) is the real
  compatibility target. It is a closed, well-documented set.
- Quadtel adds no interface idealpc must copy. Its extras (built-in Setup and
  Format, the private CMOS area, the extra chipset ports) are vendor code. We
  write our own Setup (host utility first, in-ROM Setup later) rather than copy
  Quadtel's, and we use the standard CMOS bytes only. See `ideal-bios.md`.
- Three "Later" interfaces sit above the strict 5170 baseline. We implement all
  three because they are small and some DOS-era software expects them:
  INT 16h enhanced keyboard (09h, 10h-12h), INT 15h C0h system configuration,
  and INT 15h 24h A20 control. Note the reference Quadtel ROM itself does not
  provide INT 15h 24h, so here idealpc's BIOS goes one step past the reference.
- Out of era and out of scope: VESA BIOS Extensions, INT 13h EDD/LBA, APM,
  Plug and Play, and PS/2 mouse (INT 15h C2h).

## Sources

Historical function origins were checked against public references:

- Phoenix, [System BIOS for IBM PC/XT/AT Computers and Compatibles](https://vtda.org/books/Computing/Programming/SystemBIOSforIBMPC_XT_ATComputersandCompatibles_Phoenix.pdf) (2nd ed.), the canonical interface reference.
- [Ralf Brown's Interrupt List](https://fd.lod.bz/rbil/interrup/bios/index.html), for per-function machine applicability (for example INT 15h C0h on "AT mdl 3x9" and later).
- [IBM PS/2 and PC BIOS Interface Technical Reference, April 1987](http://bitsavers.trailing-edge.com/pdf/ibm/pc/ps2/PS2_and_PC_BIOS_Interface_Technical_Reference_Apr87.pdf).
- [INT 16H](https://en.wikipedia.org/wiki/INT_16H) and [A20 line](https://wiki.osdev.org/A20) for the enhanced-keyboard and A20-service history.

The Quadtel column is from `quadtel-bios-scope.md`, a factual inventory of the
Quadtel disassembly. Entries marked (unconf.) are noted as unverified there.
