# Quadtel Enhanced 286 BIOS: interface inventory

## 1. Purpose and scope

This is a factual interface inventory of the Quadtel Enhanced 286 BIOS (version 3.05.01, 64 KB at F000). It exists to scope idealpc's own fresh BIOS. It records which hardware ports, software interrupts, memory structures, and boot steps the ROM depends on. It does not describe how the ROM implements them, and it does not reproduce any Quadtel code, text, or screen design. Items marked "Quadtel-specific" are out of scope.

Sources: `pacbios/NOTES.md`, `pacbios/PLAN.md`, and a read of the port, interrupt, and data-table comments in `pacbios/src/at286/bios.asm`. Where a fact could not be confirmed from those sources, it is marked "unconfirmed".

## 2. Hardware touched

| Device | Chip / interface | Ports used | What the ROM does with it |
|---|---|---|---|
| Master PIC | 8259A | 20h, 21h | ICW1-4 init (vector base, cascade, 8086 mode), IRQ mask (OCW1), EOI (20h), in-service read (OCW3). |
| Slave PIC | 8259A | A0h, A1h | Same role for IRQ8-15. Cascade on IRQ2. Mask bit 5 enables IRQ13 (NPX). |
| Timer | 8254 PIT | 40h-42h data, 43h control | Ch0 mode 3 (BIOS tick), ch1 mode 2 (DRAM refresh rate), ch2 mode 3 (speaker tone and delay timing), ch2 counter latch. |
| Keyboard controller | 8042 | 60h data, 64h status/command | Self-test, command byte, port reads and writes, keyboard reset and ID sequence through 60h, enable keyboard (AEh), CPU reset pulse (command FEh on 64h), write output port (D1h) for A20 gating in the INT 15h block move path. |
| A20 gate | 8042 output port (via 64h/60h) | 64h, 60h | Enabled through the 8042 output port in INT 15h 87h. No INT 15h 24h A20 service exists (see section 3). |
| System control (PPI B) | 8255 style port B | 61h | Speaker gate and data, timer 2 gate, parity error latch clear, refresh toggle bit read in the memory test and timer tests. |
| CMOS / RTC | MC146818 | 70h index, 71h data | Index and data for time, date, alarm, status registers, and BIOS-private CMOS bytes (section 4.3). NMI is gated through bit 7 of the index write. |
| DMA 1 | 8237A | 00h-0Fh, 81h, 8Fh | Master clear (0Dh), command (08h), mode (0Bh), clear byte pointer (0Ch), mask/unmask (0Ah), address and count (00h-07h), page register (81h). Used for the diskette transfer and POST DMA tests. |
| DMA 2 | 8237A | 0C0h-0DEh (word-spaced) | Command (0D0h), clear mask (0D2h), mode (0D6h), master clear (0DAh). Used during POST DMA register tests. |
| DMA page high bits | chipset | 8Ch, 8Dh | Cleared to zero during setup. The source comment treats these as the high-page registers for channels 4-7 (unconfirmed for this board). |
| Post diagnostic port | none | 80h | Write-only POST checkpoint byte. Also written for an error diagnostic in the exception path. Standard convention. |
| Math coprocessor | 80287 | F0h, F1h | F0h clears the busy latch, F1h resets the coprocessor. |
| Chipset register | board-specific | 88h | Read in the exception path to identify the latched interrupt source, and written during protected-mode test setup. Quadtel-specific (not in IBM AT). |
| Chipset register | board-specific | 8Fh | Written in the protected-mode reset path and POST tests (exact role unconfirmed). |
| Monochrome/CGA mode | MC6845 CRTC | 3B8h, 3D8h (mode control), 3B4h/3B5h, 3D4h/3D5h (CRTC index/data), 3BAh, 3DAh (status/retrace) | Mode and CRTC programming for mode set, cursor, page, retrace polling, light pen latch reset. |
| VGA / EGA registers | VGA | 3C0h-3CFh (attribute, sequencer, DAC, misc, graphics), 3C2h, 3C4h-3C9h, 3CAh, 3CCh, 3CEh, 3CFh | Used only by the VGA init path (F3A4-F690 region): DAC load, attribute init, sequencer and graphics registers. The EGA/VGA probe in INT 10h AH=12h BL=10h is called by Setup. |
| Floppy controller | NEC 765 class | 3F0h-3F7h | 3F2h digital output (reset line, motor select, DMA gate), 3F4h main status, 3F5h data FIFO, 3F7h disk change line (read) and rate select (write). |
| Hard disk controller | WD1003 task file | 1F0h-1F7h (data, error/feature, sector count, LBA low/mid/high, drive/head, status/command), 3F6h device control and alternate status | Command issue, sector transfer, status poll, recalibrate, seek, format, diagnostic, park heads. Port base is 1F0h for the primary controller. |
| Serial UART | 8250 / 16450 | Base from BDA (40:00 through 40:06), offsets 0-6 | Divisor latch set and line control, transmit and receive, line and modem status. Base address is read from BDA at run time. |
| Parallel port | LPT | Base from BDA (40:08 through 40:0E), data at base, status at base+1, control at base+2 (standard convention) | Printer output, status poll, printer device wait via INT 15h. |
| Game port | joystick | 201h | Read four button bits and axis timing (INT 15h 84h). |
| PC speaker | PPI port B and 8254 ch2 | 61h bits 0-1, 42h | Click and tone generation. |
| Keyboard data | 8042 | 60h | Scancode read in INT 09h and during the POST keyboard test. |
| Interrupt controller ports | 8259A | 20h, 21h, A0h, A1h | See above. |

