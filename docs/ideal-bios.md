# ideal-bios: specification for idealpc's own system BIOS

A clean, freely licensed (UNLICENSE) system BIOS for the idealpc 286 emulator,
written to be IBM PC/AT (5170) compatible. This is the working specification.
We fill it out before writing code. Items are marked with a status so the
unfinished parts are visible.

Companion documents:
- `quadtel-bios-scope.md`: factual interface inventory of the Quadtel ROM.
- `bios-interface-matrix.md`: IBM AT vs Quadtel feature comparison.
- `cmos-layout.md`: the CMOS register layout shared by the emulator, the host
  utility, the in-ROM Setup, and the BIOS.

## Status markers

- **DECIDED**: settled, ready to implement.
- **PROPOSED**: a default choice with a recommendation, open to change.
- **OPEN**: a real decision not yet made.
- **SPIKE**: needs a throwaway experiment in idealpc to answer.
- **RESEARCH**: needs an external source to answer.

## Implementation status

Phase-1 bring-up is working: `bios/ideal/bios.asm` assembles with jwasm to the
64 KB `ideal-bios.bin`, and `idealpc --bios bios/ideal/ideal-bios.bin --fda <dos>`
boots FreeDOS to an interactive `A:\>` prompt (keyboard input works, and DIR and
other commands run, reading the disk through our INT 13h). Built with the `bios`
make target (gated on jwasm; the committed `.bin` is the fallback). POST
checkpoints go to port 80h and are echoed by `--debug=i`.

Implemented so far:
- Reset entry and POST checkpoints; 8259 PICs, 8254 timer (live 18.2 Hz tick),
  8042 keyboard interface enable.
- Interrupt vector table and the BIOS data area built from CMOS (equipment,
  memory size, video fields, cursor).
- INT 08h timer tick (with midnight rollover), INT 0Eh diskette IRQ completion
  flag, INT 70h real-time clock (IRQ8): reads register C to acknowledge the
  MC146818 and sends EOI to the slave and master PICs.
- INT 09h keyboard: the 8042 is programmed for set-2 to set-1 translation, and
  the handler tracks shift/ctrl/alt and the Caps/Num/Scroll locks, translates to
  ASCII, and fills the BDA ring buffer. Function keys (F1-F10) and navigation
  keys carry no ASCII, so they are enqueued as AH = scan code with AL = 0 for
  software to read through INT 16h; the numeric keypad produces digits when Num
  Lock is active (Shift reversing the choice). Extended (E0-prefixed) keys are
  handled: the prefix is consumed, right Ctrl and right Alt are tracked in 40:96
  bits 2 and 3 (distinct from the left keys in 40:18) while still driving the
  combined Ctrl/Alt bits in 40:17, and the gray cursor pad is stored in the
  enhanced-keyboard form (scan:E0, or E0:0D / E0:2F for gray Enter and /). The
  Pause key (E1-prefixed) is decoded and swallowed. INT 16h read/status/flags
  (standard and enhanced functions): the standard read folds the gray keys to
  their legacy codes while the enhanced read (AH=10h/11h) returns the E0 form,
  and the enhanced shift-flags call (AH=12h) returns 40:18 in AH.
- INT 10h text video (teletype, set/get cursor, write char/attr, scroll, get/set
  mode, cursor shape) for the mono/colour text buffer, plus AH=1130h get-font-info
  returning the ROM 8x8 font pointer. (An EGA/VGA option ROM, when present, hooks
  INT 10h and supersedes these for its modes.)
- INT 11h equipment, INT 12h memory size, INT 1Ah time/date (tick and CMOS RTC).
  POST probes for an 80287 with FNINIT/FNSTCW and reflects the result into
  equipment-word bit 1 (idealpc models no coprocessor, so the bit reads clear).
- An in-ROM Setup, entered by F1 at the POST prompt or ESC over the serial
  console. It is a line-oriented menu (not a full-screen UI) so it can be driven
  over COM1: every character is mirrored to the display and COM1, and input is
  read from the keyboard or COM1. It shows base and extended memory, the
  equipment word, the RTC time and date, the diskette A type, the fixed-disk 0
  type, and the primary display. It can set the time and date (writing the RTC
  with the status-B update bit held), the diskette A type (CMOS 10h), the
  fixed-disk 0 type (CMOS 12h high nibble, or the extended byte 19h for types 15
  and up, such as the user type 47), and the primary display (CMOS 14h bits
  5:4). Setting the fixed-disk 0 type to 47 then prompts for the user-defined
  geometry (cylinders, heads, sectors, write precompensation and landing zone)
  and stores it in CMOS 1Bh-23h. Each configuration edit recomputes the checksum
  over 10h-2Dh at 2Eh/2Fh.
- INT 14h serial (init/send/receive/status via the 8250), INT 17h printer
  (print/init/status via the parallel port), INT 15h (AH=24h A20 gate, AH=88h
  extended memory, AH=86h microsecond wait via the RTC periodic interrupt, AH=C0h
  system configuration; others return CF=1/AH=86h).
- INT 15h AH=87h protected-mode block move (needed for XMS). The caller's GDT is
  completed, A20 is saved and forced on, the copy runs in protected mode, and the
  286 returns to real mode through a CPU reset: the real-mode stack is parked in
  the BDA, CMOS shutdown byte 0Fh is set to 09h, and the POST entry dispatches on
  it back into the move's return path, which restores A20 and the caller's state.
- INT 15h AH=89h switch to protected mode: the master and slave PICs are
  reprogrammed to the caller's vector bases (keeping their masks), the caller's
  GDT and IDT are loaded, PE is set, the data and stack selectors are loaded, and
  a far return drops the caller at its code selector (30h) in protected mode with
  interrupts disabled. This is a one-way switch; the caller owns the machine after.
- A ROM checksum fixed up at build time (romsum sets the last byte so the 64 KB
  image sums to 0) and a POST self-test that verifies it (POST code C1h on
  mismatch, non-fatal). POST also validates the CMOS configuration checksum
  (registers 10h-2Dh against 2Eh/2Fh); a mismatch sets diagnostic-status bit 6,
  which the error summary below reports before the boot.
- A POST option-ROM scan (C0000h-E0000h, 2 KB windows): each adapter ROM with
  the 55h AAh signature and a valid length-byte checksum has its init entry at
  offset 3 far-called, so a video BIOS (the clean-room EGA ROM) takes over INT
  10h before the sign-on, the way the AT POST brings up adapters before boot.
