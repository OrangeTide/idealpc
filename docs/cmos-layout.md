# ideal-bios CMOS layout

The MC146818 CMOS holds the machine configuration and the battery-backed clock.
Three parties share this layout and must agree on it:

- The emulator (`cmos.c`) seeds a valid CMOS at power-on and keeps the clock
  tracking host time.
- The host CMOS utility and, later, the in-ROM Setup write configuration.
- The BIOS reads and validates it at POST and serves it through INT 1Ah.

This document is the single source of truth for all three. It matches idealpc's
`cmos.c` as built, so our BIOS reads what the emulator writes without a
per-ROM accommodation. Values are the ones `cmos.c` uses today.

## Access

- Port 70h: index register, write-only. Low 7 bits select the CMOS byte. Bit 7
  is the NMI disable (1 disables NMI). A read of 70h returns FFh.
- Port 71h: data register. Reads and writes the selected byte. Status D (0Dh) is
  read-only. The index auto-select does not auto-increment.
- Reading Status A (0Ah) returns a cycling update-in-progress (UIP) bit: the
  emulator raises bit 7 briefly then clears it, so a POST loop that waits for UIP
  to go high then low always completes. Our POST must use that wait, not a fixed
  delay.
- Clock registers 00h-09h reflect host time on read (unless Status B bit 7, the
  SET bit, is set). Do not expect written clock values to persist.

## Register map

"CS" marks bytes inside the checksum range (10h-2Dh). "Writer" is who owns the
value: EMU = emulator seed, SETUP = host utility or in-ROM Setup, BIOS = written
by our BIOS at runtime.

| Offset | Name | Meaning | CS | Writer |
|---|---|---|---|---|
| 00h | RTC seconds | BCD, from host time | | EMU |
| 01h | Alarm seconds | | | SETUP |
| 02h | RTC minutes | BCD | | EMU |
| 03h | Alarm minutes | | | SETUP |
| 04h | RTC hours | BCD, 24-hour | | EMU |
| 05h | Alarm hours | | | SETUP |
| 06h | Day of week | BCD, 1=Sunday | | EMU |
| 07h | Day of month | BCD | | EMU |
| 08h | Month | BCD | | EMU |
| 09h | Year | BCD, two digits | | EMU |
| 0Ah | Status A | 26h: oscillator on, rate bits; bit 7 UIP cycles on read | | EMU |
| 0Bh | Status B | 02h: 24-hour, BCD, no interrupts | | EMU/BIOS |
| 0Ch | Status C | read-only interrupt flags, 00h | | EMU |
| 0Dh | Status D | bit 7 = valid RAM and battery good (80h) | | EMU |
| 0Eh | Diagnostic status | POST error flags, 00h = no errors | | BIOS |
| 0Fh | Shutdown status | 286 reset dispatch code (see below) | | BIOS |
| 10h | Floppy types | hi nibble A, lo nibble B (see below) | CS | EMU/SETUP |
| 11h | Config signature | bits 7:6 = 01 marks configured (40h) | CS | EMU/SETUP |
| 12h | Fixed-disk types | hi nibble C:, lo nibble D: (see below) | CS | EMU/SETUP |
| 13h | reserved | 00h | CS | |
| 14h | Equipment byte | display, floppy count, floppy present (see below) | CS | EMU/SETUP |
| 15h-16h | Base memory KB | word, little-endian (640 = 0280h) | CS | EMU |
| 17h-18h | Extended memory KB | word, Setup-configured value | CS | EMU/SETUP |
| 19h | Drive 0 ext type | 47 when 12h C: nibble = Fh | CS | EMU/SETUP |
| 1Ah | Drive 1 ext type | 48 when 12h D: nibble = Fh | CS | EMU/SETUP |
| 1Bh-23h | Drive 0 geometry | 9-byte user-defined table (see below) | CS | EMU/SETUP |
| 24h-2Ch | Drive 1 geometry | 9-byte user-defined table | CS | EMU/SETUP |
| 2Dh | reserved | 00h | CS | |
| 2Eh | Checksum high | high byte of the 10h-2Dh sum | | writer |
| 2Fh | Checksum low | low byte of the 10h-2Dh sum | | writer |
| 30h-31h | Extended memory KB | word, POST-sized copy (mirrors 17h/18h) | | EMU |
| 32h | Century | BCD century. NOT maintained by the emulator today (gap) | | SETUP/BIOS |
| 33h-7Fh | free / reserved | available; we define no vendor-private area | | |

## Checksum

A 16-bit unsigned sum of bytes 10h through 2Dh, inclusive. Stored big-endian:
high byte at 2Eh, low byte at 2Fh. Every writer recomputes it after any change
in range. Our BIOS validates it at POST and, on mismatch, loads defaults and
reports "CMOS checksum error".