Not touched, or not confirmed as touched:
- The secondary serial ports (2F8h, 3E8h) are not hard-coded. Their bases come only from the BDA table. The value 3E8h appears in the source only as a millisecond-to-microsecond multiplier in the wait routine.
- No sound card, mouse, network, or second timer device is touched beyond the speaker.
- CPU-side state used: MSW (smsw/lmsw), GDT and IDT loads, and the shutdown-reset path for protected mode.

## 3. Software interrupt services implemented

The ROM installs vectors for every service listed below. The only exceptions are INT 1Fh, which is zero at boot, and INT 18h, 1Bh, and 1Ch, which point to a do-nothing IRET stub.

| INT | Purpose | Subfunctions and notes |
|---|---|---|
| 05h | Print screen | Fixed entry at F000:FF54 kept for software that calls the legacy address. |
| 08h | Timer tick (IRQ0) | Increments the BDA tick count and handles the midnight rollover. |
| 09h | Keyboard (IRQ1) | Reads scancode from 60h, runs the translation stages, updates BDA shift state, and queues the key. Calls INT 15h 4Fh (scan-code hook) and 85h (SysReq) as part of the chain. Multi-stage table driven (not described further). |
| 0Eh | Diskette (IRQ6) | Completion flag set for INT 13h operations. |
| 10h | Video | AH=00 set mode; 01 cursor shape; 02 cursor position; 03 read cursor; 04 light pen; 05 active page; 06 and 07 scroll up and down; 08 read char and attr; 09 write char and attr; 0Ah write char only; 0Bh palette/border; 0Ch write pixel; 0Dh read pixel; 0Eh teletype; 0Fh get mode; 12h EGA/VGA info and alternate select (BL=10h probe). 13h write string. Font data for codes 80h and up comes from the INT 1Fh table when set. |
| 11h | Equipment list | Returns the BDA equipment word. |
| 12h | Memory size | Returns base memory KB from BDA 40:13. |
| 13h | Disk services | Router at BFFA chooses diskette or fixed disk. Diskette AH=00 reset, 01 status, 02 read, 03 write, 04 verify, 05 format track, 08 drive params, 15 disk type, 16 change line, 17 set DASD type for format, 18 set media type for format. Fixed disk AH=00/0D reset, 01 status, 02/0A read, 03/0B write, 04 verify, 05 format, 08 params, 09 set params, 10 ready, 11/0C recalibrate and seek, 14 diagnostic, 15 disk type, 19 park. Fixed-disk INT 40h holds the previous (diskette) handler. |
| 14h | Serial | AH=00 init, 01 send, 02 receive, 03 line and modem status. |
| 15h | System services | AH=80h device open (no-op), 81h close (no-op), 82h program termination (no-op), 83h event wait (AL=0 sets a wait on CX:DX microseconds), 84h joystick (DX=0 buttons, DX=1 axes), 85h SysReq key (no-op success), 86h microsecond wait, 87h block move to extended memory (uses 8042 A20 gating), 88h extended memory size in KB (from CMOS 30h/31h), 89h enter protected mode (builds descriptors from caller data), 8Ah through 8Fh unsupported (CF set), 90h device busy hook (default success), 91h interrupt complete hook (default return). AH=C0h returns the system configuration pointer per a source comment (unconfirmed by reading the code). The INT 15h A20 function group (AX=2400h through 2403h) is not in the dispatch table, so it is not implemented. |
| 16h | Keyboard | Helpers and dispatch show AH=00 read, 01 peek, 02 shift status, 03 typematic set, 05 push key. Enhanced keyboard functions (10h-12h) are not confirmed. |
| 17h | Printer (LPT1) | AH=00 print, 01 init, 02 status. Uses the INT 15h 90FEh device-busy hook for waiting. |
| 18h | ROM BASIC / boot failure | Points to an IRET stub. Boot failure in INT 19h calls INT 18h and then prints a boot prompt. |
| 19h | Bootstrap loader | Reads boot sector from diskette A, then fixed disk 80h, with retries, and jumps to 0000:7C00 on success. See section 5. |
| 1Ah | Time of day (RTC) | AH=00 read tick count, 01 set tick count, 02 read RTC time, 03 set RTC time, 04 read RTC date, 05 set RTC date, 06 set alarm, 07 reset alarm. |
| 1Bh | Ctrl-Break | IRET stub. |
| 1Ch | User timer tick | IRET stub (user hook). |
| 1Dh | Video parameter table | Data pointer at F000:F0A4 (standard vector). |
| 1Eh | Diskette parameter table | Data pointer at F000:EFC7 (standard vector). Also temporarily replaced during floppy format (media type). |
| 1Fh | Graphics font | Pointer starts zero. Set by software, used for codes 80h and up in graphics modes. |
| 40h | Former diskette vector | Holds the original INT 13h diskette handler so the router can reach it. |
| 41h | Fixed disk 0 parameter table | Vector points at the ROM table for drive type of drive 0. |
| 46h | Fixed disk 1 parameter table | Vector points at the ROM table for drive type of drive 1. |
| 70h | IRQ8 real-time clock | Standard RTC interrupt. |
| 71h-77h | IRQ9-15 | IRQ9 redirected to IRQ2 handler. IRQ13 is the NPX error (npx_int). IRQ14 (INT 76h) is the fixed-disk completion handler. The others point at a default handler. |