- POST device diagnostics: a CPU register and flag test runs first (C0h on
  failure), the 8259 master IMR is pattern-tested (C4h), the 8254 channel 0 is
  checked to be counting (C5h), the 8042 runs its controller self-test
  (AAh -> 55h), keyboard interface test (ABh -> 00h), and a keyboard reset with a
  stuck-key check (FFh -> FAh ACK -> AAh BAT, then the output buffer must be
  empty) (C2h), a non-destructive pattern test sweeps conventional memory (one
  word per 2 KB, saved and restored, C3h), the extended-memory base is probed
  through A20 and cross-checked against the CMOS size (CDh), the RTC is checked
  for valid time and a running oscillator (C9h), the 8237 channel 0 address
  register is read/write tested (C8h), the floppy controller runs a reset and
  SENSE INTERRUPT self-test (CAh), the fixed-disk controller runs EXECUTE DEVICE
  DIAGNOSTIC and checks the result code, then probes drive 0 with a bounded
  IDENTIFY so the fixed-disk count in BDA 40:75 reflects whether a drive is
  actually attached (CBh), and after interrupts are enabled
  the timer IRQ is confirmed to reach INT 08h (C7h), the keyboard IRQ to reach
  INT 09h via a keyboard ECHO (CEh), and the RTC periodic and update-ended
  interrupts to reach INT 70h (C6h, CCh). Checkpoints 01h..0Dh then FFh trace the
  run.
- POST beep codes via the PC speaker (PIT channel 2 at ~900 Hz, port 61h). One
  short beep sounds when POST succeeds, just before the boot; a fatal error
  sounds its code's low nibble as a beep count (C2h -> two, C3h -> three) and
  halts. The `--debug=j` trace echoes each tone gate on and off.
- A boot-sector regression test (tests/biostest.asm, tools/run-biostest.sh, run by
  `make test`): the ideal BIOS boots the probe and it checks INT 12h/11h/15h/16h/
  10h, including INT 10h AH=1130h returning the ROM 8x8 font pointer F000:FA6E with
  the expected 'A' glyph there, reporting BIOS-OK.
- A block-move regression test (tests/bmovetest.asm, tools/run-bmovetest.sh, run by
  `make test` with `--ext`): the probe round-trips a pattern through extended
  memory with INT 15h AH=87h and compares, reporting BMOVE-OK.
- A mode-switch regression test (tests/pmswtest.asm, tools/run-pmswtest.sh, run by
  `make test`): the probe calls INT 15h AH=89h, resumes in protected mode, checks
  the PE bit, and reports PMODE-OK.
- An option-ROM regression test (tests/optromtest.asm, tools/run-optromtest.sh, run
  by `make test` with `--ega --ega-rom`): the probe checks the INT 10h vector was
  hooked into the EGA ROM (segment C000h), reporting OPTROM-OK.
- A POST diagnostics regression test (tools/run-posttest.sh, run by `make test`
  with `--ext`): boots with `--debug=ij` and confirms the checkpoint sequence
  01h..0Dh then FFh, i.e. the CPU, PIC, timer, 8042 (with keyboard reset),
  memory, extended memory, RTC, DMA, FDC, HDC, option-ROM, timer-IRQ,
  keyboard-IRQ, and RTC periodic/update steps all ran and passed, and that the
  POST-success beep sounded.
- A keyboard regression test (tests/kbdtest.asm, tools/run-kbdtest.sh, run by
  `make test`): the emulator's `--keys` option injects set-2 scancodes for F1, a
  gray Up arrow, right-Ctrl, Num Lock, keypad 7, a second gray Up, Pause, and a
  final keypad 7; the probe checks F1 and Up reach INT 16h as 3B00 and 4800, that
  right-Ctrl sets the extended-key flags in 40:96/40:17, that keypad 7 under Num
  Lock returns the digit (4737), that the enhanced read (AH=10h) returns the gray
  Up in its E0 form (48E0), and that the Pause sequence is swallowed without
  toggling Num Lock (the final keypad 7 still reads 4737).
- A serial Setup regression test (tools/run-setuptest.sh with tools/setupdrv,
  run by `make test`): the handshaking driver enters Setup over a `--com1 pipe`
  console and edits the time, date, diskette, fixed-disk type and geometry, and
  display, checking each takes and that the machine boots afterward.
- A POST error-summary test (tools/run-errtest.sh, run by `make test`): it boots
  with a CMOS image whose diagnostic byte has the checksum-bad bit set, and
  checks the error list (162) and the F1-resume / F2-Setup prompt appear and that
  a resume boots the probe.
- A DOS-boot end-to-end test (tests/dosboottest.asm, tools/run-dosboottest.sh,
  run by `make test`): the ideal BIOS boots a stock FreeDOS floppy, DOS runs the
  probe from AUTOEXEC.BAT, and the probe reads back the DOS version through INT
  21h and writes DOSBOOT-OK to the 0xE9 channel. This exercises POST, INT 19h,
  and the INT 13h/10h/16h service path all the way to user code. The DOS-level
  device probes (sbdostest, rtcdostest, vrfydostest, hltdostest, egaromdostest)
  likewise boot the clean-room BIOS with --bios rather than a copyrighted ROM, so
  they validate idealpc's own BIOS against a real DOS: the RTC probe needs INT 15h
  AH=86h on the IRQ8 periodic path, and the verify probe needs a real INT 13h
  AH=04h DMA-verify transfer. Self-guards and
  SKIPs when the floppy or a tool is missing (the floppy is not in the tree).
- INT 13h floppy (reset, status, read via the 765 + DMA channel 2, drive params)
  and fixed disk (DL>=80h: CHS read via the 1F0h task file in PIO, geometry from
  ATA IDENTIFY, reset/status). A fixed-disk call for a drive the POST detection
  did not find returns an error (AH=15h reports "no drive" with CF clear) rather
  than stalling on the task-file registers, and the ATA wait loops are bounded so
  an absent or wedged drive can never hang the BIOS. INT 19h bootstraps floppy A:
  then fixed disk C:.
  LBA/EDD (AH=41h/42h/48h) is a non-goal, so an LBA-partitioned image is not
  mountable (a CHS-partitioned one is); CHS reads themselves are verified against
  FreeDOS reading a disk's MBR and partition table.