Note: this 10h-2Dh range is idealpc's convention, not the classic IBM 10h-20h
range. Because the emulator, the host utility, the in-ROM Setup, and the BIOS
all use the same range, the choice is internally consistent. **DECIDED:** all
ideal-bios components use 10h-2Dh. 17h/18h are inside the range and covered;
30h/31h are outside and not covered.

## Equipment byte (14h)

| Bits | Meaning |
|---|---|
| 7:6 | Number of floppy drives minus one (00 = one drive) |
| 5:4 | Display: 00 = EGA/VGA (deferred to option ROM), 10 = 80x25 color, 11 = 80x25 mono |
| 3:2 | reserved (0) |
| 1 | reserved (math coprocessor on some ATs; idealpc leaves 0) |
| 0 | Floppy drive(s) installed (1 = yes) |

**DECIDED convention:** bit 0 means "floppy installed" (clear it when diskless).
This is the non-AMI convention. The emulator's `cmos_detect_equip` only switches
to the AMI "bit 0 always set" rule for a ROM containing "American Megatrends",
so our BIOS, which carries no such string, gets the floppy-installed meaning.
The default seed is 31h (mono, one floppy, floppy present).

The CMOS equipment byte is not the same as the BDA equipment word at 0040:0010
that INT 11h returns. POST builds the BDA word partly from this byte and partly
from detection.

## Floppy types (10h)

High nibble is drive A, low nibble drive B.

| Value | Drive |
|---|---|
| 0 | none |
| 1 | 360 KB 5.25" |
| 2 | 1.2 MB 5.25" |
| 3 | 720 KB 3.5" |
| 4 | 1.44 MB 3.5" |

The emulator sets this to match the inserted images (`cmos_set_floppy`), and
clears a drive's nibble when no image is present so POST does not stall booting
an empty A:.

## Fixed-disk types (12h, 19h/1Ah, 1Bh/24h)

High nibble is drive C:, low nibble drive D:.

- Nibble 1-14: a standard AT drive type. Geometry comes from the BIOS fixed-disk
  parameter table for that type.
- Nibble Fh: a user-defined drive. The extended type byte (19h for C:, 1Ah for
  D:) holds 47 or 48, and the 9-byte geometry table holds the parameters.

User-defined geometry table (1Bh for drive 0, 24h for drive 1), 9 bytes:

| Offset | Field |
|---|---|
| +0 | Cylinders, low byte |
| +1 | Cylinders, high byte |
| +2 | Heads |
| +3 | Write precompensation cylinder, low (FFh = none) |
| +4 | Write precompensation cylinder, high |
| +5 | Control byte (C8h when heads > 8, else 00h) |
| +6 | Landing zone cylinder, low |
| +7 | Landing zone cylinder, high |
| +8 | Sectors per track |

Our BIOS fixed-disk INT 13h and the INT 41h/46h parameter-table pointers read
geometry from the standard type table for nibbles 1-14, and from this user table
when the nibble is Fh.

## Shutdown status (0Fh), 286 reset dispatch

On the 286 there is no instruction to leave protected mode, so the BIOS returns
to real mode by resetting the CPU through the 8042 and reading this byte at the
reset entry to decide how to resume. The codes our BIOS uses:

| Code | Meaning |
|---|---|
| 00h | Normal power-on. Run full POST. |
| 05h | Reset, send EOIs, far jump through 0040:0067. |
| 09h | Return from INT 15h AH=87h block move. |
| 0Ah | Far jump through 0040:0067 without EOIs (mode-switch return). |

The emulator seeds 00h. Our BIOS writes the right code before triggering the
reset in the INT 15h 87h/89h paths, then clears it to 00h after dispatch.

## Status registers

| Reg | Seed | Meaning |
|---|---|---|
| A (0Ah) | 26h | Oscillator enabled (bits 6:4 = 010), rate (bits 3:0 = 0110). Bit 7 UIP cycles on read. |
| B (0Bh) | 02h | Bit 1 = 24-hour mode, bit 2 = 0 so time is BCD. Interrupt-enable bits 0. |
| C (0Ch) | 00h | Read-only interrupt flags. |
| D (0Dh) | 80h | Bit 7 = valid RAM and battery good. |

## Open items and gaps

- **Century (32h) is not maintained by the emulator.** INT 1Ah AH=04h should
  return a century byte. Decide whether the host utility and Setup write 32h and
  our BIOS keeps it, or the BIOS derives the century from the two-digit year.
  Tracked in `ideal-bios.md`.
- **Config signature (11h).** The emulator seeds bits 7:6 = 01. Decide whether
  our BIOS treats that as its "configured" marker (in addition to the checksum)
  or ignores it. Recommended: rely on the checksum and Status D, and keep 11h
  only for compatibility with the seeded value.