Flagged as non-standard or Quadtel-specific:
- INT 15h AH=8Ah through 8Fh are reserved here and return CF set (standard IBM AT leaves these undefined). This is consistent with the standard but worth confirming.
- INT 15h 4Fh and 85h hooks are called from INT 09h (standard AT convention).
- The 88h latch read in the exception path is a board-specific register.
- The INT 13h fixed-disk INT 40h arrangement is standard IBM AT practice.

## 4. Memory map and data structures

### 4.1 Address map

| Range | Use |
|---|---|
| 0000:0000-0000:03FF | Interrupt vector table. POST writes the table from the offset tables at F000:FEE3 (INT 00-0Fh), F000:FF03 (INT 10-1Fh), and F000:FF23 (INT 70-77h). |
| 0000:0400-0000:04FF | BIOS data area (BDA). |
| 0000:0500-0000:7BFF | Free for DOS and applications. |
| 0000:7C00-0000:7DFF | Boot sector load address. |
| 0000:7E00 and up | Free. |
| C000:0000-C800:0000 | Option ROM scan area (2 KB steps). Video option ROM signature AA55h at C000 with checksum validation. |
| E000:0000-E000:FFFF (approx.) | Fixed-disk tables at E401 and other data. Diskette media parameter tables and other BIOS data. |
| F000:0000-F000:FFFF | BIOS ROM. Reset vector at F000:FFF0 (far jump to POST entry). Date string at FFF5 ("03/30/90" in the ROM). Model byte at FFFE. Checksum byte at FFFF. |