Note on the BIOS calling convention: INT 13h and INT 16h status return the result
flag with RETF 2 (which keeps the live flags rather than restoring the caller's),
so those paths STI before returning to preserve the caller's interrupt-enable;
otherwise a poller like the FreeDOS boot menu runs with interrupts off and the
timer tick stalls. INT 16h also preserves BX and CX (only AX and the flags
change), as callers that poll in a register-counted loop expect.

The numeric keypad follows Num Lock: scan codes 47h-53h produce the ASCII digits
when Num Lock is active, Shift reverses that choice, and the gray minus (4Ah) and
plus (4Eh) always produce their symbol. Num Lock, Scroll Lock, and Caps Lock each
toggle their 40:17 state bit once per press, guarded against typematic repeat by
the matching "held" bit in 40:18.

Gray (E0-prefixed) keys are stored in the enhanced-keyboard form: gray Enter as
E0:0D, gray / as E0:2F, and each gray cursor/editing key as scan:E0. The enhanced
INT 16h read (AH=10h/11h) returns that form verbatim; the standard read
(AH=00h/01h) folds it back to the legacy keypad-equivalent code (E0:0D -> 1C:0D,
E0:2F -> 35:2F, scan:E0 -> scan:00).

The Pause key is the one E1-prefixed key (make E1 1D 45, break E1 9D C5). A small
state machine in 40:A1 swallows the whole sequence so its 1D and 45 (which alias
left Ctrl and Num Lock) are not taken for real keys; Pause carries no ASCII and is
not enqueued. The screen-pause wait a real BIOS performs is intentionally omitted:
it is a busy wait of no value headless and no period software depends on it.

## 1. Purpose, design principle, and non-goals

Purpose: replace the copyrighted ROMs in `bios/` with our own BIOS so idealpc
can ship a bootable 286 machine that carries idealpc's UNLICENSE. It must bring
the machine from reset to a DOS boot and provide the AT BIOS service interface
that DOS and period software call.

Design principle: this is a BIOS that would run on real IBM PC/AT hardware. We
write it to real-hardware standards, not scoped down to the emulator. It does a
full power-on self test, validates its own configuration, and will carry an
in-ROM Setup utility like the Award and AMI BIOSes of the era. idealpc is the
development and staging environment. We use that flexibility to bring core
functionality up first and stub later features, but the end product behaves as
if the emulator were real silicon. **DECIDED.**

Non-goals:
- Not byte-compatible with any existing ROM. It is independent code.
- No low-level Format utility in ROM. Era AT Setup programs did not include
  one; low-level format belonged to the disk controller BIOS or to DOS tools.
- No cassette BASIC, no VESA, no INT 13h EDD/LBA, no APM, no Plug and Play,
  no PS/2 mouse service. These are out of the 1984-1990 AT era or out of scope.

## 2. Provenance and licensing rules (clean-room discipline)

The BIOS is written from public specifications only. This keeps it clean and
UNLICENSE-able.

Allowed sources: the IBM PC/AT Technical Reference hardware documentation
(register and port descriptions, not the printed BIOS code listing), Ralf
Brown's Interrupt List, chip datasheets (8259A, 8254, 8042, MC146818, 8237,
8250/16450, NEC 765, WD1003, 6845), the Phoenix "System BIOS" book's interface
descriptions, and idealpc's own device models as the behavioral oracle.

Forbidden as code sources: the Quadtel disassembly (`pacbios/src/at286`), the
IBM 5170 BIOS code listing printed in the Technical Reference, and the code of
any other BIOS ROM. We may read their documented behavior as facts. We must not
copy their code, structure, strings, or data-table contents as expression. The
interface inventory and the matrix are the scrubbed, fact-level spec derived
from the Quadtel ROM, and are safe to implement from. For the Setup text UI we
study the look and feel of era BIOSes as a user-facing convention, and write
our own screens, strings, and layout.

## 3. Target and compatibility level

- CPU: Intel 80286, real mode plus the protected-mode entry and reset paths the
  AT uses for INT 15h 87h/89h. **DECIDED.**
- Machine: IBM 5170 (PC/AT) class, as idealpc models it. **DECIDED.**
- Conformance baseline: every interface in the "IBM 5170" column of the matrix.
  **DECIDED.**
- Enhanced extras: INT 16h enhanced keyboard probe and functions (09h, 10h-12h,
  plus 05h), INT 15h C0h system configuration, INT 15h 24h A20 control.
  **DECIDED: implement all three.** They are small, they bring value, and some
  DOS versions and period software probe for them. The reference Quadtel ROM
  lacks INT 15h 24h, so here our BIOS is slightly ahead of the reference while
  staying AT compatible.

## 4. Execution environment (idealpc specifics)

### 4.1 Load and layout

idealpc loads the BIOS at segment F000 as a 64 KB image, either flat
(`idealpc_load_bios`) or as even/odd 32 KB halves (`idealpc_load_bios_split`,
machine.c). **DECIDED:** we build a single 64 KB flat image. We also provide a
split step for parity with the existing ROMs if a board load path needs it.
**SPIKE:** confirm idealpc can load a flat 64 KB image directly with no split.

Fixed tail at F000:FFF0-FFFF:
- FFF0: far jump to POST entry.
- FFF5: date string (our build date, 8 bytes, format MM/DD/YY).
- FFFE: model byte FCh (PC/AT).
- FFFF: checksum byte so the 64 KB image sums to 0 mod 256. **DECIDED.**

### 4.2 CMOS and the configuration model

idealpc backs CMOS with an image file and `cmos_init` seeds a plausible power-on
state: diagnostic status, floppy and fixed-disk types, equipment byte, base and
extended memory size, battery-good and valid-RAM status, and a correct checksum.
We treat this backing file as the machine's battery-backed NVRAM. It stands in
for the contents a previous Setup session would have written on real hardware.

Our BIOS treats CMOS the way a real AT BIOS does, not as a guaranteed-valid
input:
- At POST it validates the CMOS checksum: `post_cmoscheck` sums registers
  10h-2Dh and compares with the stored value at 2Eh/2Fh, matching idealpc's own
  range and byte order (cmos.c sums 0x10 through 0x2D, high byte at 2Eh).