The ROM also places the Setup and Format utility at 0000-55AB (in the image). This is Quadtel-specific.

### 4.2 BDA fields the ROM accesses

Field meanings are the standard IBM AT layout. Offsets confirmed in the ROM source are marked with a dagger (see the caveat below).

| Offset (40:xx) | Meaning |
|---|---|
| 00h-07h | COM1-COM4 base port addresses (4 words). Confirmed: serial code uses 40:00 and 40:7C. |
| 08h-0Fh | LPT1-LPT4 base port addresses (4 words). Confirmed: printer code uses 40:08. |
| 10h | Equipment word. Confirmed. |
| 12h | Manufacturing and POST scratch byte. |
| 13h | Base memory size in KB (word). Confirmed. |
| 15h-16h | IPL and error scratch. Confirmed (bit clear in boot path). |
| 17h | Keyboard shift flags 1. Confirmed. |
| 18h | Keyboard shift flags 2. Confirmed. |
| 19h | Alt-numpad accumulator. |
| 1Ah-1Eh | Keyboard buffer head, tail, and buffer (16 words). |
| 3Eh | Diskette recalibrate status. |
| 3Fh-40h | Diskette motor status and motor timeout. |
| 41h-48h | Diskette controller status and results (42h is read by the INT 13h status mapping). |
| 49h | Video mode. |
| 4Ah | Screen columns. |
| 4Ch | Regen buffer length. |
| 4Eh | Page start offset. |
| 50h-5Fh | Cursor position per page (8 pages). |
| 60h | Cursor shape (start and end). |
| 62h | Active page. |
| 63h | CRTC base port (3B4h or 3D4h). |
| 65h | Mode control register copy. |
| 66h | Palette register copy. |
| 67h-6Ah | Reset/wait far pointer word. The ROM also uses 40:67 and 40:69 for extended memory KB (ROM-private use, see caveat). |
| 6Ch-6Fh | Timer tick count (dword). |
| 70h | Timer overflow flag. |
| 71h | Break flag. |
| 72h | Reset flag: 1234h = warm boot. The POST skips tests on this value. |
| 74h | Last fixed-disk status. |
| 75h | Fixed-disk count. The INT 13h vector check and boot path read it. |
| 76h-77h | Fixed-disk control and port offset. |
| 78h-7Bh | LPT timeouts (the ROM reads 40:78 for printer timing). |
| 7Ch-7Fh | COM timeouts (the ROM reads 40:7C for serial timing). |
| 80h-83h | Keyboard buffer start and end offsets. |
| 84h | Rows minus one. |
| 85h-86h | Character height and screen size. |
| 87h | Video control byte. |
| 88h | Video switches. |
| 89h | Video mode options. |
| 8Ah | Display combination code. |
| 8Bh | Standard: diskette data rate. The ROM comment describes it as a CMOS drive-type cache (ROM-private use). |
| 8Eh | Fixed disk controller reserved. |
| 90h-97h | Media state per drive (40:90), keyboard flags (40:96), and 40:97 used for ROM-private flags. |

Caveat: the BDA table above is the IBM AT standard layout. Only some entries (equipment, memory size, keyboard shift state, timer, warm-boot flag, fixed-disk count, COM and LPT timeouts, screen columns) were checked against the code paths. The rest were not individually verified. The 40:67, 40:69, 40:8B, and 40:97 uses in the ROM are ROM-private and differ from the standard. An idealpc BIOS should use the standard meanings, and only keep a Quadtel-style use if a DOS program depends on it.

### 4.3 CMOS register map

The ROM uses the standard IBM AT CMOS assignments and adds BIOS-private bytes.

| CMOS index | Use | Standard? |
|---|---|---|
| 00h-09h | RTC seconds, alarm seconds, minutes, alarm minutes, hours, alarm hours, weekday, day, month, year | Standard |
| 0Ah-0Dh | RTC status A-D | Standard (0Ah periodic rate normalized, 0Bh read and write, 0Ch read by IRQ8 path, 0Dh valid RAM) |
| 0Eh | Diagnostic status byte. Standard bits: 7 battery, 6 checksum, 4 config mismatch, 3 memory mismatch. The ROM tests and sets bits 2-4 and 6-7. | Standard byte, bit use partly Quadtel-specific |
| 0Fh | Shutdown status byte (reset reason) | Standard |
| 10h | Diskette drive types (high nibble A, low nibble B) | Standard |
| 12h | Fixed disk drive types (high nibble drive 0, low nibble drive 1; Fh = extended) | Standard |
| 14h | Equipment byte | Standard |
| 15h-16h | Base memory KB (word) | Standard |
| 17h-18h | Extended memory KB (word) | Standard |
| 19h | Drive 0 extended type (fixed disk) | Standard |
| 1Ah | Drive 1 extended type | Standard |
| 1Dh, 23h | Fixed-disk parameter base indices (drive 0, drive 1) | Quadtel-specific |
| 2Dh-2Eh | Quadtel config fields (2Eh checksum range is not confirmed) | Quadtel-specific |
| 2Fh | User-defined drive type marker (type 47) | Standard AT convention |
| 30h-31h | Extended memory KB (word, duplicate read by INT 15h 88h) | Standard |
| 32h | Century BCD | Standard |
| 33h | Information flags (bits 0-1 used by boot retry) | Standard |
| 36h-39h | Scratch memory size pairs | Quadtel-specific |
| 3Ch-3Dh | Word used by the Setup and POST cache logic | Quadtel-specific |
| 3Fh | Written before reset and restored in the shutdown path | Quadtel-specific |
| 8Eh | Diagnostic and config status | Quadtel-specific |
| 8Fh | Reset reason code (3 and 7 set by POST) | Quadtel-specific |
| 90h-AEh | Quadtel config and feature bytes, name signature (A9h/AAh), keyboard options (91h), CMOS A2h, ABh | Quadtel-specific |
| B3h, BEh, B6h, B0h | Cache/shadow notices and extended memory copies | Quadtel-specific |

The "Quadtel-specific" entries are the ROM's private configuration area. The fresh idealpc BIOS can choose its own CMOS layout for these, provided the standard bytes (00h-1Ah, 2Fh, 30h-33h) stay as IBM defines them.

### 4.4 Vector tables and fixed-disk parameter table

- POST writes INT 00-0Fh (16 entries from a table at FEE3), INT 10-1Fh (from FF03), and INT 70-77h (from FF23). Remaining vectors are set to the default handler at F000:F691.
- Fixed-disk install list (`hd_vec_tbl`): INT 13h goes to the router, INT 41h and INT 46h point at the parameter table, INT 76h goes to the IRQ14 handler.
- Fixed-disk parameter table at E401: 47 drive types (1-47), 16 bytes per record, indexed as base + (type-1) * 16. Type 47 is user-defined and taken from CMOS. The record fields follow the standard AT layout: cylinder count, heads, write precompensation cylinder, control byte, landing zone cylinder, and sectors per track. Field offsets were not checked byte by byte against the data; verify before relying on them.
- Diskette media parameter tables are indexed by CMOS drive type (table at 16112 in the source, data at F047-F380 region).
- Video parameter table (INT 1Dh) and diskette parameter table (INT 1Eh) are data at F0A4 and EFC7.

### 4.5 Option ROM and video scan

- POST scans C000:0000 through C800:0000 in 2 KB steps for the AA55h signature. Each valid ROM is checked by an 8-bit sum over its size field (512-byte blocks) and then initialized by a far call.
- The video card identity probe (sub_94C2 region) and the C000:0 signature check select between VGA and the 6845 path.
- Font data: 8x8 ROM font at roughly FA6E (per the INT 10h source comment). Code points below 80h come from this ROM font. Codes 80h and up come from the INT 1Fh table.

### 4.6 Keyboard scancode and translation tables

Scancode-to-ASCII and shift tables exist in the high ROM (around E809-E93D in the image) and in the INT 09h chain. Their contents are not described here. The format is standard: one table per shift state, with extended keys tracked by the INT 09h state machine.

## 5. POST and boot sequence

This is functional only. The ROM runs its tests in this order, reported by POST checkpoint bytes written to port 80h.