- On a mismatch it sets the diagnostic-status bit (0Eh bit 6). `post_errsummary`
  then gathers the recorded soft errors (161 battery/clock power from bit 7, 162
  checksum from bit 6), lists them, and stops with "Press F1 to resume boot, F2
  to run SETUP" (serial: any byte resumes, ESC runs Setup), the way the AT does
  for a soft CMOS fault.
- A live checksum mismatch cannot be produced in the automated suite, because
  idealpc recomputes a valid checksum at startup on every `cmos_set_*` call, so a
  stale checksum never survives to the guest. The error summary is instead tested
  (tools/run-errtest.sh) by loading a CMOS image with 0Eh bit 6 preset: 0Eh is
  outside the checksum range and is left untouched, so POST finds the recorded
  error, lists 162, prompts, and resumes to a normal boot.
- It reads only the standard CMOS bytes (00h-1Ah, 2Fh, 30h-33h). We define no
  vendor-private CMOS area.

**DECIDED** for the validation behavior.

**OPEN:** idealpc currently calls `cmos_detect_equip` to pick the
equipment-byte convention the loaded ROM expects, with a Quadtel-specific
accommodation in `cmos_init`. For our own BIOS we want one fixed convention that
needs no per-ROM detection. Decide that convention and, if useful, let idealpc
skip the detection for our BIOS.

### 4.3 Setup: host utility first, in-ROM Setup later

Configuration is a two-phase plan.

Phase 1 (first pass): document our CMOS layout (done, `cmos-layout.md`), and
provide a small host utility that reads and writes the CMOS image file. This lets us set disk geometry, date,
video mode, and floppy capacity from the host while the BIOS itself only reads
CMOS. The utility is written in C and lives under `tools/` (no Python, per
project rule). **DECIDED.**

Phase 2 (later): an in-ROM Setup utility with a text UI in the style common to
the era (Award, AMI, and others), reached by a key at POST. It is our own code
and our own screen design, not a copy of any vendor's. Required fields:
- Custom fixed-disk geometry, including a user-defined drive type (type 47:
  cylinders, heads, sectors, write precompensation, landing zone).
- Date and time.
- Graphics adapter mode (the primary display type in the equipment byte).
- Floppy drive capacity and count per drive.
- Base and extended memory display, and the standard equipment fields.
**DECIDED** as scope. Screen flow and keymap are a later design task.

No low-level Format utility in ROM (section 1 non-goals).

### 4.4 Hardware present in idealpc (device survey)

Surveyed from the device models. Each entry gives the ports, the power-on state
the BIOS may assume, and the quirks our code must respect. idealpc models one
display adapter per run, selected by CLI or config, and only that adapter's
ports are on the bus.

**8259A PIC** (`chipset.c`). Master 20h/21h at vector base 08h, slave A0h/A1h at
base 70h, cascade hard-wired with the slave on IR2. Power-on: both masked
(IMR=FFh). The AT init works: ICW1=11h to 20h and A0h, ICW2=08h and 70h, ICW3
(04h master, 02h slave), ICW4=01h. ICW3 and ICW4 are stored but ignored, and
SNGL=1 is buggy, so send the normal cascade sequence. EOI is not automatic: for a
slave (IR2-chained) interrupt, EOI to A0h then 20h. OCW2 honors non-specific
(20h), specific (60h+n), and the rotate forms; it ignores 00h/80h/C0h. OCW3
read-register works (0Ah reads IRR, 0Bh reads ISR); poll mode does not.

**8254 PIT** (`chipset.c`, 40h-43h). Channel 0 raises IRQ0 on the rising OUT
edge, channel 1 is DRAM refresh (ticked, no effect), channel 2 drives the
speaker (gated by port 61h bit 0). Power-on: all gates and outputs high (ch2
gate is high at power-on, unlike real hardware, which is harmless). Program 43h
then the counter (rw mode 3 is LSB then MSB); the count loads on the first tick
after the write. The standard tick is ch0 mode 3 divisor 65536 (18.2 Hz). Avoid
divisor 0 in mode 0 (it gives near-immediate terminal count). Status read-back
is not implemented (counter latch is), BCD is ignored, and a read of 43h returns
FFh.

**Port 61h and speaker** (`chipset.c`, `speaker.c`). Read: bits 3:0 last written,
bit 4 toggles every 8 CPU cycles (a refresh-detect bit a wait loop can watch, not
real timing), bit 5 is ch2 OUT, bits 7:6 read 0. Write: bit 0 ch2 gate, bit 1
speaker data. Beep recipe: ch2 mode 3 with a reload, then set port 61h bits 1:0.

**MC146818 CMOS/RTC** (`cmos.c`, 70h/71h). Full layout in `cmos-layout.md`.
Key points for POST: reading Status A (0Ah) cycles the UIP bit, so the clock
test must wait for UIP high then low rather than a fixed delay. The clock reads
from host time. The RTC raises IRQ8 on the edge of a periodic, update-ended, or
alarm flag whose Status B enable bit is set; reading Status C clears the flags.

**8237 DMA** (`chipset.c`). Primary 00h-0Fh with page registers at 80h-8Fh
(ch0=87h, ch1=83h, ch2=81h, ch3=82h). The secondary controller (C0h-DFh,
word-spaced) only latches; channels 4-7 do not transfer. The count register
holds N-1 and terminal count is the wrap to FFFFh. Mode bit 5 is decrement, bit
4 auto-init. Master clear (0Dh) clears the flip-flop, status, and command and
masks ch0-3. Mode and mask are not readable (return FFh), and the command and
request registers are ignored. The transfer direction comes from the caller, not
the mode bits. The floppy uses channel 2: the BIOS must unmask ch2 (0Ah) and
program address, count, page, and mode before an INT 13h floppy operation, or
the FDC reports success while moving nothing.

**8042 keyboard controller** (`i8042.c`, 60h/64h). Power-on: status=10h (INH),
command byte=01h (keyboard IRQ on, translation OFF, keyboard enabled), output
port=01h (reset line high, A20 off). IBF clears only on a 64h read and every
write sets it, so a "wait IBF=0" poll needs an extra 64h read after each write.
Controller-command replies (AAh self-test gives 55h, ABh gives 00h, D0h read
output port, C0h read input port gives FFh, 20h read command byte, A1h gives
00h) are presented only after a 64h status read and do not raise IRQ1; SYS is set
only by AAh. Keyboard-device replies (FAh ACK, AAh BAT, ABh 83h ID) pump at once
and raise IRQ1 when command-byte bit 0 is set. A20 is set through D1h write
output port, bit 1. CPU reset is FEh (or D1h with bit 0 low); it resets only the
CPU (RAM, PIC, PIT, DMA, and 8042 state survive), which is what the shutdown-byte
dispatch relies on. Translation is OFF at reset: to receive set-1 scancodes at
INT 09h, write the command byte with bit 6 set (plus bit 0 for IRQ1). Not
modeled: the aux/mouse commands (A7-A9, D4h aside), AC diagnostic dump, C1/C2
input-port poll, E0 test inputs, keyboard parameter bytes (ED/F3 parameters are
wrongly ACKed), ECh echo, and FEh resend.

**Reset and power-on CPU state** (`cpu286.c`, `machine.c`). The reset vector is
at physical FFFF0h with CS selector FFFF, base FFFF0h, IP 0, MSW FFF0h (real
mode), IF 0, flags 0002h, all GPRs 0, and IDT base 0 limit 3FFh. The first
instruction must be the far jump into F000:POST, which reloads CS to F000. A warm
reset (keyboard FEh or a triple fault) resets only the CPU: RAM, ROM, A20, PIC,
PIT, DMA, and 8042 state persist, so the POST entry reads CMOS 0Fh to dispatch.
The ROM maps at F0000-FFFFF; writes into the F segment and into C0000-C7FFF are
dropped. Model deviation: a halted CPU wakes on any pending IRQ even with IF
clear, so do not rely on "cli; hlt" staying halted.

**Bus and memory** (`bus.c`). Conventional RAM is [0, base size); the hole
[base size, B0000h) reads FFh (with 640 KB that is A0000-AFFFF); B0000h and up is
RAM-backed, including video memory and C0000-C7FFF; extended RAM is contiguous
from 100000h to ram_top, above which reads return FFh. A20 is controllable only
through the 8042 output port; there is no port 92h. The option-ROM loader does no
validation, so a C000 scan must do its own 55AAh signature, length, and checksum
checks. Under --ega the EGA claims A0000-BFFFF.

**Floppy controller** (`fdc.c`, 3F0h-3F7h). IRQ6. Data moves only through DMA
channel 2; there is no PIO path. Power-on: MSR=80h, DOR=0Ch (reset released,
DMA/IRQ gate on, drive 0, motors off). No motor spin-up, no disk-change line
(3F7h reads 0), and write-protect is never asserted, so the BIOS must not depend
on any of them. Each command that raises IRQ6 must be followed by SENSE INTERRUPT
(08h), which is what lowers the line. Read, write, format, and read-ID return a
7-byte result (ST0, ST1, ST2, C, H, sector, 2). Implemented: SPECIFY, SENSE
INTERRUPT, SENSE DRIVE STATUS, RECALIBRATE, SEEK, READ, WRITE, FORMAT TRACK, READ
ID. Reads past the image end quietly return short with normal status. Geometry is
inferred from image size.

**Fixed-disk controller** (`hdc.c`, 1F0h-1F7h data/task-file, 3F6h control).
IRQ14, gated by 3F6h bit 1 (nIEN), cleared by reading 1F7h (status); use 3F6h
alt-status to poll without acknowledging. Software reset is 3F6h bit 2; releasing
it yields the signature 01h/01h/01h/00h/00h with status 50h and raises no IRQ.
Implemented: RECALIBRATE, SEEK, READ (20h/21h), WRITE (30h/31h), VERIFY, IDENTIFY
(ECh), INITIALIZE DEVICE PARAMETERS (91h, sets the translation geometry from the
sector count and DH head field), EXECUTE DIAGNOSTIC (90h), SET FEATURES (EFh,
no-op). Multi-sector transfers work (count 0 means 256), one IRQ per sector. LBA
is used when DH bit 6 is set, otherwise CHS with the current translation
geometry. Out-of-range access returns success with zero data on read and silently
drops writes, so keep the BIOS bounds checks. Only the standard status and error
bits are modeled (IDNF is never set; ABRT only through abort).

**Serial UART** (`uart.c`). COM1 at 3F8h (IRQ4) and COM2 at 2F8h (IRQ3) always
exist, so the BIOS always finds two ports. It behaves as an 8250/16450 (no real
FIFO; FCR is absorbed). Power-on: LSR=60h (THRE and TEMT), MSR=30h (CTS and DSR),
IIR=01h, divisor=12 (9600 baud). THRE is always set, so transmit never blocks and
a refused byte is dropped; there is no back-pressure. LSR carries no error bits
and there is no hardware timeout, so INT 14h must time out on the timer tick. The
scratch register (offset 7) reads and writes, so a presence probe passes. OUT2
(MCR bit 3) gates the IRQ to the PIC. The backend is null unless --com1/--com2 is
given.

**Parallel port** (`parallel.c`). LPT1 378h (IRQ7), LPT2 278h (IRQ5), LPT3 3BCh
(IRQ7). Status (base+1) always reads D8h (ready, never busy), so there is no
busy-poll path and INT 17h must time out on the timer. A 0-to-1 edge on control
bit 0 (strobe) latches the data byte; control bit 4 enables the IRQ on that edge.
Control reads return the value with bits 7:6 forced set. Only LPT1 can have a host
sink. nInit, AutoLF, and SelectIn have no effect.

**Display adapters** (`cga.c`, `hgc.c`, `ega.c`). Only one is active per run.
Neither CGA nor HGC stores a mode number: rendering is a pure function of the
register state, so INT 10h mode set must program the CRTC and mode registers
directly. Neither exposes a character ROM to the guest, so for CGA and MDA our
BIOS supplies the 8x8 font (the INT 1Fh table and, where relevant, INT 43h). No
device touches the BDA, so the BIOS maintains the video BDA fields itself: 40:49
mode, 40:4A columns, 40:63 CRTC base (3D4h or 3B4h), 40:65 mode-control shadow,
40:66 color-select shadow. CGA 3D8h/3D9h are write-only (reads give FFh), so keep
shadows in the BDA.
- CGA: 3D4h/3D5h CRTC (regs 0-17), 3D8h mode, 3D9h color, 3DAh status (bit 0
  toggles per read, bit 3 every 16th read, so retrace-wait loops progress). Text
  40x25 and 80x25 (8x8 cells), graphics 320x200 (GRAPHICS set, HIRES clear) and
  640x200 (both set). VRAM at B8000h, 16 KB. The BW bit and the border color are
  not rendered.