1. Reset vector at F000:FFF0 jumps to the POST entry at 93C4 in real mode. The entry checks whether this is a shutdown return (CMOS 0Fh) and whether the CPU is in protected mode.
2. CPU register test, then the 80287 coprocessor test and NPX error interrupt setup (before checkpoint 0A; see PLAN.md for the exact region).
3. Protected-mode block copy and shutdown reset path for memory tests (used only to enter protected mode for extended memory tests).
4. Base memory size and RAM pattern tests. Extended memory test (walking bit test over up to the CMOS-declared size).
5. ROM checksum (checkpoint 0A-10): sums the image and compares. DMA controller and timer tests. Timer 8254 setup (checkpoint 12-14): ch0, ch1 refresh, ch2.
6. DMA register programming and PIC init (checkpoint 16-1A). PIC masks set.
7. DRAM refresh toggle test (checkpoint 1C). Base 64 KB address and pattern test (checkpoint 1E).
8. 8042 keyboard controller test (checkpoint 22). CMOS validation and configuration checksum (checkpoint 24). Keyboard input port read into the equipment word (checkpoint 3C-40).
9. Build the interrupt vector table (checkpoint 42), copy INT 10h-1Fh and INT 00-0Fh tables from offset tables.
10. Display adapter type detection (checkpoint 44), video initialization and reconciliation (checkpoint 46).
11. Option ROM scan and RTC interrupt test (checkpoint 48).
12. Protected-mode descriptor test (checkpoint 4A). Real-mode re-entry and keyboard self-test (checkpoint 5A). Keyboard reset and IRQ1 test (checkpoint 5C). Key prompt and protected-mode re-verify (checkpoint 5E).
13. Base memory sizing (checkpoint 60, 62), extended memory sizing (checkpoint 66, 68), CMOS memory cross-check.
14. Accumulated error report (checkpoint 6C). Timer IRQ0 test (checkpoint 70). RTC update test and keyboard messages (checkpoint 72). Stuck key test (checkpoint 74).
15. Install IRQ vectors and the NPX test (checkpoint 76-78). Serial COM port detection (checkpoint 7A). Parallel LPT port detection (checkpoint 7C). BDA tables and interrupt unmask (checkpoint 7E).
16. Fixed-disk controller detection (checkpoint 80). Floppy controller detection and CMOS diagnostic (checkpoint 82-86). Option ROM scan and keyboard typematic (checkpoint 88).
17. Error prompt and final housekeeping (checkpoint 8A-8C). INT 19h bootstrap.

Notes:
- The boot path on a warm reset (BDA 40:72 = 1234h) skips the memory test and the keyboard self-test.
- A fixed-disk table is built from CMOS 12h and the extended type bytes before fixed-disk initialization.
- A Setup entry is available at the POST prompt. Setup is Quadtel-specific (section 6).

## 6. Quadtel-specific and out of scope

These exist in the ROM. They are Quadtel's own expression. idealpc's BIOS should not reproduce them, and idealpc configures the machine its own way.