- Hercules/MDA: 3B4h/3B5h CRTC, 3B8h mode, 3BAh status (bit 7 vertical retrace is
  set only on Hercules, never on MDA, which is the MDA-vs-Hercules detection),
  3BFh config. Hercules graphics needs 3BFh=01h before setting the 3B8h GRAPHICS
  bit. Text is 80x25 in 9x14 cells read from B0000h (the CRTC start address is
  ignored). MDA is the HGC unit with config forced to 0.
- EGA (--ega): driven by the ATI option ROM at C0000h, which hooks INT 10h. Our
  system BIOS INT 10h therefore serves only the CGA and HGC paths.

**Design constraints this survey surfaces** (carried into sections 6 and 7):
- IRQ8: the RTC raises the periodic, update-ended, and alarm interrupts when
  their Status B enables are set. INT 70h services it (reads Status C, sends EOI).
  The INT 1Ah tick still comes from the PIT (IRQ0).
- Serial and parallel have no hardware timeout and the printer never shows busy,
  so INT 14h and INT 17h time out on the timer tick.
- One video adapter per run; INT 10h programs registers directly and supplies the
  CGA/MDA 8x8 font. Under --ega the option ROM owns INT 10h.
- The option-ROM scan must self-validate (signature, length, checksum).
- Floppy I/O requires programming DMA channel 2 first.
- A20 is 8042-only; the INT 15h 24h extension goes through the output port.
- Warm reset preserves device state; the POST entry dispatches on CMOS 0Fh.

## 5. Memory map and data structures we produce

- Interrupt vector table at 0000:0000: install handlers for INT 00-1Fh, 40h,
  41h, 46h, 70h-77h. **DECIDED** (list in section 7).
- BDA at 0040:0000: the standard IBM AT layout (see `quadtel-bios-scope.md`
  section 4.2 for the field list). **DECIDED to use the standard meanings.**
  We do not adopt Quadtel's private uses of 40:67, 40:69, 40:8B, 40:97. Spike S6
  (section 10) confirmed no software reads them: a FreeDOS boot touches none, and
  the only 40:67/69 access is our own BIOS's standard reset-return pointer for
  INT 15h AH=87h/89h. 40:8B (diskette data rate) and 40:97 (keyboard LED state)
  are internal scratch for sub-features we do not implement, so they stay unused.
- CMOS: read the standard bytes (00h-1Ah, 2Fh, 30h-33h). We define no private
  CMOS area. The full register layout is in `cmos-layout.md`. **DECIDED.**
- Fixed-disk parameter table: 47 types, 16-byte records, standard AT field
  layout, reachable through INT 41h and INT 46h. **DECIDED. RESEARCH:** use the
  published IBM AT type table values, not the Quadtel table contents.
- Video, diskette, and graphics-font parameter tables for INT 1Dh/1Eh/1Fh.
  **DECIDED** to build from public specs.
- One 8x8 graphics font, characters 00h-7Fh only, for CGA graphics modes. The
  IBM PC/XT/AT system BIOS ROM holds the dot patterns for just the first 128
  code points. This is confirmed by the IBM AT Technical Reference and is how
  the reference Quadtel ROM behaves. Codes 80h-FFh in CGA graphics come from the
  INT 1Fh pointer at 0000:007C, which starts null (DOS GRAFTABL loads it).
  **DECIDED source: unscii-8** (public domain; see section 13). `tools/unscii2fnt.c`
  maps CP437 codes 00h-7Fh to their Unicode codepoints and emits the 128-glyph
  table as a jwasm include, which the BIOS places at `F000:FA6E`. Spike S7
  (section 10) confirmed that de-facto address against the IBM reference and two
  real AT ROM dumps, so period software that reads the ROM font directly finds it
  there; INT 10h AH=1130h also returns a pointer to it.
- The system BIOS carries no text-mode font. MDA and CGA text glyphs live in the
  display adapter's own character-generator ROM (the shared IBM part holds the
  8x14 MDA font and two 8x8 CGA fonts), which is not mapped into CPU address
  space. EGA and VGA fonts live in the video option ROM. In idealpc those are
  the video units' concern (`cga.c`, `hgc.c`, the EGA option ROM), not ours.

## 6. POST and boot plan

We implement a full power-on self test, as real AT hardware would run. Because
we develop in the emulator we stage it: a minimal bring-up path first, then the
exhaustive tests and diagnostics filled in as later phases. The staging is an
order-of-work choice. The finished BIOS runs the full test.

### 6.1 Bring-up path (phase 1, minimal)

Enough to initialize devices, build the BDA and vectors, and reach a boot.
1. Entry from the reset far jump. Set up a stack. Detect warm boot via
   0040:0072 = 1234h and skip the slow tests.
2. Program the 8259A PICs (vector bases 08h and 70h, cascade on IRQ2, masks).
3. Program the 8254 (ch0 tick at 18.2 Hz, ch1 refresh if modeled, ch2 speaker).
4. Initialize the 8042, enable the keyboard, set A20 as needed.
5. Initialize the MC146818 and read time.
6. Validate CMOS (section 4.2); size base and extended memory from CMOS.
7. Build the interrupt vector table and the BDA.
8. Detect and initialize the display adapter from the equipment byte; sign on.
9. Scan option ROMs C000:0000 to C800:0000 for AA55h with a valid checksum and
   far-call each init entry (this is how the EGA option ROM hooks INT 10h).
10. Initialize the floppy and fixed-disk controllers; build the drive tables.
11. Detect serial and parallel ports; record bases in the BDA.
12. Enable interrupts and call INT 19h.

### 6.2 Exhaustive tests (real-hardware grade)

Layered on top of the bring-up path. Each writes a POST checkpoint to port 80h
and reports failures by beep code and, once video is up, on screen. These are
now implemented (see the Implementation status list above for the checkpoint and
error codes):
- CPU register and flag test (C0h). The 80287 is detected and reflected into the
  equipment word; idealpc models no coprocessor, so there is no 287 control test.
- ROM checksum self-test of the 64 KB image (C1h), and the CMOS configuration
  checksum validation.
- 8237 DMA controller register test (C8h). The DRAM refresh verify was dropped
  because idealpc's synthetic port-61h refresh bit aliases the CPU clock rather
  than modelling real timing.
- 8259A PIC register and mask test (C4h); 8254 timer count test (C5h).
- 8042 self-test and interface test, plus a keyboard reset and stuck-key test
  (C2h).
- Base memory pattern test (C3h); extended memory cross-checked against the CMOS
  size by probing the HMA through A20 (CDh). A full sweep is left to memory
  managers through the AH=87h path.
- RTC update and periodic-interrupt test (C6h periodic, CCh update).
- IRQ wiring test: timer IRQ0 to INT 08h (C7h), keyboard IRQ1 to INT 09h (CEh).
- Controller presence and basic self-tests for the FDC (CAh) and HDC (CBh).
- Soft errors recorded in the CMOS diagnostic-status byte (0Eh) are gathered by
  `post_errsummary` and shown as a list (161 battery/clock power, 162 checksum)
  followed by the standard "Press F1 to resume boot, F2 to run SETUP" prompt
  (serial: any byte resumes, ESC runs Setup). With no recorded errors POST shows
  the ordinary optional "press F1 for Setup" offer instead.

### 6.3 Bootstrap

INT 19h: read the boot sector from floppy A, else fixed disk 80h, check the
55AAh signature at offset 1FEh, and jump to 0000:7C00. **DECIDED.**

**RESOLVED (reset states, from cpu286.c/i8042.c/chipset.c/cmos.c):** at reset the
CPU is at FFFF:0000 in real mode with interrupts off; the 8042 powers up unlocked
(status bit 4 set), with the keyboard IRQ already enabled in its command byte, A20
disabled, scan-code set 2, input port P1 = 0xFF (unlocked, mono, manufacturing
jumper open); both 8259A PICs are uninitialized and must be ICW-programmed (vector
bases 08h and 70h); the PIT is free and ch0 must be programmed; the MC146818 CMOS
is pre-seeded with a valid checksum, equipment 0x31, 640 KB base, drive A = 1.44 MB,
shutdown byte 0 (cold power-on). So the section 6.1 order is safe: the keyboard
IRQ is live in the command byte but POST still programs the 8042 and enables the
keyboard explicitly, and port 80h (a DMA page latch unused by any channel) takes
POST checkpoint codes without side effects.

## 7. Interrupt services specification

Each service is DECIDED to implement at the AT baseline per the matrix. The
detailed register-level behavior for each is taken from Ralf Brown's Interrupt
List and the chip datasheets. Fill the per-function behavior as each is built.

- INT 08h timer tick, INT 09h keyboard, INT 0Eh diskette: hardware IRQ
  handlers. **DECIDED.**
- INT 10h video: AH=00-13h for the adapters idealpc models. **DECIDED.**
  **SPIKE:** which modes idealpc's CGA/MDA/EGA actually render, so we expose
  only those.
- INT 11h equipment, INT 12h memory size: from BDA. **DECIDED.**
- INT 13h disk: full floppy and fixed-disk set. **DECIDED. SPIKE:** match
  idealpc's fdc.c and hdc.c command support and status codes.
- INT 14h serial, INT 17h printer: **DECIDED.**
- INT 15h: 4Fh, 80h-91h per the matrix, plus C0h and the 24h A20 group. 87h and
  89h need the protected-mode paths. **DECIDED.**
- INT 16h keyboard: 00h-03h, 05h, plus the enhanced probe 09h and 10h-12h.
  **DECIDED.**
- INT 1Ah RTC: AH=00-07. **DECIDED.**
- INT 18h/1Bh/1Ch: IRET stubs (no ROM BASIC). **DECIDED.**
- INT 19h bootstrap. **DECIDED** (section 6.3).
- INT 1Dh/1Eh/1Fh data pointers; INT 40h/41h/46h; INT 70h-77h. **DECIDED.**

## 8. Open decisions (consolidated)

Resolved: the three enhanced extras (now in section 3), the assembler (jwasm,
section 9 build), and the Setup model (host utility first, in-ROM Setup later,
section 4.3).

Still open:
1. **DECIDED:** equipment-byte convention is the floppy-installed meaning (byte
   bit 0 = floppy drive present, cleared when diskless). idealpc's
   `cmos_detect_equip` keys the AMI "keep bit 0 set" convention off the
   "American Megatrends" string, which our ROM does not carry, so it already
   gives us the floppy meaning with no change. Our BIOS reads CMOS 14h (seeded
   0x31: floppy present, 80x25 mono, one drive) and builds BDA 40:10 from it plus
   the devices POST detects. The in-ROM self test still checks its own CMOS
   checksum (range 10h-2Dh).
2. **DONE (spike S7):** the de-facto `F000:FA6E` address of the lower-128 8x8
   font is confirmed against the IBM reference and two real AT ROM dumps, and the
   font is placed there so software that reads the ROM font directly finds ours.
   (Font source: unscii-8, sections 5 and 13.)
3. **OPEN:** the in-ROM Setup screen flow and keymap (a later design task once
   the host utility and the CMOS layout are settled).
4. **DECIDED:** POST beep codes. One short beep on success. A fatal error
   sounds its diagnostic code's low nibble as a beep count (8042 C2h -> two
   beeps, base memory C3h -> three) and halts. This is our own small scheme,
   not the IBM/AMI table, and it grows as diagnostics are added.

## 9. Build and project layout

The BIOS source and the host tools live inside the idealpc tree. **DECIDED.**

- `bios/ideal/`: our BIOS assembly source and the vendored font input
  `unscii-8.hex`. The repo ignores `bios/` (it holds copyrighted ROM dumps) but
  tracks `bios/ideal/` through a `.gitignore` negation.
- `tools/`: host utilities in C (no Python, per project rule): the CMOS image
  editor (section 4.3) and the font converter (section 5).
- Output `ideal-bios.bin`: a 64 KB flat image with the checksum byte fixed up,
  plus an optional even/odd split. The built `.bin` is committed so the emulator
  runs without the assembler toolchain present.

Assembler: **jwasm (MASM syntax). DECIDED**, unless a concrete problem forces a
change. It is the pacbios toolchain, so the host already has it and we know its
AT-era encoding behavior.

Skipping the BIOS build (for a host without jwasm):
- The top-level build builds the emulator always, and the BIOS when it can.
- Autodetect: if jwasm is not on PATH, the BIOS build is skipped with a notice
  and the committed `ideal-bios.bin` is used as is.