- Built-in Setup utility (0000-53FF and the AT Setup descriptors around 3411-35EF). A form-driven configuration program with its own menu engine, field editors, and password and login screens.
- Built-in Format utility (18B5-2F00). A low-level format and surface-test program with its own bad-track table and UI.
- The packed 4-bit text engine and its decode tables (used for Setup and Format titles and labels). This is internal to Quadtel's UI.
- Quadtel config bytes in CMOS 90h-AEh, Quadtel extended-memory copies in CMOS B0h and B6h, and the 40:67 and 40:8B uses noted above.
- The INT 15h command dispatcher and CMOS config get/set handlers at CABE-D0F1 (Quadtel's internal interface to Setup).
- The 88h latch port read in the exception path and the 8Fh and 8Ch/8Dh chipset writes.
- Known defect: the Setup date field caps the year at 2010 (not a BIOS interface, not part of the idealpc scope).
- Known latent bug: the CMOS date validation checks the century from the wrong register (CMOS date validation routine, latent bug noted in NOTES.md).
- Three PATCH AREA scratch blocks at F000:FF62, FF8A, FFB2 (no-op hooks).

## 7. Scope recommendation for idealpc's BIOS

To be IBM 5170 (PC/AT) compatible, the fresh BIOS must provide the following interfaces.

MUST:
- Reset vector at F000:FFF0 with a far jump into POST, date string at FFF5, model byte FCh at FFFE, checksum byte at FFFF.
- PIC init and masks for 8259A master (20h/21h) and slave (A0h/A1h), cascade on IRQ2, vector base 08h and 70h.
- 8254 timer ch0 (tick at 18.2 Hz), ch1 (refresh), ch2 (speaker and delay timing), via ports 40h-43h.
- 8042 keyboard controller at 60h/64h, including command byte, self-test, reset (FEh), keyboard enable/disable, and A20 gate through the output port.
- 8237 DMA setup for diskette (ports 00h-0Fh and 81h-8Fh), with master clear and mode programming.
- CMOS/RTC at 70h/71h with standard indices 00h-1Ah, 2Fh, 30h-33h. Time and date services for INT 1Ah.
- INT 08h, 09h, 13h, 14h, 15h (including 87h, 88h, 89h), 16h, 17h, 19h, 1Ah, 1Dh, 1Eh, 40h, 41h, 46h, and 70h-77h as listed in section 3.
- BDA at 0040:0000 with the standard offsets listed in section 4.2, especially equipment word (10h), memory size (13h), keyboard buffer (1Ah-3Dh), video (49h-66h), timer (6Ch), and fixed-disk count (75h).
- Video services INT 10h with the standard subfunctions for text modes and the CGA/MDA/EGA register set used by those modes (3B4h/3D4h, 3B8h/3D8h, 3BAh/3DAh, 3C0h-3CFh).
- Fixed-disk task file at 1F0h-1F7h and 3F6h, with WD1003 compatible commands, and INT 13h fixed-disk services.
- Floppy controller at 3F0h-3F7h, with INT 13h diskette services and the diskette parameter table at INT 1Eh.
- Serial at COM ports via the BDA base table, and LPT via the BDA base table, with the INT 14h and 17h services.
- Standard fixed-disk type table (47 types, 16-byte records) and CMOS 12h drive type nibbles.
- Option ROM scan of C000:0000-C800:0000 with AA55h signature and checksum.
- POST checkpoint writes to port 80h (optional but useful for diagnostics).

SHOULD:
- INT 15h 24h A20 group (2400h-2403h). The ROM does not implement it, so software relying on it will not run on the reference board, but supporting it helps modern software.
- INT 15h C0h system configuration pointer, if idealpc wants to match the reference.
- INT 16h enhanced keyboard functions (10h-12h) for software that expects them.
- Standard warm-boot flag at 0040:0072 (1234h).
- Boot from floppy first, then fixed disk 80h, with the boot signature check at 1FEh.

OUT-OF-SCOPE:
- Built-in Setup and Format utilities.
- Packed-text UI engine and its decode tables.
- Quadtel config bytes in CMOS 90h-AEh and other Quadtel-private CMOS fields.
- Quadtel's 88h and 8Ch/8Dh chipset register uses, unless idealpc's chipset also needs them.
- Year-2010 setup limit and century validation quirk.
- PATCH AREA hooks.

## 8. Gaps and uncertainties

- INT 15h C0h behavior is taken from a source comment and was not verified by reading the code.
- INT 16h enhanced keyboard subfunctions (10h-12h) were not confirmed. The dispatch table layout was checked only partially.
- The 8Ch/8Dh and 8Fh chipset register roles are not confirmed. They are cleared or written in setup code, and the source comments describe them only as DMA page or reset-path writes.
- The LPT and COM register offsets beyond data and status (control and modem lines) are standard convention, not confirmed from every access.
- The fixed-disk parameter table record field offsets are the standard AT layout, not checked against the E401 bytes.
- The BDA entries marked "Confirmed" were checked by reading the code. Other BDA entries are the standard IBM AT layout and were not checked against the ROM.
- The 40:67 and 40:8B uses are noted as Quadtel-specific based on comments in the source. They were not re-verified.
- The CMOS indices 2Eh and the full checksum range were not confirmed.
- The option ROM signature scan ranges and checksum behavior are summarized from comments, not a full read of the scan code.
- The exact port-base table offsets (40:00 through 40:0E) are inferred from the serial and printer code paths.
- The keyboard scancode and translation tables were located but not decoded. Only their existence and layout are recorded here.