- `WITH_BIOS=0` forces the skip even when jwasm is present.
- `WITH_BIOS=1` forces the BIOS build and fails clearly if jwasm is missing.
- The host C tools build with the normal C toolchain and are never gated on
  jwasm.

**DECIDED.**

## 10. Spikes and experiments planned

Short experiments against idealpc to resolve the SPIKE items above. Each is a
throwaway: boot an existing ROM, instrument idealpc, record the answer here.

- S1: RESOLVED. `idealpc_load_bios` reads a flat file through `bus_load_rom`,
  and `bus_map_rom` places a 64 KB image at F0000. Flat load works.
- S2: RESOLVED. Checksum range is 10h-2Dh (section 4.2, `cmos-layout.md`). Our
  BIOS carries no "American Megatrends" string, so it gets the floppy-installed
  equipment-byte convention (bit 0 = floppy present).
- S3: RESOLVED by the device survey in section 4.4.
- S4: RESOLVED. CGA renders 40/80x25 text, 320x200, and 640x200; HGC/MDA render
  80x25 text and 720x348 graphics. Details in section 4.4.
- S5: RESOLVED. The implemented FDC and HDC command sets and status codes are in
  section 4.4.
- S6: RESOLVED. We do not need the Quadtel-private BDA fields. A temporary read
  watch on 40:67-6Ah, 40:8B, and 40:97 was run while booting FreeDOS 7.10 to a
  DOS program and while exercising the INT 15h AH=87h block move. A full FreeDOS
  boot plus running a program read none of them. The only reads of 40:67-6Ah came
  from our own BIOS restoring the parked real-mode stack after the AH=87h CPU-
  reset return, which is the standard IBM AT use of that field, not Quadtel's
  private extended-memory overload. 40:8B and 40:97 were never read. So external
  software uses the standard meanings (and we already provide those where they
  matter); the Quadtel-private uses are internal to that ROM and invisible to
  software. See section 5.
- S7: RESOLVED and implemented. The de-facto 8x8 font address is `F000:FA6E`
  (linear FFA6E), confirmed against the IBM PC/XT/AT BIOS reference and corroborated
  against two real AT ROM dumps in `bios/`: reconstructing the AMI and Quadtel split
  ROMs and rendering the bytes at FA6E + ch*8 produced correct 'A' and '0' glyphs for
  both vendors. The clean-room BIOS now carries a 128-glyph (CP437 00h-7Fh) 8x8 font
  at F000:FA6E, generated from the public-domain unscii-8 set by `tools/unscii2fnt.c`.
  INT 10h AH=1130h returns a pointer to it (BH=03h and the other ROM selectors give
  F000:FA6E; BH=00h gives the INT 1Fh user-font pointer), and INT 1Fh is left null at
  boot (the AT default) since the ROM holds only the first 128 code points.

## 11. Research log

External questions and their answers, with sources, so we do not re-research.

- Q: Which INT 15h functions are original 5170 vs later?
  A: 4Fh and 80h-91h are original AT. C0h is a later addition (AT model 339,
  January 1986 and later), per Ralf Brown's Interrupt List. Source: RBIL BIOS
  index; Phoenix System BIOS book.
- Q: When did INT 16h 10h-12h appear?
  A: With the 101/102-key enhanced keyboard on later AT models. Detected via
  INT 16h AH=09h bit 5. Source: INT 16H references, RBIL.
- Q: Is INT 15h 24h (A20 control) an AT function?
  A: No. It is a 1990s/PS/2-era addition. The original AT had no BIOS A20
  service; A20 was controlled through the 8042 output port. Source: OSDev A20,
  RBIL. We implement it anyway as a small, useful extension.
- Q: What font and glyph range does a real era system BIOS carry?
  A: Only an 8x8 font for the first 128 code points (00h-7Fh), used by INT 10h
  in CGA graphics modes, at F000:FA6E. The upper 128 (80h-FFh) are not in the
  system ROM; they come from the INT 1Fh pointer (0000:007C), loaded by DOS
  GRAFTABL. This holds for PC, XT, and AT. Text-mode glyphs are not in the
  system BIOS at all; they are in the display adapter's character-generator ROM
  (shared IBM part: 8x14 MDA font plus two 8x8 CGA fonts), which is not mapped
  into CPU address space. EGA and VGA carry the full 256-char sets in their
  on-board video ROM. Sources: IBM AT 5170 Technical Reference ("ROM contains
  the dot patterns for the first 128 code points"); IBM PS/2 and PC BIOS
  Interface Technical Reference (INT 1Fh second-128 pointer); Nerdly Pleasures
  "IBM Character Fonts"; seasip.info CGA notes; The Ultimate Oldschool PC Font
  Pack notes.

## 12. Milestones

1. Document the CMOS layout and build the host CMOS utility (Phase 1 config).
2. Fill the per-device notes (section 4.4) and resolve S1-S5.
3. Minimal POST bring-up (section 6.1): initialize devices, build the BDA and
   vectors, reach INT 19h with a sign-on line.
4. INT 10h text output and INT 16h keyboard input (boot messages and prompts).
5. INT 13h floppy read, then boot a DOS floppy to the command prompt.
6. Fixed-disk INT 13h and boot from C:.
7. INT 15h 87h/88h/89h so HIMEM-style extended memory works; add C0h and the
   24h A20 group; add INT 16h enhanced functions.
8. Serial, printer, RTC services, option-ROM scan validated with the EGA ROM.
9. Fill in the exhaustive POST tests and beep codes (section 6.2).
10. In-ROM Setup utility with the era text UI (Phase 2 config, section 4.3).
11. Replace the default ROM in the idealpc Makefile with our BIOS.

## 13. Third-party content and attribution

- Font: the 8x8 glyph data is from **unscii-8** by Ville-Matias Heikkila
  (Viznut), released into the public domain (CC0). We vendor only
  `bios/ideal/unscii-8.hex`, the public-domain part of the project. We do not
  use `unscii-16-full` or any Unifont-derived file, which are GPL, and we do not
  use the GNU Unifont tarball. Project: http://viznut.fi/unscii/ and
  https://github.com/viznut/unscii. Public-domain status imposes no requirement,
  so this credit is a courtesy and the BIOS stays UNLICENSE-clean.
