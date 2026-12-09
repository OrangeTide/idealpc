# ROADMAP

Planned work for idealpc, an IBM PC/AT class 286 emulator. This file is a note
to future sessions. It records what is ported, what is deliberately deferred,
and what comes next. Keep it current as items land.

idealpc models a 286 AT, not an XT. The reference emulator under `REF/lilpc` is
XT-class, so peripherals are ported with judgment, not copied. Anything taken
from `REF/lilpc` is relicensed as UNLICENSE. No mention of the reference's name
belongs in idealpc source, docs, or commit messages.

## Current state

Ported and building (`make` produces `_out/idealpc`, links SDL3):

- CPU: `cpu286.c` / `cpu286.h`. Full 80286 interpreter.
- Memory and I/O bus: `bus.c` / `bus.h`. Physical memory with A20 masking,
  ROM mapping and write protection, and an I/O port handler table.
- Interrupt controller: `chipset.c` / `chipset.h`. Master 8259A PIC at 20h/21h
  and a cascaded slave at A0h/A1h (registers modeled; slave IRQ delivery TBD).
- Debug flags: `debug.h`.
- Top-level machine state: `idealpc.h` (`struct idealpc`).
- Version string: `version.mk` to a generated `_out/version.h`, surfaced by
  `idealpc --version`.
- Hercules display: `hgc.c` / `hgc.h` with `font8x8.h`. Standalone HGC
  emulation and SDL3 rendering of both the 720x348 graphics mode and 80x25
  text mode. See the display section below for what remains.

Machine and boot (Phases 1-4 below, mostly done):

- Machine core: `machine.c` constructs the machine and runs the step/interrupt
  loop. `idealpc.c` boots a BIOS, opens the HGC window, feeds keyboard input,
  and renders each frame.
- Chipset for POST: 8254 PIT with IRQ0 (`chipset.c`), 8042 keyboard controller
  with the A20 gate and warm-reset line (`i8042.c`), MC146818 CMOS/RTC
  (`cmos.c`), and system control port 61h.
- 286 protected mode (`cpu286.c`): descriptor-based segment loads from the GDT
  and LDT, interrupt delivery through the IDT, and the warm-reset return to
  real mode that the BIOS uses to leave protected mode.
- A real AT BIOS boots: `idealpc bios/<even> bios/<odd>` runs the AMI 5170 BIOS
  through POST. Its sign-on and memory count (640 KB) render on the HGC display.
  POST enters protected mode and returns, timer IRQ0 drives the BIOS tick, and
  the whole protected-mode memory test runs.
- Floppy and DMA: `fdc.c` (NEC 765 at 3F0h-3F7h) and the 8237 DMA controller in
  `chipset.c` are ported and wired in. `--fda <image>` inserts a boot floppy.
  They are ready for the BIOS INT 13h path once POST completes.
- Floppy formats: the flat image is a C/H/S sector dump, so the controller
  infers geometry from the image size. Besides the IBM standard formats it
  recognises the extended FDFORMAT and Microsoft DMF layouts: more sectors per
  track (up to 21) and one or two extra cylinders (41 or 82). DMF 1.68M is
  80/2/21 and the 1.72M variant is 82/2/21. An off-table size is factored
  best-effort, and `--fdX-geom C/H/S` (or `[floppy] a-geom`/`b-geom`) states the
  geometry explicitly for an image whose size does not identify it. Since every
  drive is presented to the BIOS as a 1.44M 3.5" unit and the controller
  ignores the data rate, a DMF or other high-sector image mounted on drive A:
  reads and writes without further configuration. The geometry table is covered
  by tests/fdctest.c. Formatting such a disk inside DOS (FDFORMAT, or FORMAT
  after patching the INT 1Eh parameter table) works on an image already sized to
  the target format, since the flat layout fixes capacity at mount time.
  - Size-based inference is the "auto" mode and stays the default: most images
    identify themselves and need no configuration. `--fdX-geom` (and `[floppy]
    a-geom`/`b-geom`) overrides it, taking a named format (`dmf`, `360k`,
    `1.44m`, and the rest of the table, case-insensitive), a raw `C/H/S` triple,
    or `auto` to keep the inference. Covered by tests/fdctest.c.
  - Planned: extend the override to the parts the FDC does not yet model, the
    way mtools and the common virtual machines attach a disk with its full
    parameters stated rather than guessed. The remaining axes are the sector
    size (N) and the data rate, both of which depend on the FDC modelling them
    at all (see the FDC gaps under "Device-model hardening"), so they grow as
    that work lands.
- Memory map: RAM is 640 KB with a video hole at A0000h-B0000h. Extended memory
  above 1 MB is optional, set with `--ext <KB>` (none by default); the bus backs
  it with real RAM up to the configured size and reads open bus above it, and the
  CMOS extended-size bytes (17h/18h and the POST-sized copy at 30h/31h) advertise
  the same amount so POST sizes it without a mismatch and INT 15h AH=88h reports
  it. With no extended memory ram_top is exactly 1 MB, which still lets POST
  detect the A20 gate. HMA is simply the first 64 KB of extended memory, so it is
  real only when extended memory is installed; a real XMS driver (HIMEM/HIMEMX)
  loaded by the guest manages the pool on top of this hardware.

Boots DOS (AMI 5170 BIOS): POST completes, the BIOS reads the boot sector
through INT 13h/INT 19h, and a bootable FreeDOS floppy loads to an `A:\>`
prompt. Run it with `idealpc <even> <odd> --fda disks/demodisk.img`; the disk
images live in `disks/` (gitignored, kept out of the tree). Two fixes past the
memory map work got there:
  - 8042 keyboard handshake. POST code 84 reads status port 64h bit 4, the
    keyboard-inhibit (keylock) sense, and flags a keyboard error unless it is
    set; `i8042.c` now reports it set (KBC_ST_INH). The input port P1 bit 5 is
    the manufacturing jumper, not the keylock: it must be set or POST takes a
    manufacturing-test path that soft-resets forever, so `input_port` is 0xFF.
  - FDC READ ID (command 0Ah). POST issues it to confirm the media is readable
    before reading the boot sector; the controller returns the current track's
    address mark instead of an invalid-command error, so the drive no longer
    reports "not ready". See Phase 5.

Boots DOS (Quadtel 286 BIOS): the Quadtel Enhanced 286 BIOS 3.05.01 also runs
POST and boots the same floppy. It exercises more of the AT than AMI did, so it
needed a fuller chipset and one CPU fix:
  - DMA page registers latch across the whole 80h-8Fh range, not just the four
    channel ports. POST writes patterns to all of them and reads them back.
  - Second 8237 DMA controller at C0h-DFh (channels 4-7). POST read-back tests
    its address and count registers; only the latches are modeled so far.
  - Cascaded slave 8259A at A0h/A1h. POST inits and read-back tests it. No
    device drives a slave IRQ yet, so the cascade to master IR2 is deferred.
  - Protected-mode return by triple fault. To leave protected mode Quadtel sets
    the CMOS shutdown byte, shrinks the IDT to nothing, and raises an interrupt;
    the undeliverable fault escalates to a reset. `cpu286.c` now resets on an
    out-of-limit IDT gate instead of halting, matching the 8042 pulse path.
  - CMOS config signature and a ticking RTC. Quadtel reports a bad CMOS checksum
    unless index 11h has bits 7:6 = 01 (a SETUP-written "valid" marker), and an
    RTC error unless the update-in-progress bit cycles. `cmos.c` seeds the
    signature and cycles UIP, and the clock registers now follow host time.
  - Keyboard reset reply reaches the host while the keyboard is disabled. Quadtel
    disables the keyboard, sends a reset, and waits for the self-test (BAT) code
    by interrupt; the disable bit stops unsolicited scancodes, not a solicited
    reply, so `i8042.c` now delivers the reply regardless of the disable bit.

With these in place Quadtel boots the floppy cleanly to `A:\>`, no POST errors
and no F1 prompt, the same as AMI.

Runs DOS programs: keyboard input reaches the shell and a program runs. Typing
at the `A:\>` prompt lists the directory, and a small `.COM` prints its output
and returns to the prompt. One more fix past the boot got there:
  - Keyboard replies go through the output FIFO, not the poll-only controller
    reply path. The keyboard's ACK, BAT, and ID bytes are device traffic, so
    they raise IRQ1 like scancodes; the old path left OBF set with no interrupt,
    which jammed the buffer once DOS drove the keyboard by IRQ and stopped
    polling, so no keystroke ever arrived. See Phase 5.

The keyboard is modeled as a real AT keyboard: it sends scan code set 2, and
the 8042 translates set 2 to set 1 for the CPU when its command byte enables
translation (the state the BIOS and DOS run in). `idealpc.c` maps SDL keys to
set-2 codes, including the e0-prefixed grey keys (arrows, navigation, keypad),
and the controller handles the f0 break prefix and the translation table in
`i8042.c`. Device replies bypass translation so the 83h in the keyboard ID is
not mistaken for a key. Verified: typing with Shift and Backspace, and the
up-arrow recalling the previous command at the FreeDOS prompt.

## Host speed, pacing, and UI

The main loop runs the CPU in real time and paces to a 60 Hz wall-clock
deadline. Each pass runs one video frame of CPU work (`clock_hz / 60` cycles),
draws, then sleeps only the time left until the next 1/60 s boundary, measured
with `SDL_GetTicksNS`. The earlier loop slept a fixed 16 ms after each frame, so
the frame took compute time plus 16 ms and the effective clock drifted below the
configured speed and sagged under host load. The deadline loop keeps the
emulated clock at the set speed as long as the host can finish a frame in time,
and runs flat out (realigning the deadline) when it cannot.

Speed is selectable. The machine defaults to a 20 MHz turbo so disk-heavy work
finishes quickly, and F12 toggles down to the period-accurate 6 MHz and back.
The window title shows the current speed. 6 MHz is honest 5170 AT timing; at that
speed a floppy-based compile (for example a multi-pass C compiler) takes tens of
seconds, which is correct, not a stall.

A floppy drive activity light sits in the lower-right corner, lit while a drive
motor spins (DOR bits 4-7) and dark when idle, so long disk operations visibly
show progress instead of looking frozen.

![Floppy LED lit while loading from disk during boot](docs/images/floppy-led-active.png)

![Floppy LED dark at the idle A:\ prompt](docs/images/floppy-led-idle.png)

## Display: toward the ATI EGA Wonder 800

The end goal for graphics is an ATI EGA Wonder 800, not just Hercules. The
Wonder 800 is a superset that also speaks CGA, MDA, and Hercules, so the plan
reaches it incrementally, one compatible mode set at a time.

    HGC (done) -> CGA (done) -> MDA (done)
      -> EGA Wonder 800: IBM EGA core -> ATI enhanced modes

### MDA (done)

MDA is a pure subset of Hercules, so it reuses the `hgc.c` module with an `mda`
flag rather than a separate card. The flag disables everything an MDA lacks: the
3BFh configuration register is ignored (so graphics can never be unlocked and
the 3B8h graphics bit stays masked), and the 3BAh status register never drives
bit 7 (the vertical-retrace bit, whose toggling is how software tells a Hercules
card from an MDA). The 80x25 9x14 text rendering is identical to Hercules text.
Selected with `--mda`; the equipment byte stays 80x25 monochrome, the same as
Hercules. Verified: the AMI BIOS POSTs "Monochrome" and FreeDOS boots to the
prompt, with a scratchpad unit test covering the flag's effects.

The monitor phosphor is a separate choice from the adapter, because it belongs
to the attached CRT, not the card. IBM shipped the PC/XT/AT with green or amber
monochrome monitors interchangeably and later clones used paperwhite, and any of
them drives an MDA or a Hercules card. `--phosphor amber|green|white` picks it
(amber by default), applied to whichever monochrome adapter is active.

### CGA (done)

The `cga.c` / `cga.h` module is a standalone colour adapter in the same shape
as the HGC module: it owns the register state, an RGBA framebuffer, and the
SDL3 window, and the caller forwards the 3Dxh I/O ports and hands it the 16 KB
B8000h video window at render time. It renders every standard CGA mode into a
fixed 640x200 framebuffer: 80x25 and 40x25 colour text (the 40-column mode and
the 320x200 mode double horizontally), 320x200 four-colour graphics (both
palettes and the intensity bit), and 640x200 two-colour graphics. The 16-colour
RGBI palette, the colour-select register, the even/odd scanline bank interleave,
text blink, and the hardware cursor are modelled. Not modelled (beyond plain
CGA): composite NTSC colour, snow, the CGA-256 packed mode, and the Plantronics
and ATI extensions.

It is selected with `--cga`, which also sets the CMOS equipment byte to 80x25
colour so a booting BIOS drives it. The default stays Hercules. Verified: the
AMI 5170 BIOS POSTs reporting "Color 80x25" and FreeDOS boots to the prompt in
CGA text; a boot sector that sets mode 4 or mode 6 through INT 10h renders the
expected 320x200 and 640x200 graphics. The render logic has a scratchpad unit
test covering each mode and palette.

### HGC, first pass (done)

The `hgc.c` / `hgc.h` module is self-contained. It owns the register state,
an RGBA framebuffer, and the SDL3 window, renderer, and texture. It does not
reach into other subsystems: the caller hands it a pointer to the 64 KB video
RAM window and forwards the 3Bxh I/O port accesses. `idealpc.c` owns the glue,
the window lifecycle, and the main loop.

Implemented: 720x348 graphics (four interleaved 8 KB banks per page, page
select via mode bit 7), 80x25 text (MDA attributes, 9x14 cells, 8x8 font
scaled, cursor, underline), the 6845 CRTC index/data registers, the 3B8h mode
and 3BFh config registers with config gating, and a synthesized 3BAh status
register. Amber phosphor by default.

The 3Bxh ports are wired through `bus_register_io`. The handlers take a
`struct idealpc *`, so the trampolines (`hgc_io_read` / `hgc_io_write`) live in
`idealpc.c` and forward to the `hgc_*` functions; the machine reaches the card
through a forward-declared `struct hgc *` on `struct idealpc`, which `idealpc.c`
points at its own instance. The card renders from the B0000h bus window. The
demo in `idealpc.c` already drives the mode and config registers through the
ports rather than calling the `hgc_*` functions directly.

### HGC, remaining

- Let a running BIOS drive the ports, once the CPU and the rest of the machine
  are constructed. The wiring is in place; what is missing is the machine.
- Optional later: use the bus write hook (`bus_write_hook_fn`) for dirty
  tracking, a green-phosphor option, and more faithful status timing.

### EGA: the ATI EGA Wonder 800 (done)

The EGA target is a specific 1987 card, the ATI EGA Wonder 800, and its 1989
programmable superset the EGA Wonder 800+. This matters because the card is two
layers: an IBM EGA at the bottom, and an ATI extension layer on top. The 800+
manual is explicit that the card is "100% register and BIOS compatible with EGA,
CGA, MDA and Hercules" and that its enhanced memory layout is "identical to
16-color EGA modes." So the IBM EGA core below is the foundation, built first
and exactly, and the ATI layer (the 1CEh extension registers, the wider CRTC for
the 800x600 and 132-column modes, the identification and monitor-detection
scheme, the EEPROM-backed emulation model) sits above it. The card has 256 KB of
video memory.

EGA is also the point where the flat-window render model used by HGC, CGA, and
MDA stops working. Those three cards treat their video memory as a plain slice
of the linear address space: software writes bytes straight into B0000 or B8000
(ordinary RAM in the bus), and the card reads that same RAM back at render time.
EGA does not work that way. Its memory is four parallel bit planes, and the CPU
never touches a plane directly. Every CPU access to the aperture passes through
the Graphics Controller, which transforms the byte on the way in and on the way
out. The pixel a program means to set is spread across the four planes, and
which planes receive the write depends on register state, not on the address. A
linear window cannot express this, so EGA gets a different ownership and access
model. The two commitments below are the core of the EGA design, and the manual
confirms both are the right shape.

**Commitment 1: the card owns its video memory.** The card owns four 64 KB bit
planes (256 KB total) plus the four 8-bit latch registers, allocated and freed
by the card, not carved out of `bus.ram`. The planes are private to the card.
Nothing outside the Graphics Controller reads or writes them. The manual
describes mode 54h (800x600, 16 colors) exactly this way: "256K organized into 4
maps of 64K. One bit from each of the 4 maps is used to compose each pel. The
IBM EGA Map Mask register is used to select any or all the maps to be updated."
The flat A0000 region in the bus stays what it already is: a RAM-less hole.
`is_memory_hole()` in `bus.c` reports A0000-AFFFF as a hole that reads 0xFF and
drops writes. EGA claims that same aperture, but instead of backing it with RAM
it routes the aperture to the card. The B0000 and B8000 windows, which are
RAM-backed, are left alone; the card's own color-text (B800:0) and mono-text
(B000:0) modes are rendered from the planes by the card, not from those windows.

**Commitment 2: the bus routes the aperture through card hooks, both
directions.** This is now in place. The old `bus_write_hook_fn` was the wrong
shape: a single observe-after-store callback that runs after `bus->ram[addr]`
has been written, meant for passive watching such as CGA snow. EGA needs the
opposite. The write must be intercepted and transformed by the Graphics
Controller instead of hitting RAM, and reads must be intercepted too, because an
EGA read loads the four latches and may return a color-compare result rather
than a stored byte. The bus now carries a table of memory-mapped device
handlers (`bus_register_mem`, `mem_handler_t`), each a `[base, end)` range with
read8 and write8 callbacks and a `void *ctx`, analogous to the I/O port handler
table. It is checked right after A20 masking in `bus_read8` and `bus_write8`,
guarded on `mem_count` so the no-device path stays one branch. A registered
range fully owns its addresses: reads and writes route to the card and bypass
the hole, the ROM protection, and the observe-only write hook. The EGA card will
register its aperture there at open time; the bus is ready for it.

- `bus_read8` on a claimed address returns what the card's read handler gives.
  The byte is produced by the Graphics Controller: read mode 0 returns one
  selected plane and loads all four latches; read mode 1 returns the per-bit
  color-compare of the latched planes.
- `bus_write8` on a claimed address calls the card's write handler and does not
  store into `bus->ram`. The handler runs the Graphics Controller write path
  (write modes 0-2 on EGA) through the latches, set/reset, bit mask, the ALU
  function, and the Sequencer map mask, and deposits the result into the
  selected planes.

**The IBM EGA core register file** is owned by the card and built first:

- Graphics Controller (3CE index / 3CF data): set/reset, enable set/reset,
  color compare, data rotate and ALU function, read map select, graphics mode
  (read mode and write mode), misc, color don't care, bit mask.
- Sequencer (3C4 / 3C5): reset, clocking mode, map mask (plane write enable),
  character map select, memory mode.
- Attribute Controller (3C0, index and data share one port behind a flip-flop
  that Input Status 1 resets): 16 palette registers selecting from the 64-color
  EGA space, mode control, overscan, color plane enable, horizontal pel pan.
- CRTC (3D4 / 3D5 color, 3B4 / 3B5 mono, selected by Misc Output bit 0): the
  6845 superset, with the extra timing, start-address, and line-compare
  registers EGA adds. On the Wonder 800 this CRTC is wider still, enough to
  time the 800x600, 640x480, and 1056-dot 132-column modes.
- Misc Output (3C2 write / 3CC read), Input Status 0 (3C2 read, switch sense),
  Input Status 1 (3DA / 3BA read, retrace plus the AC flip-flop reset).

**The ATI Wonder 800 extension layer** sits on top of that core:

- Extension registers are indexed: index at port 1CEh, data at 1CFh. The base
  I/O address is read from the word at C000:0010 (all implementations use
  1CEh), and the index must be rewritten before each data access. The relevant
  indices in the B0h-BFh family are:
  - B1h EGA compatibility and scan control (EGA I/O and register compatibility,
    double-scan and 3-of-4 scan functions).
  - B4h Emulation Control: bit 0 enables CGA emulation, bit 1 enables Hercules
    emulation, bits 2-7 write-protect groups of IBM CRTC registers so the
    emulated timing is not disturbed.
  - B6h High-Resolution Enable: 640x400 Hercules emulation, 16-color APA with
    doubled horizontal timing, 4-color high-res, vertical-interrupt enable.
  - BBh monitor type (set by BIOS), BDh and BEh the EGA switch settings and
    clock select, B3h the configuration EEPROM interface.
  Note: these bit layouts come from the ATI chip reference, whose verbatim
  coverage is the 18800-generation silicon. The original 800 used the earlier
  16899 chip, so treat the bits as purpose-verified, not guaranteed bit-exact
  for the 1987 part. The 800+ is the better implementation target.
- Identification, from the card BIOS at C0000: the ASCII signature "761295520"
  at C000:0031 marks any ATI BIOS, and C000:0040 = "32" identifies the board as
  an EGA Wonder 800+ or compatible (C000:004C/4D hold the BIOS revision). An
  option ROM carrying these bytes is what software probes for.
- Monitor-type detection does not use a 1CEh register. Software writes an index
  to the Attribute Controller (3C0h), reads it back, and masks the low nibble:
  0 = EGA, 2 = TTL monochrome, 4 = RGB color, 8 = MultiSync.
- Emulation is not a runtime "set emulation" call for developers. It is chosen
  at power-up by DIP switches (switch 8 enables the enhanced features) and by
  the ESETUP / ECONFIG utilities, which write the choice into the EEPROM and
  flip the B4h / B1h / B6h bits. The selectable modes are EGA, CGA (ATI improves
  text to 8x14 and double-scans graphics), Hercules text, Hercules 720x348,
  special Hercules 640x400, 132x25, and 132x44. Hercules text color is
  selectable white, amber, or green, which is the same monitor-phosphor axis
  already modeled in `hgc.c`.

**Modes**, as the manual lists them against the INT 10h set-mode value in AL.
The IBM core modes come first and define the first cut:

- Standard: 0h-7h (CGA and MDA text and the CGA graphics modes), Dh (320x200
  16-color), Eh (640x200 16-color), Fh (640x350 mono), 10h (640x350 16-color,
  the EGA flagship). Rendering walks the four planes, assembles the 4-bit pixel
  per dot, and maps it through the Attribute Controller palette. EGA text is
  also planar (character codes in plane 0, attributes in plane 1, font glyphs in
  plane 2), so it cannot reuse the CGA or MDA text path.
- ATI enhanced (second cut, multisync only): 11h and 12h (640x480, 2 and 16
  color), 23h and 27h (1056x350, 132x25 text, color and mono), 33h and 37h
  (1056x352, 132x44 text), 53h (800x560), 54h and 6Ah (800x600, 16-color). All
  the enhanced graphics modes are 16-color planar, identical in memory layout to
  the EGA modes, differing only in CRTC timing and visible extent.

**Commitment 3: rendering is a per-scanline display list, shaped for a GPU.**
A frame is not rendered once from the register state as it stands at vertical
blank. Software produces raster effects by rewriting the CRTC, Attribute, and
palette registers during horizontal blank, counting scanlines off the Input
Status retrace bits: split screens (the CRTC line-compare register), per-line
palette and overscan gradients (copper bars), hardware scroll (mid-frame
start-address changes), and pel panning. The effective register state is
therefore a function of scanline, and the renderer must honour that. A frame-end
snapshot would miss all of it.

So a frame hands the renderer three things:

- The plane memory, as one contiguous uploadable buffer (ega.c already stores
  the four planes contiguously).
- A per-scanline index: one small integer per output line.
- A table of unique register-state snapshots, each the CRTC + Attribute +
  palette + Sequencer state that was live for the lines pointing at it:
  start address, row offset, line compare, pel pan, the 16 palette entries into
  the 64-colour space, overscan, and the mode flags.

Most frames have one or two unique snapshots, so the table is tiny and the
per-line array is just indices into it. Identical adjacent lines share an entry;
a split screen is two entries with the lines above and below pointing at each.
This is a display list: a per-line list of pointers to CRTC state, exactly the
structure mid-frame effects need, with the natural dedup.

To build the table the card must know which scanline a register write lands on,
so the CRTC advances with emulated time: a cycle-to-(scanline, dot) mapping, the
same cycle-accounting the speaker and the Sound Blaster pump already use. Each
write to a video register is journaled against the current scanline; at vertical
blank the journal collapses into the per-line state table. Actual pixels are not
beam-raced. Per-scanline granularity is the target and it captures the whole EGA
effect set, because EGA effects change at hblank boundaries, not mid-line.
Sub-line (beam-accurate) granularity is a VGA-era concern and is deferred unless
VGA is ever targeted.

The point of this shape is portability to a GPU. The render inputs are all
uploadable buffers, and the per-pixel work is a pure function with no machine
state read inside the loop: for an output dot (x, y), look up the line's state
snapshot, compute the planar byte and bit from the start address, row offset and
pel pan, gather one bit from each of the four planes, assemble the 4-bit index,
and map it through the palette to a 64-colour RGB. The first-cut CPU renderer
runs that function in a double loop; it transliterates to a fragment shader
later rather than being redesigned. The renderer stays a pure function of (plane
buffer, per-line state table); it never reads live registers.

Two dependencies frame the work. First, EGA has no support in the motherboard
BIOS: the real card carries its own option ROM at C0000 that hooks INT 10h, and
the bus already reserves and write-protects C0000-C7FFF for exactly this. EGA is
not usable through the BIOS until either a freely-licensed EGA (or ATI) option
ROM is mapped there or a minimal INT 10h mode handler is provided. The Wonder
800 raises the stakes a little: its BIOS also carries the C0000 signature and ID
bytes and a parameter-table hook (INT 10h, AH=12h, BX=5506h returns the CRTC
parameter table for a mode), so software that targets the card specifically
expects that ROM to be present. This is a prerequisite, not an afterthought.
Second, the shared SDL output base this card needs already exists: `struct vout`
in `vout.h` now owns the window, renderer, texture, and present path for HGC and
CGA, and the EGA card embeds one rather than copying the lifecycle a third time.

Deferred, out of scope for the first EGA cut: VGA-only features (write mode 3,
256-color chained mode, the DAC and its 18-bit palette, 400-line and 43-line
text), and the ATI enhanced modes above, which land in the second cut once the
IBM EGA core renders correctly.

**Phases.**

- E1 [done]: the planar memory engine and register core (ega.c / ega.h),
  host-independent and unit-tested in tests/egatest.c (run by `make test`). The
  four 64 KB planes and the four latches, the Graphics Controller and Sequencer
  registers over their I/O ports, the memory-map-select aperture, and the full
  CPU access path: read modes 0 and 1, write modes 0, 1, and 2, through
  set/reset, data rotate, the ALU function, the bit mask, and the map mask. Not
  yet wired to the bus or rendered.
- E2 [done]: the per-scanline render pipeline from Commitment 3, still
  host-independent and unit-tested. The CRTC, Attribute Controller, palette, and
  Misc Output registers as plain data over their I/O ports (the AC
  index/data flip-flop and its reset on an Input Status 1 read); the
  ega_line_state / ega_frame display-list structs; ega_build_frame, which fills
  a frame from the current registers (start address and offset from the CRTC, a
  palette copy from the AC); the 6-bit-EGA-color to RGBA conversion; and
  ega_render, the pure per-pixel function that assembles the 4-bit pixel from
  the four planes and maps it through the line's palette. A test renders a
  hand-laid planar pattern and a two-line frame whose second line remaps a
  palette entry, proving the per-line display-list drives the output (the
  raster-effect path).
- E3 [done]: make it live. (The cycle-linear scanline mapping and sub-line
  beam-accurate timing are deferred VGA-era refinements, not part of this
  milestone; the adapter boots, sets modes, and renders through the ROM.)
  - The per-scanline register-write journal and its replay are done
    (ega_journal, ega_build_frame_journal), so a raster effect a program
    produces is captured rather than collapsed to one state. Unit-tested with a
    mid-frame palette change recorded as register writes and reconstructed per
    line. Still pure; the host feeds it.
  - The host wrapper (egacard.c/.h) and machine wiring are done. It owns the
    core and an SDL vout, registers the video aperture (A0000-BFFFF) through the
    bus memory-handler table and the EGA I/O ports (3B4-3BA, 3C0-3CF, 3D4-3DA),
    and builds and renders a frame each vblank. Selected with --ega; the
    adapter replaces the HGC/CGA path.
  - The option ROM path is done: bus_load_option_rom maps a ROM into the
    write-protected C0000-C7FFF adapter window, --ega-rom points at it, and the
    motherboard BIOS scans and far-calls it. Verified end to end: with the ATI
    EGA Wonder 800 BIOS mapped, a DOS program sets EGA mode 10h through the
    ROM-hooked INT 10h and INT 10h AH=0Fh reads it back as 0x10 (the SM10 marker
    on the 0xE9 channel). The original ATI ROM is used only as a reference and is
    not in the tree.
  - A clean-room EGA option ROM is in the tree and building (roms/egawonder.asm,
    built with `make egarom` to _out/egawonder.rom via nasm plus tools/romsum.c
    which zeroes the option-ROM checksum). Increment 1 is done: a valid 55 AA
    header with the ATI product-ID ("761295520") and a version string, a POST
    init that programs the power-up 80x25 colour-text mode and hooks INT 10h, and
    an INT 10h set-mode/get-mode service with IBM-EGA register tables for mode 3
    (text) and mode 10h (640x350 graphics), maintaining the BDA fields. Written
    from the interface spec REF/cleanroom-atiw800.md and the recovered sequences
    in docs/ega-wonder.md; no ROM code copied.
  - Increment 2 is done: the font and the standard text modes. The ROM now
    carries the CP437 8x8 glyph set (the same font8x8.h the HGC and CGA
    renderers use, emitted to a binary by tools/font2bin.c and incbin'd, so there
    is one font in the tree) and a load_font routine that writes it into plane 2
    through the Sequencer and Graphics Controller. set-mode dispatches the
    standard text modes: 0/1 (40x25 colour), 2/3 (80x25 colour) and 7 (80x25
    mono, 3B4 CRTC base, mono palette), each with its own register table, and
    loads the font for every text mode. Verified end to end by egaromdostest
    (tests/egaromtest.asm, run by `make test`): booting --ega --ega-rom
    _out/egawonder.rom, the ROM is detected at C000:0031, modes 0/3/7 set and
    read back through INT 10h AH=0Fh with the right column counts, and the 8x8
    font is confirmed in plane 2 (a glyph reads non-zero, a space reads zero).
  - Increment 3 is done: the standard INT 10h text services. The ROM now handles
    AH=01 (set cursor shape, programs CRTC 0A/0B and the BDA cursor type), AH=02
    (set cursor position, updates the BDA and the hardware cursor), AH=03 (read
    cursor position and shape), AH=05 (set active display page, programs the CRTC
    start address), AH=06/07 (scroll a window up/down, with blank-all when the
    line count is zero), AH=08 (read character and attribute at the cursor), AH=09
    (write character and attribute), AH=0A (write character only) and AH=0E
    (teletype, handling CR, LF, backspace, bell and scrolling at the bottom of the
    screen). A small helper layer computes the regen offset for a cell, selects
    the B800/B000 segment, and programs the hardware cursor. set-mode initialises
    the eight page cursor positions and a default cursor shape. The ROM source now
    carries a `CPU 286` directive so nasm never emits a 386-only near Jcc encoding
    (0F 8xh) for an out-of-range conditional jump; on the 286 that is an undefined
    opcode and faulted POST. Verified by egaromdostest: after booting, the probe
    sets the cursor home, teletypes two characters, reads the cursor back (it
    advanced two columns), and reads the first cell back as the character written.
    The dispatch now ends in an iret, so an unhandled function is a true no-op
    rather than falling through into set-mode.
  - Increment 4 is done: the ATI/VGA detection extensions AH=1Ah and AH=1Bh. The
    ROM answers AH=1Ah (read/write display combination code), reporting the EGA
    colour code 0x04 (or 0x05 in the mono mode 7), remembering a written code in
    the BDA. It answers AH=1Bh (return functionality/state information) by filling
    the caller's 64-byte block from the BDA (mode, columns, regen length and
    start, the eight page cursor positions, cursor type, active page, CRTC port,
    rows, cell height, display combination code, colours, pages, scan lines) and a
    far pointer to a static functionality table that advertises the standard EGA
    modes and 200/350 scan lines. Both set AL to the function number to signal
    support, which is what detection-by-BIOS software (MS Word, the compilers,
    SuperCalc, WordStar) looks for. The card returns the EGA identity by default;
    the SMS VGABIOS/CGABIOS identity switch and the ext-register 0x14 bit 7 gate
    are deferred. Verified by egaromdostest reading the DCC and the state block
    back.
  - Increment 5 is done: the 8x14 font and 350-line enhanced text. The tree now
    carries the standard IBM CP437 8x14 bitmap (font8x14.h, the same public-domain
    character-ROM lineage as font8x8.h, carried with no licence header), emitted
    to a binary by the generalised tools/font2bin.c (font2bin <8|14> <out>) and
    incbin'd beside the 8x8 set. The 80-column text modes 2/3 (640x350 colour) and
    7 (720x350 mono, rendered 640x350) now use an 8x14 cell on a 350-line raster:
    their CRTC tables set max-scan-line 0x0D, vertical-display-end 0x15D (349 via
    the overflow bit) and the 350-line horizontal timing, and the cursor defaults
    to lines 11-12. set-mode selects the 8x14 font for a 14-line cell and the 8x8
    font otherwise, and load_font takes the glyph height as a parameter. The
    40-column modes 0/1 stay 8x8/200-line for now. Verified two ways: egaromdostest
    confirms mode 3 reports an 8x14 cell and 25 rows through AH=1Bh and that the
    8x14 glyph (the 'A' crossbar row) reached plane 2, and egatest asserts that the
    emulator's own ega_text_geometry derives 80x25 at 640x350 from the exact CRTC
    values the ROM programs.
  - Increment 6 is done: the INT 10h AH=11h character generator. The ROM loads
    the ROM 8x14 font (AL=01h/11h) or the ROM 8x8 font (AL=02h/12h) into plane 2
    and, for the 1xh variants, recomputes the text row count: it reads the real
    raster height from the CRTC vertical display end and divides by the new cell
    height, so 8x8 on the 350-line raster gives 80x43 and reloading 8x14 round-
    trips back to 80x25 (this is the 43/50-line path L43.COM drives as AX=1112h).
    AL=30h returns a font pointer (ES:BP), its height (CX) and the row count (DL).
    A load splits into font_plane_on (route writes to plane 2 through the A0000
    aperture), the copy, and font_plane_off (restore the odd/even text data path
    to the colour B8000 or mono B0000 window); load_font is now font_plane_on plus
    the copy. Verified by egaromdostest: AX=1112h then AH=1Bh reports an 8-line
    cell and 43 rows, AX=1111h restores a 14-line cell and 25 rows, and AX=1130h
    returns 8 points for the 8x8 block.
  - Increment 7 is done: user-supplied fonts through AH=11h AL=00h (load) and
    AL=10h (load and recompute rows). The caller passes the font at ES:BP, the
    glyph count in CX, the first character code in DX and the bytes per glyph in
    BH; the handler copies each glyph into its 32-byte plane-2 slot, copying from
    the caller's segment (set as DS) to the A0000 aperture, then restores the text
    data path and, for AL=10h, recomputes the row count. Verified by egaromdostest:
    loading one glyph (code 0x80, eight rows of 0xAA) through AX=1100h and reading
    plane 2 back returns 0xAA.
  - Increment 8 is done: the 40-column text modes 0/1 now match the enhanced
    display, running 320x350 with an 8x14 cell (on an enhanced colour display all
    of modes 0-3 are 350-line). Their CRTC table takes the 350-line vertical
    timing with a 40-column horizontal display end and a 20-word offset, and
    set-mode loads the 8x14 font for them like the 80-column modes. All standard
    text modes (0-3, 7) are now 8x14/350-line. Verified by egatest, which asserts
    ega_text_geometry derives 40x25 at 320x350 from the mode's CRTC values.
  - Increment 9 is done: the INT 10h AH=11h font-pointer calls, which complete the
    character generator. AL=20h points INT 1Fh at a caller font (ES:BP) for the
    upper 128 graphics characters. AL=21h points INT 43h at a caller font (ES:BP,
    CX points), AL=22h at the ROM 8x14 font and AL=23h at the ROM 8x8 font; each
    sets the row count from the BL specifier (0 = DL, 1 = 14, 2 = 25, 3 = 43) and
    records the points and rows in the BDA. The probe (now carrying its own
    CPU 286 directive, like the ROM, so nasm never emits a 386 near Jcc that would
    #UD on the 286) sets INT 1Fh and reads the vector back, and sets INT 43h to the
    ROM 8x8 font and confirms the vector segment is the option ROM at C000. The
    AH=11h character generator is now complete.
  - Increment 10 is done: the CGA-compatible graphics modes 4, 5 and 6. This is
    the first graphics increment that needed emulator-side rendering. ega.c gains
    ega_is_cga_graphics (a graphics mode that chains odd/even is CGA-compatible,
    unlike the native planar modes) and ega_render_cga, which reads the familiar
    16 KB CGA frame buffer out of planes 0 and 1 (frame-buffer byte N is
    plane[N & 1][N >> 1], the same mapping ega_mem_read returns, with the even/odd
    scan-line banks at offset 0 and 0x2000 and 80 bytes per line). The Graphics
    Controller shift-interleave bit picks two bits per pixel (modes 4/5, 320 wide)
    or one (mode 6, 640 wide), and each pixel indexes the Attribute Controller
    palette, so the ROM's per-mode palette (CGA palette 1 for mode 4, the cyan/
    red/white set for mode 5, black/white for mode 6) drives the colours through
    the normal EGA DAC path. egacard renders the CGA modes straight from the live
    state. The ROM adds mode-4/5/6 register tables and dispatches them, skipping
    the font load for any graphics mode (Graphics Controller Misc bit 0). Verified
    by egatest (reconstructs pixels from hand-laid planes for modes 4 and 6,
    checking the two-bit and one-bit paths and the odd-bank read) and by
    egaromdostest (sets modes 4 and 6, confirms the mode and column count, and
    round-trips a CGA-packed byte through the regen window). Still to do: the
    graphics mode 10h font path, the graphics teletype path (AH=0Eh in a graphics
    mode), the SMS identity switch and feature gate, and the enhanced modes
    (132-column, 43/50-line, Hercules, 800x600).
  - Increment 11 is done: the standard EGA graphics modes 0Dh (320x200 16-color),
    0Eh (640x200 16-color) and 0Fh (640x350 monochrome). These are native planar
    modes, identical in memory layout to mode 10h, so they reuse the planar
    renderer with no emulator change; only ROM mode tables were added. The ROM
    gains mode0D/0E/0F_block register tables and dispatches them. The two 16-color
    modes share a faithful EGA default palette (a GFX16_PAL macro now used by mode
    10h too, replacing its earlier linear 0-15 placeholder); mode 0Fh maps any set
    pixel to white. Verified by egatest (the exact CRTC extents the ROM programs
    derive 320x200, 640x200 and 640x350) and egaromdostest (sets each mode and
    reads back the mode number and column count through INT 10h AH=0Fh).
  - Increment 12 is done: character output in the native planar graphics modes
    (0Dh-10h) through INT 10h AH=09h, AH=0Ah and AH=0Eh. In a graphics mode these
    cannot write a text cell, so the ROM rasterises the glyph into the four planes.
    gfx_glyph reads the glyph from the INT 43h font pointer (set by set_mode to the
    ROM 8x8 or 8x14 font by cell height, so a bare mode set works and a user font
    loaded at INT 43h is honoured) and draws each scan line through the Graphics
    Controller: enable-set/reset supplies the foreground colour across planes and
    the bit mask selects the glyph pixels. The draw is opaque (each row is cleared
    to index 0 first) unless the colour's bit 7 asks for XOR, which uses the GC
    function unit. The teletype path advances the cursor and, at the bottom of the
    screen, gfx_scroll_up shifts the planes up one cell height with latch copies
    (write mode 1) and clears the exposed row. is_gfx_char routes AH=09/0A/0E to
    the planar path only for modes 0Dh-10h; the text modes keep the cell path.
    Verified by egaromdostest: in mode 0Dh it teletypes the full-block glyph, reads
    plane 0 back through the GC and confirms every scan line of the cell is set,
    then draws a space and confirms the cell clears to index 0 (the opaque path).
  - Increment 13 is done: character output in the CGA-compatible graphics modes
    4/5/6, which write the chained odd/even regen buffer at B800 rather than the
    planes. A draw_glyph dispatcher routes AH=09/0A/0E to the planar gfx_glyph for
    modes 0Dh-10h and to a new cga_glyph for modes 4/5/6; scroll_gfx does the same
    for the teletype scroll. cga_glyph places each glyph scan line at its banked
    offset (even lines at 0, odd at 0x2000, 80 bytes per line, four line pairs per
    8-line cell). Modes 4 and 5 pack two bits per pixel, so cga_expand widens the
    8-bit glyph row into a two-byte pair with the foreground colour in each set
    pixel's field and 0 (opaque background) in the cleared ones; mode 6 writes the
    glyph byte directly at one bit per pixel. cga_scroll_up shifts each odd/even
    bank up four banked lines and clears the exposed row. Verified by egaromdostest
    in mode 4: it teletypes the full-block glyph, reads both cell bytes and the
    odd-bank line back through B800, then draws a space and confirms the cell
    clears. This completes standard-mode character output; the enhanced modes
    (132-column text, 43/50-line, 800x600, 640x480) and Hercules remain.
  - Increment 14 is done: the ATI enhanced graphics modes 11h and 12h (640x480,
    two- and sixteen-colour) and 54h (800x600 sixteen-colour, the Wonder 800's
    headline mode). These are 16-colour planar like mode 10h, so they reuse the
    planar renderer and the graphics character writer unchanged; only ROM mode
    tables were added. Where the original ATI ROM gates these behind the monitor
    sense and the EEPROM, the clean-room ROM programs the extended CRTC directly:
    the vertical display-end reaches 480 through overflow bit 8 and 600 through
    overflow bit 9, and the line-compare register is left at its 0x1FF disabled
    sentinel so no split screen fires below 600. is_gfx_char now routes character
    output to the planar path for 0Dh-12h and 54h. Verified by egatest (the exact
    block CRTC values derive 640x480 and 800x600) and egaromdostest, which sets
    11h, 12h and 54h, reads each mode and column count back, and reads the CRTC
    horizontal and vertical display-end registers back to confirm the 800x600
    extent was actually programmed. (Still open after this increment: 132-column
    and 43/50-line text, and Hercules graphics, all finished by increments 15-16.)
  - Increment 15 is done: the ATI enhanced 132-column text modes 23h and 27h
    (132x25, 8x14 cell, colour and mono) and 33h and 37h (132x44, 8x8 cell). These
    are planar text like modes 3 and 7, so they reuse the text renderer; the ROM
    adds mode tables that program 131 character clocks (1056 pixels) wide with the
    350- or 352-line raster, and set_es_vid now picks the B000 window for every
    mono text mode by its 3B4h CRTC base rather than only for mode 7, so the wide
    mono modes write the right aperture. Verified by egatest (the CRTC values
    derive 132x25 at 1056x350 and 132x44 at 1056x352) and egaromdostest, which
    sets mode 23h, reads the mode, column count and CRTC width back, writes a
    character cell through AH=09h and reads it back to prove text output at 132
    columns, then sets the mono 132x44 mode. (Still open after this increment:
    43/50-line text and Hercules graphics, finished by increment 16.)
  - Increment 16 is done: Hercules-style monochrome graphics (720x348) for the
    ATI Wonder's Hercules emulation, consolidated under the EGA core. ega.c gains
    ega_render_herc, which reads the flat 720x348 one-bit page held linearly in
    plane 0 and lays out its scan lines across the four interleaved 8 KB banks
    (scan line y at 0x2000*(y&3) + 90*(y>>2)), producing white-on-black that the
    display layer tints with the monitor phosphor. egacard latches the Hercules
    mode-control register at port 3B8h (the EGA core ignores it) and, when
    atiega_herc_emulation reports the B4h Hercules bit set and the mode register
    selects graphics, renders the 720x348 page and presents it, bypassing the
    planar and text pipeline. Verified by egatest, which lays bytes into plane 0
    at the bank offsets and checks that ega_render_herc resolves scan lines 0, 1,
    2 and 4 to the right banks and rows. 43-line text already works through the
    AH=11h font-recompute path (covered by the CG-OK probe); 50-line needs a
    400-line raster that is not an EGA mode, so it stays out of scope. With this
    the EGA Wonder graphics-mode backlog is complete.
  - Increment 17 is done: the ATI CGA emulation flag is routed, mirroring the
    Hercules wiring. egacard latches the CGA mode-control register at port 3D8h
    (the EGA core ignores it) and, when atiega_cga_emulation reports the B4h CGA
    bit set and the register selects graphics, renders the odd/even B8000 frame
    buffer at the resolution the register names: 640x200 two-colour with the
    hi-res bit, else 320x200 four-colour. ega_render_cga was split so its pixel
    loop is reachable through ega_render_cga_at with an explicit geometry, which
    the emulation path drives from 3D8h rather than from the EGA CRTC/GC state;
    the register-driven path takes precedence over the GC-state path used for the
    INT 10h CGA modes. Verified by egatest (ega_render_cga_at at 640x200 and
    320x200 against hand-laid planes) and on a display by demos/cga_emul.asm.
  - A stopgap: Input Status 1 (3DA/3BA) toggles its display-enable and
    vertical-retrace bits on each read so the ROM's retrace-poll loops make
    progress. Real retrace timing arrives with the cycle-to-scanline work below.
  - The journal is now fed from the wrapper. egacard records each EGA register
    write into the journal tagged with the scanline the CPU cycle maps to
    (linear across the visible height for now), snapshots the frame-start
    registers, and builds each frame with ega_build_frame_journal, so a
    mid-frame register change is captured per line. Verified not to disturb the
    boot or mode-set path. The scanline mapping is cycle-linear, not true CRTC
    timing; that refinement can follow.
  - A screenshot render test is in (tests/egashot.c, run by `make test`). It
    renders the planar path to an RGBA buffer with no SDL and writes PNGs: a
    16-bar scene showing the EGA default palette, and a copper-bar scene where
    one palette index is remapped at six scanlines through the journal, so the
    replay produces horizontal colour bands. Both assert key pixels; given an
    output directory the PNGs are written there for inspection. This visually
    confirms the renderer and the per-scanline raster-effect path.
  - Planar text (modes 0-3 and 7) is in. The Graphics Controller Miscellaneous
    register's chain-odd/even bit routes even CPU addresses to the even planes
    and odd addresses to the odd planes at half the offset, so character codes
    land in plane 0 and attributes in plane 1 through one linear address space.
    ega_is_text reads GC Misc bit 0; ega_text_geometry derives the columns,
    rows, and pixel size from the CRTC; ega_render_text assembles each cell from
    the code (plane 0), attribute (plane 1), and font glyph (plane 2), mapping
    the attribute nibbles through the Attribute Controller palette. egacard
    renders the live planes directly in text mode (the per-line raster journal
    stays a graphics-mode path). Covered by egatest (odd/even memory, geometry)
    and egashot (an 80x25 scene written to ega_text.png).
- E4 [done]: the ATI Wonder 800 extension layer.
  - The extension register file is in (atiega.c / atiega.h), host-independent
    and unit-tested in tests/atitest.c (run by `make test`). It owns the indexed
    index/data ports 1CEh/1CFh and stores the documented B0h-BFh register
    family: B1h scan control, B4h emulation control, B6h high-resolution enable,
    BBh monitor type, BDh/BEh switch and clock, B3h EEPROM interface. An index
    outside B0h-BFh drops writes and floats high on a read, as an unimplemented
    register does. Helpers decode B4h into the CGA and Hercules emulation flags.
    egacard embeds an atiega_t, resets it, routes 1CEh/1CFh to it, and keeps the
    IBM core (ega.c) untouched: the extensions are read by the host layer to
    decide how to drive the core, not folded into it.
  - The enhanced extents render. The frame buffer and the display-list structs
    now span EGA_MAX_W=1056 by EGA_MAX_H=600, covering the 132-column text modes
    and 800x600. ega_geometry derives the graphics extent from the CRTC
    horizontal display-end and the vertical display-end with its two overflow
    bits (reg 07h bit 1 = vde bit 8, bit 6 = vde bit 9), which reaches 640x480
    and 800x600 as well as the IBM 350-line modes; the duplicate copy in egacard
    was folded into this core helper. ega_text_geometry bounds columns to 132
    and rows to the 132x44 maximum. Since the enhanced graphics modes are
    16-color planar, identical in memory layout to the EGA modes, they reuse the
    existing planar renderer unchanged; only the extent differs. Covered by
    egatest (geometry at 640x350/640x480/800x600) and egashot (an 800x600 16-bar
    scene and a 132x44 text scene written to PNGs).
  - Monitor-sense and switch detection are in, so the card BIOS detects a
    colour EGA display and leaves its monochrome/CGA text fallback. Two straps
    drive the detection, both recovered by tracing the version 1.03 ROM:
    - The four EGA configuration switches, sensed through Input Status 0 (read
      side of 3C2h). The BIOS cycles the Miscellaneous Output clock-select field
      (bits 3-2) and reads bit 4 each time to assemble the switch code; ega.c
      models this (ega_set_switches, the 3C2h read path), unit-tested in egatest.
      A colour strap (0x0F) makes the ROM accept the colour mode numbers; a mono
      strap makes it force mode 7.
    - The monitor-type sense at port 3CDh. This 1987 board (the 16899 part)
      reports the display there, not through the later 1CEh/1CFh index scheme.
      atiega models it (atiega_set_monitor, the 3CDh read), unit-tested in
      atitest. The `--ega-monitor` option selects the class: ega (0x60, the
      default, a plain EGA colour monitor limited to 640x350) or multisync
      (0x38, a 132-column-capable monitor). Under the EGA strap a DOS program
      sets mode 10h through the ROM-hooked INT 10h and the card enters a
      graphics mode rather than the text fallback it took before.
  - Enhanced 132-column modes work on the multisync strap. With `--ega-monitor
    multisync`, ATI's own SMS.COM (and the INT 10h modes 23h/27h/37h) make the
    ROM program the 132-column CRTC, and idealpc renders 1056x352 text. The
    earlier "capped at 350" was an artefact of testing at the EGA strap. See
    docs/ega-wonder.md for the recovered programming sequences and ATI's
    documented parameter tables.
  - The clean-room option ROM is the route to the enhanced geometry the v1.03
    original ROM gates behind its monitor class and configuration EEPROM
    (register B3h, written by ESETUP). Our ROM (roms/egawonder.asm) programs the
    extended CRTC directly, so 800x600 (mode 54h), 640x480 (11h/12h) and the
    132-column text modes (23h/27h/33h/37h) all set and render through it; see
    the E3 increments above and docs/ega-wonder.md for the mode numbers and CRTC
    tables. With the original ROM a plain DOS program still caps at 350 lines on
    the EGA strap, which is a property of that ROM, not the renderer.
  - The B4h CGA and Hercules emulation flags are routed. egacard reads
    atiega_cga_emulation and atiega_herc_emulation and, with the matching mode-
    control register (3D8h for CGA, 3B8h for Hercules), renders the card's CGA
    (320x200/640x200 from the odd/even B8000 buffer) or Hercules (720x348 mono)
    personality instead of an EGA mode. The renderer is ready for every extent up
    to 1056x600.
  - The SMS identity and feature-gate behaviour is done. SMS 2.07 recognises the
    card from the product-ID at C000:31, the enhanced-features gate (reg 0x14 bit
    7, strapped by --ega-enhanced) withholds AH=1Ah/1Bh and folds the ATI enhanced
    modes to plain IBM EGA when off, and the IBM EGA CRTC 0x11 bit-7 write-protect
    is honoured. SMS's own ENAB/DISAB bookkeeping and its VGABIOS/EGABIOS/CGABIOS
    identity switching turned out to be SMS-internal (a resident trap, no card
    access) and so are not card state to model. See the completed plan in the "ATI
    SMS identity and feature gate" section below.

### Plan: ATI SMS identity and feature gate

Goal: make ATI's own configuration utilities (SMS.COM/SMS 2.07, ATI-INFO.COM)
recognise idealpc's EGA Wonder and drive it the way they drive a real card, and
model the "ATI Enhanced Features Mode" master enable so the enhanced modes and
the ATI BIOS calls gate the way the hardware does. The design is already
recovered in REF/cleanroom-atiw800.md and docs/ega-wonder.md; this is mostly
wiring it up and confirming against the real utilities.

What is known (from REF/cleanroom-atiw800.md and docs/ega-wonder.md, with the
Phase 0 trace):
- Identification: SMS/ATI-INFO key on the option-ROM header (55AA, size, 0-sum
  checksum) and the product-ID string "761295520" at C000:31. Our clean-room ROM
  already carries all of these, so the card is recognised. (An earlier guess of a
  "21SC id at 0x40" did not hold up: the real byte at 0x40 is `31`, already
  present, and detection reads nothing else there.)
- Feature gate: internal ATI register 0x14 bit 7 enables the ATI extension BIOS
  calls (AH=1Ah/1Bh) and the enhanced modes; bit 6 selects 350- vs 200-line.
  `SMS ENAB`/`SMS DISAB` and the physical switch 8 toggle bit 7. With it clear
  the card is a plain IBM EGA. (README notes some software, e.g. early Windows,
  needs DISAB, so the toggle must work both ways.)
- AH=1Ah (display-combination code) and AH=1Bh (functionality/state, with its
  static functionality table) are gated by that bit. `SMS VGABIOS/EGABIOS/
  CGABIOS` changes the identity AH=1Bh advertises.
- The public B0h-BFh ports (1CEh/1CFh index scheme, already modelled in
  atiega.c) are the external face of the internal 0x00-0x1Dh register space; the
  feature gate lives there (0x14 maps to the BDh/BEh group in the recovered
  table). The CRTC write-protect groups are B4h bits 2-7 (stored, not honoured).

Phases:
- Phase 0 (observe, grounding) [done]. Ran SMS 2.07 and ATI-INFO under idealpc on
  a display (docs/ega-wonder.md records the trace). SMS 2.07 recognises the card
  from the "761295520" product-ID at C000:31 alone. The "21SC at 0x40" was a
  guess: the reference lists only `31` at 0x40, which the ROM already carries, and
  ATI-INFO's detection reads the 55AA signature and the 0x31 string, nothing at
  0x40. `SMS DISAB` on the command line does only a DAC probe plus a mode-3
  reprogram, with no ATI register write, so switch 8 (the strap), not a visible
  port write, is the enhanced-features master.
- Phase 1 (identity) [done]. The ROM header already carries everything the
  detection sequence in REF/cleanroom-atiw800.md keys on: 55AA, size, the 0x31
  product-ID, the 0x40 ID byte, the 0x11A version string, and a 0-sum checksum.
  No "21SC" id exists to add. ATI-INFO's garbled info display is its 800+ EEPROM
  path (out of scope, as the enhanced EEPROM modes are); the card is recognised.
- Phase 2 (enhanced-features gate) [done]. Modelled reg 0x14 bit 7 in atiega.c
  (field `gate`, read/written through 1CEh/1CFh at index 0x14, default on), with
  a host strap `--ega-enhanced on|off` (switch 8) set in egacard_init and SMS
  ENAB/DISAB able to write the bit. The clean-room ROM reads it (`ati_enhanced`
  helper) and, when clear, withholds AH=1Ah/1Bh and folds the ATI enhanced mode
  numbers (23h/27h/33h/37h/11h/12h/54h) down to their IBM EGA equivalents, so the
  board answers as a plain EGA. Covered by atitest.c and the gate-off boot in
  tools/run-egaromtest.sh (GATE-OK).
- Phase 3 (capability reporting) [done, hardware side]. The card-side work is the
  AH=1Ah DCC and the AH=1Bh static functionality table, both gated by Phase 2 and
  already correct: AH=1Bh returns an IBM EGA functionality table (modes 0-10h, 200
  and 350 scan lines), which is the documented default. A live trace of SMS 2.07
  settled the rest: SMS ENAB/DISAB and the EGABIOS/CGABIOS/VGABIOS verbs make no
  ATI register write and no ATI-private INT 10h call (DISAB does only a mode-3
  reprogram), and the menu's "ENABLED/DISABLED" line is SMS's own software notion,
  derived from the current mode and its saved config, not a hardware read-back.
  The reference agrees: identity switching is an SMS resident INT 10h trap, not a
  card register. So there is no card-side read-back to model for these, and adding
  one would be unfaithful. No 0x00-0x1Dh read-back by the utilities was observed.
- Phase 4 (write-protect) [done, scoped to what is documented]. The ATI-specific
  B4h bits 2-7 grouping is undocumented in REF/cleanroom-atiw800.md, and the
  CGA/Hercules render paths derive geometry from fixed dimensions, so a guest CRTC
  write during emulation has no effect on output: an invented B4h grouping would
  be unfaithful and unobservable, so those bits stay stored-but-unacted. The
  documented write-protect that does matter, the IBM EGA CRTC register 0x11 bit 7
  (protect registers 0-7), was missing and is now honoured in ega.c, with the
  clean-room ROM clearing it before each mode-set's CRTC loop so a mode set
  entered with the protect on still reprograms. Covered by egatest.c.
- Phase 5 (verify) [done]. atitest.c (gate register), egatest.c (CRTC protect),
  and the egaromtest harness (enhanced-on probes plus a gate-off boot asserting
  AH=1Ah/1Bh are withheld and the enhanced modes fold) all pass, and the identity
  and gate behaviour were confirmed on-display against the real SMS 2.07.

Outcome: all phases done. The live traces settled the open questions. Switch 8 is
the enhanced-features strap (modelled as reg 0x14 bit 7, host flag --ega-enhanced);
the ROM gates AH=1Ah/1Bh and the enhanced modes on it. SMS's ENAB/DISAB and its
status line turned out to be SMS-internal (no card access), so they are not
hardware to model. The only documented write-protect, the IBM EGA CRTC 0x11 bit 7,
is now honoured. What remains out of scope by design: the 800+ EEPROM configuration
path (ATI-INFO's fuller display, the extended 800x600/multisync EEPROM modes) and
SMS's resident-TSR identity switching (VGABIOS/EGABIOS/CGABIOS), neither of which
is a register on this board.

## Plan: boot a 5170 AT BIOS and run simple DOS programs

The goal is a proof of concept that boots one of the real 5170 AT BIOS images
in `bios/` (Award, AMI, Phoenix, or Quadtel) through POST and then boots DOS
from a floppy image and runs a simple program. A real AT BIOS enters 286
protected mode during POST, so protected mode is part of this PoC, not
deferred. Correctness is tuned after the PoC runs; the first aim is end to end.

The reference booted an 8 KB real-mode XT BIOS, so it never implemented
protected mode. That part is new work in the CPU. The chipset and peripheral
pieces are ported from the reference and adapted to the AT.

### Phase 1: machine bring-up, real-mode BIOS fetch

- Add `machine.c`: implement `idealpc_init`, `idealpc_reset`, and
  `idealpc_run_frame`. `idealpc.c` keeps entry, identity, SDL, and the main
  loop; `machine.c` owns construction and the step/interrupt loop.
- BIOS loader: the AT BIOS is a split even/odd 27256 pair (U27 even, U47 odd)
  that interleaves into a 64 KB image at F0000h-FFFFFh. Load and interleave,
  map through the bus, leave the reset vector at FFFF0h.
- Run loop ported from the reference: step the CPU, tick the PIT, let the PIC
  raise IRQ0, inject interrupts when IF is set.
- Port the 8254 PIT into `chipset.c` (ports 40h-43h), IRQ0 on channel 0.
- Milestone: the CPU fetches and executes from F000 and POST starts.

### Phase 2: enough AT chipset for POST to proceed

POST touches these within the first moments and stalls without them.

- MC146818 CMOS/RTC at 70h/71h, with battery RAM, the clock, and the shutdown
  status byte (0Fh) that the 286 reset-return path reads.
- 8042 keyboard controller at 60h/64h: command FEh (pulse reset), the A20 gate
  (D1h / output port), and the self-test replies POST expects.
- Second 8259A PIC (slave at A0h/A1h), cascaded on IRQ2 for IRQ8-15.
- Second 8237 DMA and the page registers; port DMA from the reference and add
  the AT's secondary controller and 16-bit channels.

### Phase 3: 286 protected mode in `cpu286.c`

The new CPU work. Enough to pass POST and to let the BIOS return to real mode.

- LGDT, LIDT, LLDT, LTR, LMSW, SMSW, and the MSW/PE transition.
- Protected-mode segment loads: read the descriptor from the GDT or LDT, fill
  the hidden descriptor cache (base, limit, access), and fault on bad loads.
- Protected-mode interrupts and exceptions through the IDT (interrupt and trap
  gates); the basic fault vectors POST relies on.
- The 286 real-mode return: the BIOS enters PM, then returns by resetting the
  CPU while keeping RAM, using CMOS shutdown byte 0Fh to resume mid-POST. Model
  the 8042 pulse-reset and a shutdown-aware reset so RAM and the resume address
  survive. Triple fault also resets.
- CALL/JMP far through the descriptor tables as far as POST needs. Task-state
  switches only if a target BIOS requires them.

### Phase 4: display and keyboard for an interactive machine

- Video: configure CMOS and the equipment word for an MDA/Hercules display so
  POST and DOS write text at B0000h, which the existing HGC module renders.
  INT 10h text services come from the system BIOS; no video option ROM needed.
- Keyboard (done): the keyboard sends AT scan code set 2, the 8042 translates
  to set 1, and scancodes reach the CPU on IRQ1. SDL key events map to set-2
  codes in `idealpc.c`, extended (e0) keys included.
  - To do: Pause/Break and PrintScreen. These use the odd multi-byte set-2
    sequences (Pause is e1-prefixed and sends no break; PrintScreen is a pair
    of e0 codes), so they need special handling in the SDL map and the
    controller. Not needed for DOS, add them when a program wants them.
- Main loop: `idealpc_run_frame`, then render, then drain SDL input per frame.

### Phase 5: boot DOS and run a program

- Floppy: NEC 765 FDC ported from the reference, reads sectors through DMA.
  Provide a bootable DOS floppy image on the command line.
- INT 19h boot: the BIOS reads the boot sector through INT 13h and jumps to it,
  DOS loads, and a simple `.COM` runs from the prompt.
- Milestone (done): a DOS prompt on screen, keyboard input works, a program
  runs. FreeDOS boots to `A:\>`, typed commands reach the shell, and a `.COM`
  prints its output and returns to the prompt.

### After the PoC

Tune correctness and fidelity: cycle timing, fuller protected mode, the CGA and
EGA display modes on the way to the ATI EGA Wonder 800, serial, parallel, and
the host filesystem. Track these here as they come up.

## Storage: AT hard disk (ATA) and host filesystem (done)

This goal is complete. idealpc emulates an AT task-file hard disk controller
backed by a flat image, and a host-directory redirector. DOS installs to the
hard disk, boots from it, and keeps files across runs, and a host directory
mounts as a DOS drive.

![Booted from the 20 MB hard disk; a file written in an earlier run survives](docs/images/hdd-boot-persist.png)

![A host directory shared through the redirector, listed and read on drive H:](docs/images/hostfs-share.png)

### Using a hard disk

Attach a flat sector image with `--hda <image>` (drive C:) or `--hdb` (D:). The
geometry is derived from the image size, and a matching fixed-disk type is
written to CMOS so POST detects the drive.

The quickest way to a bootable disk is the `demohdd` make target. It assembles
a 20 MB image with a FreeDOS C: drive on the host using mtools, with no
emulator and no interactive step, from the demo floppy and the boot blobs in
`tools/hdd/`:

    make demohdd                        # writes disks/demohdd.img
    idealpc <bios-even> <bios-odd> --hda disks/demohdd.img

To instead build a disk by hand and install DOS from inside the emulator:

    truncate -s 21411840 disk.img       # 615 x 4 x 17 sectors, CMOS type 2
    # boot the demo floppy with the blank image attached:
    idealpc <bios-even> <bios-odd> --fda disks/demodisk.img --hda disk.img
    # then inside DOS:
    #   fdisk /auto        partition and set active
    #   (reboot)
    #   format c: /s       make a FAT16 filesystem and copy the system files

Writes are flushed through to the image file, so the disk persists. Run with
only `--hda` (no floppy) to boot straight from C:.

### Persisting CMOS

`--cmos <file>` backs the battery-backed CMOS RAM with a file. It is read at
startup (if it exists) and written back at a clean shutdown, so SETUP changes
and the clock survive across runs. The hard disk and floppy geometry are still
reconciled with the images actually attached on each run, and the clock tracks
host time.

A diskless run boots straight to C: on both supported BIOSes. The CMOS
equipment byte's bit 0 is read differently by each: the AMI BIOS needs it set
or it stops POST for SETUP ("CMOS system options not set"), while the Quadtel
BIOS reads it as "floppy installed" and loops on a diskette error if it is set
with no disk. idealpc picks the convention from the BIOS signature in ROM, so
neither BIOS prompts.

### Using the host filesystem

`--hostfs <dir>` shares a host directory through the redirector. The guest
HOSTFS.COM client (installed by the demo floppy's FDCONFIG.SYS) maps the first
endpoint to drive H:. Files read and write straight through to the host
directory, no image needed.

### How it was built

The PoC was done: both BIOSes boot DOS and programs run. This goal added
persistent storage, so DOS can be installed and files kept across runs, plus a
host-directory redirector for moving files in and out without building disk
images.

Hard disk approach: emulate the AT task-file (WD1003 / ATA) register interface
at 1F0h-1F7h and 3F6h-3F7h, backed by a flat sector image. The 5170 AT shipped a
WD1003 MFM controller whose registers are the AT task-file, and ATA was defined
to be register-compatible with it, so the system BIOS already drives 1F0h for
the INT 13h drive C path with no option ROM. One flat-image implementation
covers both the ST-506-era AT interface and IDE. No MFM encoding, no SCSI, no
XT-IDE option ROM.

### Phase H1: slave PIC cascade (prerequisite) [done]

The hard disk interrupts on IRQ14, which is slave 8259 IR6 cascaded to master
IR2. A slave request now mirrors onto the master's IR2, and interrupt
acknowledge (`pic_acknowledge`) chains to the slave for its vector. This also
unblocks IRQ8 (the RTC) and the rest of the slave lines.

### Phase H2: ATA controller [done]

- New module `hdc.c` / `hdc.h`: task-file registers at 1F0h-1F7h, alternate
  status and device control at 3F6h, drive address at 3F7h.
- Flat image backing, one drive first (`--hda <image>`), a second optional
  (`--hdb`).
- Commands: IDENTIFY DEVICE (ECh), READ and WRITE SECTORS (20h / 30h) with the
  BSY/DRQ PIO handshake, INITIALIZE DEVICE PARAMETERS (91h), RECALIBRATE (1xh),
  EXECUTE DIAGNOSTIC (90h), SET FEATURES (EFh, stub), and idle/standby stubs.
- CHS and LBA addressing selected by the drive/head register LBA bit. Raise
  IRQ14 on completion unless the device-control nIEN bit masks it. IDENTIFY
  reports geometry and LBA capacity derived from the image size.

### Phase H3: CMOS and BIOS geometry [done]

- The BIOS reads fixed-disk geometry from CMOS. `cmos_set_hdd` writes the type
  byte at 12h, naming a standard type when the geometry matches one and falling
  back to the user-defined type 47/48 parameter area otherwise. The default
  20 MB image uses type 2 (615/4/17). `cmos_set_floppy` matches the floppy
  configuration to the inserted images, so a hard-disk-only run boots from C:.

### Phase H4: boot and verify [done]

- Verified with in-emulator `FDISK /AUTO` and `FORMAT C: /S` from the demo
  floppy. DOS sees C:, reads and writes persist across runs through the
  image file, and the machine boots from C: with the floppy removed.

### Phase H5: host filesystem redirector (hostfs) [done]

- Ported the reference hostfs as a virtual ISA device at port 240h, a DOS
  redirector (INT 2Fh / INT 21h) that maps a host directory to a DOS drive. The
  demo floppy's HOSTFS.COM client connects to it and mounts the first endpoint
  as drive H:. Relicensed UNLICENSE, no reference name in source or commits.

Milestone reached: DOS installs to a hard-disk image, boots from it, and a host
directory is shared as a DOS drive. A bootable demo disk builds on the host with
`make demohdd`, `--cmos` persists the CMOS across runs, and a diskless run boots
straight to C: on both supported BIOSes.

## Serial ports and mouse (done)

Two 8250/16450 UARTs at the standard AT addresses, COM1 at 3F8h (IRQ4) and COM2
at 2F8h (IRQ3), and a Microsoft-protocol serial mouse on COM1. POST now lists
the ports it probes instead of reporting "Serial Port(s): None".

Approach: port the reference 8250 UART and adapt it to the AT. Serial IRQ3 and
IRQ4 sit on the master 8259A, which already delivers, so no new interrupt
plumbing was needed. The mouse is new work: a small model that drives a UART's
receive path from host mouse events and implements the Microsoft identification
handshake. The reference UART is relicensed UNLICENSE with no reference name in
source or commits, like the other ported modules.

Out of scope (newer than the 5170 AT): the 16550 FIFO (a 1987 part; the AT UART
is the 8250/16450) and a PS/2 auxiliary-port mouse (the PS/2 and its 8042 aux
port are 1987, after the AT). The serial mouse is the AT's mouse. Two other
items once listed here, host-side serial passthrough and real baud-rate timing,
are now designed below under "Serial host backends".

### Using the mouse

The mouse is a Microsoft serial mouse on COM1, so a DOS driver set to COM1 picks
it up. Press F11 to capture the host pointer for the guest (relative mode), and
F11 again to release it. Motion and the left and right buttons are forwarded as
standard Microsoft packets.

### Phase M1: 8250/16450 UART core (uart.c / uart.h) [done]

- New module. The eight registers at base+0..7: RBR/THR (and the DLL/DLM baud
  divisor latch when LCR bit 7 DLAB is set), IER, IIR (read) and FCR (write),
  LCR, MCR, LSR, MSR, and the scratch register.
- Interrupts by IIR priority (line status, received data, THR empty, modem
  status), gated by IER and by MCR bit 3 (OUT2), which a PC requires before a
  UART interrupt reaches the PIC. Raise and lower through the master PIC.
- Loopback (MCR bit 4) so the BIOS and driver self-tests pass, with the
  transmitted byte looped straight back to the receiver. A receive FIFO and an
  external interface to inject a received byte. A THR-empty interrupt flag so an
  enabled transmit interrupt fires once per byte instead of continuously.

### Phase M2: wire two UARTs into the machine [done]

- Add the two UARTs to `struct idealpc`; `uart_init` registers 3F8h/IRQ4 and
  2F8h/IRQ3 over the eight ports each.
- Deliver received bytes at the guest's pace: when the guest reads RBR and the
  FIFO still holds data, load the next byte and re-assert the receive interrupt,
  so a driver's ISR pulls bytes as fast as it services them.
- Verify POST now lists the serial ports and that a loopback on COM2 returns
  what it sends.

### Phase M3: Microsoft serial mouse (mouse.c / mouse.h) [done]

- New module. It watches COM1's MCR: when the driver asserts DTR and RTS to
  reset the mouse, the model replies with the identifier byte 'M' (0x4D) so the
  driver detects a Microsoft mouse.
- On motion and button changes it builds the three-byte Microsoft packets (sync
  bit, left and right button bits, and the signed X and Y deltas split across
  the bytes) and injects them into the UART receive path.
- Driven from the main loop from SDL motion and button events. F11 toggles
  pointer capture (SDL relative mode) so the pointer stays with the guest.
  Per-packet deltas are clamped to the protocol range and the remainder carried
  into the next packet.

### Phase M4: boot and verify [done]

- Verified from DOS by reading the ports directly: a COM2 loopback echoes the
  byte it sends, COM1 returns the 'M' identifier when the DTR and RTS reset is
  driven, and host motion and clicks arrive as Microsoft packets with the
  correct signed deltas and left/right button bits.

Milestone reached: POST detects COM1 and COM2, a COM2 loopback round-trips, and
the COM1 mouse identifies itself and reports motion and buttons in the Microsoft
protocol. The mouse captures with F11.

## Serial host backends (S1, S2, and the S3 pipe, TCP, and sidecar done)

The UART core used to be sealed off from the host. This work opens it up: a COM
port can talk to a file, a loopback, a named pipe, a TCP socket, or a real host
serial device (tty), with the modem control and status lines handled properly.
Phases S1 and S2 are done, as are the pipe backend, the TCP backend, and the
pipe line-state sidecar from S3. The remaining S3 refinements (optional baud
pacing and optional in-emulator RTS/CTS flow control) are deferred until a use
calls for them. The design and the comparison to DOSBox and 86Box are kept
below for reference.

### Where the core stood, and the gaps S1 closed

The 8250/16450 in uart.c was a good core but host-isolated. S1 closed all of the
gaps below; they are kept here to record what was wrong and why the fix matters:

- Transmit is discarded. A write to THR sets THRE/TEMT and fires the transmit
  interrupt, but the byte goes nowhere; there is no sink.
- The modem status register is static. It is wired to CTS+DSR high at init and
  never changes except under loopback, so real DCD, RI, CTS, and DSR
  transitions cannot reach the guest.
- There is no modem-status interrupt. IER bit 3 (MSI) is defined, but
  uart_update_irq handles only received-data and transmit-empty; the MSR delta
  bits (DCTS, DDSR, TERI, DDCD) do not exist. Hardware handshaking and
  carrier-detect software cannot work until this is added.
- Baud is stored but unused; transmit completes instantly.
- The only consumer is the serial mouse, attached through a one-off
  mcr_hook/device pair on COM1. There is no general attach model, and no config
  or CLI for serial at all.

### What DOSBox-X and 86Box do (from their source)

86Box (char_serial.c + serial_ns8250.c) puts a char-device backend behind UART
callbacks. Passthrough opens a host tty (O_RDWR|O_NOCTTY|O_NONBLOCK, must pass
isatty), saves and restores termios, and carries all six lines: input via
TIOCMGET (CTS/DSR/RI/DCD), output via TIOCMBIS/TIOCMBIC (DTR/RTS) and
TIOCSBRK/TIOCCBRK (BREAK). Status is polled every 64 receive-timer ticks and
right after any MCR DTR/RTS change. Baud is set exact-or-nearest on the host;
in-emulator RTS/CTS flow control is not enabled. Other char backends exist for
file, pipe, modem, loopback, and stdio.

DOSBox-X uses CSerial subclasses: directserial, nullmodem, softmodem,
serialdummy. directserial (realport:, rxdelay:) drives real DTR/RTS out and
reads real CTS/DSR/RI/CD each poll, and passes baud to the host. nullmodem links
two emulators over TCP (or a local pipe) and tunnels line states in band: a 0xFF
lead byte then a bits byte (bit0 RTS, bit1 DTR, bit2 BREAK), with a data 0xFF
escaped as 0xFF 0xFF; remote RTS becomes local CTS and remote DTR becomes local
DSR, while DCD and RI are not carried and baud is ignored. softmodem is Hayes AT
emulation over TCP. serialdummy discards transmit and holds the inputs low.

The common thread: both model DTR/RTS outward and CTS/DSR/RI/DCD inward, and
both mostly skip baud timing on virtual links and leave RTS/CTS flow control to
the endpoints.

### The backend interface

A small backend interface sits under the UART, like 86Box's char split, but
single-threaded and non-blocking to match idealpc's frame and CPU loop (the same
cadence the Sound Blaster pump uses). Sketch (uart_backend.h):

    typedef struct uart_backend uart_backend_t;

    /* host -> UART input lines, from poll_status() */
    #define UART_IN_CTS  0x01
    #define UART_IN_DSR  0x02
    #define UART_IN_RI   0x04
    #define UART_IN_DCD  0x08

    /* UART -> host output lines, to set_control() */
    #define UART_OUT_DTR   0x01
    #define UART_OUT_RTS   0x02
    #define UART_OUT_BREAK 0x04

    struct uart_backend {
        const char *name;
        bool    (*tx)(uart_backend_t *b, uint8_t byte);   /* false = sink full */
        bool    (*rx)(uart_backend_t *b, uint8_t *byte);  /* false = none ready */
        void    (*set_control)(uart_backend_t *b, uint8_t out);
        uint8_t (*poll_status)(uart_backend_t *b);
        void    (*set_format)(uart_backend_t *b, uint32_t baud, int bits,
                              int parity, int stop);
        void    (*close)(uart_backend_t *b);
        void    *priv;
    };

The UART holds one uart_backend_t pointer. The serial mouse becomes a backend
like any other (set_control watches DTR+RTS, rx delivers packets), which retires
the special mcr_hook/device fields.

### The backends

- null: transmit discarded, inputs low. Default for an unconfigured port.
- loop: an explicit loopback backend for testing without the guest setting the
  MCR loop bit (the existing loop bit stays too).
- file: tx appends to a file; rx optionally reads from a second file. Data only;
  inputs report a fixed ready state (CTS+DSR high, DCD per option). This is the
  capture-what-the-guest-prints case.
- pipe: a named FIFO (or a pair), opened non-blocking and bidirectional; data
  only by default.
- tty: real host serial passthrough. termios save/cfmakeraw/restore; tx and rx
  by non-blocking read/write; set_control via TIOCMBIS/TIOCMBIC plus
  TIOCSBRK/TIOCCBRK; poll_status via TIOCMGET; set_format via cfsetspeed and
  c_cflag. This backend carries all six lines natively, as 86Box does.

### Signal handling

Fix the UART core first, then wire the lines:

- Add modem-status interrupt support to uart_update_irq. When poll_status shows
  a change in CTS/DSR/RI/DCD, set the MSR delta bits (DCTS, DDSR, TERI, DDCD) and
  raise the IRQ if MSI is enabled. Reading MSR clears the deltas (the read path
  already masks 0xF0; extend it to set deltas on change). TERI is edge-specific:
  set when RI falls from 1 to 0.
- On every MCR write, translate DTR/RTS to UART_OUT_* and call set_control at
  once, then re-poll status so handshake-driven software sees the response
  without waiting for the periodic poll.
- Poll poll_status from the frame loop (once per frame is ample for
  human-timescale lines), plus the immediate poll after an MCR change.
- Keep loopback: when the MCR loop bit is set, bypass the backend and feed the
  outputs back to the inputs, as the core does today.

### Baud and transmit pacing

Keep instant transmit as the default, since it is what makes the mouse and most
DOS serial I/O work now. Add an optional baud-paced transmit mode driven from
the CPU and frame loop: accumulate transmit credit at baud/10 bytes per second
(8N1) and release THRE/TEMT on schedule. This matters for timing-sensitive
terminal software and for correct back-pressure on a slow tty. It is optional so
it never regresses the mouse, and it is more honest than the reference emulators,
which ignore baud on virtual links.

### Config and CLI

New, since none exists today:

    --com1 <spec>    --com2 <spec>

where <spec> is null | loop | mouse | file:PATH | pipe:PATH | tty:/dev/ttyUSB0,
with key=val options after a comma (for example tty:/dev/ttyS0,baud=9600 or
file:out.log,rx=in.bin). A [serial] section in the conf mirrors it
(com1 = tty:/dev/ttyUSB0). COM1 defaults to mouse to preserve today's behavior;
COM2 defaults to null.

### What we can do better than DOSBox and 86Box

1. Carry the handshake lines on virtual links without corrupting data. DOSBox's
   nullmodem tunnels RTS/DTR to CTS/DSR in band, escaping data 0xFF bytes. The
   pipe backend's opt-in sidecar (pipe:PATH,lines) carries a one-byte line-state
   snapshot on a separate control FIFO, so the data FIFO stays clean (no in-band
   escaping to corrupt binary transfers). Default stays data-only for simplicity
   and interop.
2. Real baud pacing, optional. Neither reference paces virtual links; our opt-in
   paced transmit gives correct timing and back-pressure without the cost when
   it is not wanted.
3. True modem-status interrupts and optional in-emulator RTS/CTS flow control.
   Fixing MSI (which idealpc lacks entirely) lets us optionally honor a backend's
   CTS to gate transmit, real hardware handshaking that both references leave to
   the endpoints. Opt-in per port.
4. One backend model, mouse included. Folding the mouse into the backend
   interface removes the special-case hook, so every future device (a second
   mouse, a null-modem game link, a plotter) uses the same tested path.
5. No threads. Non-blocking descriptors polled on the existing loop keep the
   design single-threaded, avoiding the locking the reference socket backends
   carry.

### Phases

- Phase S1 [done]: the backend interface (uart_backend.h/.c), the MSI and
  MSR-delta core fix in uart.c, and the null and file backends, unit-tested in
  tests/uarttest.c (run by `make test`). The serial mouse stays on its existing
  MCR hook; a port with no backend behaves exactly as before.
- Phase S2 [done]: the tty backend (termios plus the TIOCM ioctls) and the loop
  backend, with the --com1/--com2 CLI and the [serial] config section to select
  a backend per port (mouse, null, loop, file:PATH[,rx=PATH], tty:DEV[,baud=N]).
  Choosing a non-mouse backend on COM1 detaches the mouse. The tty path was
  verified round-tripping over a pty; it is not in `make test` because a pty
  would make the run nondeterministic.
- Phase S3 [mostly done]: the pipe backend is done (uart_pipe_open, a pair of
  named FIFOs PATH.in / PATH.out, selected with pipe:PATH). The role-swap
  convention is done too: pipe:PATH,swap reverses the roles (read .out, write
  .in) so two idealpc instances sharing one path cross over directly with no
  external bridge, and the roles line up with 86Box's serial Named Pipe
  server/client. Verified end to end: two instances on one path, one swapped,
  exchanged tagged greetings with no socat. The TCP backend is done as well
  (tcp:[HOST:]PORT[,listen]): a raw byte stream with lazy connect/accept so
  either end may start first, verified with two instances (one listen, one
  connect) exchanging greetings over a socket. The pipe line-state sidecar is
  done (pipe:PATH,lines): an opt-in second FIFO pair PATH.ctl.in / PATH.ctl.out
  carries the guest's DTR/RTS out of band and crosses the peer's DTR/RTS onto
  the guest's DSR+DCD and CTS as a null-modem cable would, leaving the data FIFO
  clean (no in-band 0xFF escaping). Verified with two instances (one swapped),
  each raising DTR+RTS and reading the peer's lines back in the MSR (0xB0 =
  CTS+DSR+DCD). The rest of S3 is deferred until a use calls for it: optional
  baud-paced transmit and optional in-emulator RTS/CTS flow control. Both can be
  added opt-in later without disturbing the backends that exist.

### Cross-emulator links and networking

Two host-side paths connect an idealpc guest to another emulator (86Box,
DOSBox-X) or a real network: a serial null-modem and Ethernet. These are the
only interop paths. The parallel port is not a general cross-emulator link; it
carries a printer, the Disney/Covox DAC, or PLIP, and nothing else.

Serial null-modem (the simple, already-interoperable path). idealpc's pipe
backend already uses the PATH.in / PATH.out FIFO-pair convention 86Box's serial
Named Pipe device uses on Linux and macOS, so the data plane for idealpc <->
86Box is built on both sides. The role-swap (client/server) convention is done:
pipe:PATH,swap reverses idealpc's .in/.out so two instances share one path and
cross over directly with no socat bridge, matching 86Box's server/client roles;
it was verified with two idealpc instances exchanging tagged greetings over one
path. The TCP socket backend is done too (tcp:[HOST:]PORT[,listen]): a raw byte
stream with lazy connect/accept so either end may start first, verified with two
idealpc instances (one listen, one connect) exchanging greetings over a socket;
it reaches DOSBox-X's nullmodem in transparent mode and idealpc <-> idealpc
across machines. The line-state sidecar carrying DTR/DSR + RTS/CTS across the
link is done too (pipe:PATH,lines, an out-of-band FIFO pair). Three-wire
protocols (Kermit, XMODEM) need none of this; MS-DOS Interlnk and LapLink serial
use the handshake lines, so they want the sidecar, which is now available.
idealpc's serial transport both ways, the two-emulator crossover, and the
handshake-line crossover are all proven end to end (idealpc <-> idealpc); the
one unverified link is 86Box's own pipe endpoint, which needs the 86Box GUI to
drive.

Ethernet, via PLIP on the parallel port. idealpc's Ethernet story is PLIP: the
guest's PLIP packet driver (Linux plip, DOS plip.com) drives the parallel port,
idealpc plays the PLIP peer, and complete Ethernet frames bridge to a host
network backend. Two consequences from 86Box's framing, which REF/plip-parallel-
framing.md documents as authoritative on net_plip.c:

- Cross-emulator Ethernet does not require matching 86Box's PLIP wire framing.
  Each emulator runs its own parallel-side PLIP peer for its own guest and meets
  the other as ordinary Ethernet frames on a shared host network (a tap bridge or
  SLiRP). The doc's own "path 2", the network-peer side, is exactly this: you
  exchange Ethernet frames with the backend, not PLIP nibbles. So the framing doc
  specifies idealpc's PLIP peer only for serving idealpc's own guest.
- The framing is fully specified, so the peer can be built faithfully from the
  doc: a half-duplex 4-bit nibble handshake, a length(2 B LE) / payload(N) /
  checksum(1 B additive) frame, status idle 0x80, transmit-wakeup ack 0x08,
  receive-ready 0xc7, peer nibble in status bits 3-6 with bit 7 the strobe,
  control bit 4 (ackIntEn) gating the parallel IRQ, a one-second handshake
  timeout, and a receive deferred to the next bus clock.

idealpc's parallel port today vs what a PLIP peer needs:

- Register surface (data latch base+0, status base+1, control base+2, port IRQ):
  present; PLIP reuses it.
- Write hooks into a state machine: missing. The peer must react to each data-
  and control-register write; today writes only latch and feed the DAC. Add a
  device that owns the port and consumes writes, the same ownership pattern the
  DAC and the printer handshake already use.
- Peer-driven status: missing. Status must return the peer's driven nibble and
  strobe (0x80 / 0x08 / 0xc7 / nibble<<3) while PLIP owns the port, overriding
  the printer-ready value, again the DAC-override pattern.
- A timer: missing. PLIP needs the one-second timeout and the next-bus-clock
  deferred receive; the parallel port has no tick (the printer handshake is
  computed lazily, which is not enough). Add a parallel tick or timer hook.
- A host network backend: missing entirely; idealpc has no networking. A SLiRP
  (user-mode NAT) or tap backend is the substantial new subsystem the Ethernet
  path depends on, and its real gating cost.

Scope: the PLIP peer state machine is medium and unit-testable against a register
transcript built from the framing doc; the network backend is the large piece and
the prerequisite. Both are deferred until the networking subsystem is wanted.

Parallel port policy. The parallel port is reserved for a printer that dumps to a
host file (done) or a socket (output only, reusing the Centronics handshake; a
small backend), the Disney/Covox DAC (done), and PLIP (above). It is not used for
LapLink or Interlnk parallel transfer: 86Box implements neither (its LPT network
device is PLIP only; LapLink/Interlnk/DCC are explicitly out of its tree), so
there is nothing to interoperate with, and the serial path already carries
Interlnk and LapLink between emulators.

## CPU conformance (80286 instruction correctness)

The CPU core was exercised against the SingleStepTests 80286 real-mode vectors
(about 1.44 million per-opcode tests captured from a Harris 80C286, each with an
initial and final CPU and memory state). Real-mode conformance rose from 85.8%
to 99.04% of the vectors (1,425,347 of 1,439,215). Ignoring the officially
undefined flags (the runner's `-F` switch), 1,439,030 of 1,439,215 pass
(99.987%); only 185 are real result mismatches. The remaining failures are
deeply undefined behaviour or obscure fault corners, described at the end.

The harness lives in `tests/` and builds with the CPU core; only the vector
corpus is third-party and stays out of the tree. The harness (`tests/cputest.c`
plus the `.MOO`/`.MOO.gz` decoder `tests/moo.c`) links this `cpu286.c` against a
flat 16 MB memory (its own `bus_read`/`bus_write` and PIC stubs, since the
machine bus caps RAM at 1 MB with video holes that these tests do not expect),
decodes the binary vectors, sets each initial state, single-steps to the
trailing HALT, and compares the final state. Run it with `make conformance`
(point `CORPUS` at a directory of vectors; pass `-F` or `-v` through
`CPUTEST_FLAGS`). A separate `tests/loadall.c`, run by `make test`, checks the
undocumented LOADALL (`0F 05`) against the documented state-table layout, since
that opcode is absent from the SingleStepTests corpus.

What was corrected:

- Fault return address. A fault (divide error, BOUND, invalid opcode, #NM)
  pushes the address of the faulting instruction, not the following one. The
  CPU now restarts IP to the instruction start before vectoring.
- BOUND with a register operand faults as #UD; IDIV INT_MIN / -1 faults as #DE
  instead of invoking C undefined behaviour.
- Shift and rotate flags. Shifts set AF (SHL leaves AF as result bit 4, SHR and
  SAR set it); the count-1 OF formulas now apply for every shift count, and the
  rotate OF formulas likewise, matching the 286 for shift-by-CL and by imm8.
- Real-mode segment limit. A word operand at offset FFFFh crosses the 64 KB
  segment limit and faults (#GP, or #SS for a stack-segment access) instead of
  wrapping as the 8086 did. The fault unwinds to the step loop with longjmp.
  Enforced in real mode only; protected-mode descriptor limits are left to that
  path. POST and DOS boot unaffected.
- String-op fault state. The 286 does not fully restart a string instruction:
  each memory access advances its index register before it can fault, so a
  faulting access leaves the pointer advanced. CMPS reads the destination
  (ES:DI) before the source, and REP decrements CX before the element access.
- BCD. AAA/AAS propagate the carry out of the AL adjust into AH (AX +/- 0x106);
  their SF/ZF/PF come from AL before the nibble mask, and OF is the signed
  overflow of the adjust. DAA/DAS set OF the same way. All four pass fully.
- MUL/IMUL undefined flags. The officially-undefined SF/ZF/PF come from the high
  half of the product (AH for byte, DX for word, product high word for the
  three-operand IMUL) and AF is set.
- Instruction length limit. The 286 caps an instruction at 10 bytes including
  prefixes. Fetching an 11th byte raises #GP(0) with the instruction's own
  address. This is the real behaviour behind the old "multiple segment override"
  fault corner. Enforced in `fetch_u8`, so it fires during operand decode before
  the instruction commits.
- Fault restart of stack instructions. ENTER, PUSHA and POPA restore the
  registers they touch (SP, plus BP for ENTER and the popped GP registers for
  POPA) when a stack access faults part way through, so the instruction can be
  retried; the words already written to the stack stay written.
- Reserved encodings. MOV-to-CS, MOV Sreg reg 4-7, and the undefined ModRM reg
  fields of 8F/C6/C7/8C/FE/FF-/7 raise #UD. C6/C7 fetch their immediate before
  that check so an over-length encoding reports the length #GP first.
- BCD and shift flag corrections, and the SBB operand fix for the AF/OF borrow
  chain, all validated by the test286.asm stream (see the protected-mode
  fidelity section).
- DIV/IDIV flags on normal completion. Intel documents these as undefined, but
  the Harris 80C286 is deterministic, and the behaviour was recovered from the
  test captures. SF/ZF/PF come from the remainder (signed for IDIV), AF is
  always set, CF equals OF, and CF/OF carry the borrow of the final trial
  subtraction in the shift-and-subtract loop for DIV, or the sign of the divisor
  for IDIV. See set_div_flags in cpu286.c.

Deliberately not modelled:

- DIV/IDIV flags on a quotient-overflow fault (about 11,200 vectors). When the
  division overflows and raises #DE, the flags the processor leaves come from an
  internal state at the point overflow is detected, which is data-dependent and
  not captured by any derivable result-based rule. A systematic search over
  candidate sources left SF and PF at chance, so these stay unmodelled.
- AAD OF (about 2,432 vectors) and the flags left by AAM with a zero operand
  (about 11): undefined, the same microcode-state class.
- A few hundred fault-corner vectors: the exact CX value when a REP string op
  faults mid-run. Obscure and of no practical consequence.

## Protected-mode fidelity (phases P1-P5 done)

The goal is to make 286 protected mode faithful beyond the happy path. The five
planned phases are implemented: descriptor and segment-load checks (P1), far
control transfers honouring privilege (P2), call gates with stack switch and
parameter copy (P3), hardware task switching (P4), and privilege-raising
interrupt delivery with the matching IRET (P5). Each phase was gated on the
real-mode conformance suite staying put and both BIOSes still POSTing and
booting.

The `test286.asm` CPU tester (run as a replacement BIOS) now reaches POST FFh:
every self-checking test from real-mode init through VERR/VERW/LAR/LSL passes.
Getting there fixed a batch of CPU bugs: MOV-to-CS #UD, LMSW cannot clear PE,
the CLI/STI/IN/OUT IOPL and HLT CPL privilege checks, the software-INT
gate-DPL check, interrupt/trap-gate target validation, LTR rejecting a busy
TSS, read-only-segment write protection with byte-granular limits, real
VERR/VERW/LAR/LSL, the segment accessed bit, and the SBB auxiliary/overflow
flags (which also raised the real-mode suite). Its arithmetic observation
stream matches the Harris 80C286 reference on all but the two IDIV word
quotient-overflow rows, a documented silicon quirk left unmodeled. The
per-segment #TS and fault-precedence refinements once noted under P5 are now
done.

For the original starting point: PE entry worked, descriptors loaded without
checks, IDT interrupt and trap gates were delivered assuming CPL 0, the
descriptor-table instructions existed, and the BIOS returned to real mode by
triple fault or 8042 reset. What was missing was every protection mechanism:
descriptor checks and faults, privileged control transfers, call gates, and
hardware task switching.

Validation is headless and in-session; no test is vendored into the tree. The
small protected-mode programs under `REF/80286_programming` (one feature each:
call gates, LDT, ring 3, task switch, traps, triple fault) boot their own GDT
and display at CGA color text (B8000h), which is not rendered yet, so they are
checked by inspecting video RAM and CPU state rather than by eye. `test286.asm`
runs as a replacement BIOS and emits POST codes to a diagnostic port, halting
with FFh on success, for a broad protected-mode and task-switch signal.

### Phase P1: descriptor checks and segment-load faults [done]

Add the present bit (#NP), type, and privilege (#GP, with the selector error
code) checks to descriptor reads and segment loads, and enforce descriptor
limits in protected mode (the real-mode FFFFh word-wrap fault generalises to the
cached limit, including expand-down data segments). Validate with `ldt` and
`ptr_validn`, and confirm AMI and Quadtel still POST.

Done. DS/ES/SS loads through `load_seg_checked` validate the descriptor type
and privilege and raise #NP, #GP, or #SS with the selector error code. Null
selectors load a null descriptor (DS/ES) or fault #GP(0) (SS). `check_limit16`
enforces the cached limit in protected mode, including expand-down data
segments, in addition to the real-mode FFFFh word-wrap. Verified against a
scratchpad protected-mode load harness; both AMI and Quadtel POST and boot.

### Phase P2: protected-mode control transfers [done]

Far CALL, JMP, and RETF to code segments honouring CPL, DPL, RPL, and the
conforming bit, at the same privilege level first. Validate with `hellop` and
`ldt_code`.

Done. `load_cs_far` validates the target of a far JMP/CALL (direct and
indirect): the descriptor must be a code segment (system descriptors, which are
gates and TSSes, are a later phase), conforming code needs DPL <= CPL,
non-conforming code needs RPL <= CPL and DPL == CPL, and the segment must be
present. It raises #GP(sel), #GP(0) for a null selector, or #NP(sel), and forces
the loaded CS RPL to the unchanged CPL. `load_cs_return` applies the matching
rules to RETF and IRET at the same privilege level; an outer-privilege return
(RPL != CPL) is left to a later phase. CALL and the returns validate before
touching the stack, so a fault is restartable. Verified against the scratchpad
far-transfer harness; both AMI and Quadtel POST and boot.

### Phase P3: call gates [done]

Far CALL and JMP through a type-4 call gate, including a privilege increase with
a stack switch (SS:SP from the TSS) and parameter copy, and RETF that returns
across privilege levels. Validate with `callgate`, `cgate_param`, `ring3`, and
`stakp`.

Done. `far_call` and `far_jump` resolve call-gate descriptors: they check the
gate privilege (max(CPL, RPL) <= gate DPL), read the destination selector and
offset from the gate, and validate the target code segment. A JMP may use a gate
only without a privilege change. A CALL through a gate to a more privileged
level takes SS:SP for the new level from the TSS, validates the inner stack,
copies the gate's parameter words from the old stack, and pushes the caller's
SS:SP and return address. `far_return` handles RETF across privilege levels: it
restores SS:SP from the inner stack, adds the parameter-byte count to the
restored SP, and nulls a DS or ES that the outer level may no longer reach. LLDT
and LTR now load their descriptor caches so the TSS base is available. All paths
validate before writing the stack. Verified against the scratchpad call-gate
harness, including a full CPL3 -> CPL0 -> CPL3 round trip with parameter copy;
both AMI and Quadtel POST and boot.

### Phase P4: hardware task switching [done]

CALL and JMP to a TSS descriptor (types 1 and 3) and through a task gate (type
5), and INT through a task gate. Save and restore the 44-byte 286 TSS, set the
task-switched bit, and handle the NT flag and the IRET task return. This is the
`TODO` in `cpu286.c`'s LOADALL/TSS area. Validate with `tasksw`, `taskgate`,
`int4_tgate`, and `triplef`.

Done. `task_switch` saves the outgoing registers into the current TSS, loads the
incoming task (registers, flags, LDT, and segment caches), points TR at it, and
sets the MSW task-switched bit. `far_call`/`far_jump` reach it for a TSS or task
gate; the IDT path reaches it for a task gate; IRET with NT set returns through
the TSS back link. Busy-bit and link bookkeeping follows the reason for the
switch: a JMP frees the old TSS and takes the new one, a CALL or interrupt keeps
the old TSS busy and links it with NT so the new task's IRET returns, and an
IRET task return frees the current TSS. LTR now marks its TSS busy. NT is kept
out of the general flag mask (the Harris reference shows real-mode POPF does not
set NT or IOPL) and is managed only in the switch path. Verified against the
scratchpad harness: CALL/IRET, JMP, and INT-task-gate round trips each confirm
the resumed task, the marker the inner task wrote, and the restored busy bits.
Both AMI and Quadtel POST and boot.

### Phase P5: interrupt privilege and error codes [done]

Stack switch when an interrupt or trap gate raises privilege, push error codes
for the faults that carry them, and get fault precedence right (including the
protected-mode fault corners deferred from the conformance work). Validate with
`trap0` and `int4`, and broadly with `test286.asm`.

Done. An interrupt or trap gate whose target code segment is more privileged
than the current level switches to that level's stack (SS:SP from the TSS) and
pushes the caller's SS:SP ahead of the FLAGS/CS/IP frame; IRET reverses it,
restoring SS:SP and nulling now-inaccessible DS/ES on a return to a less
privileged level. Error codes already rode the frame from the P1 fault work.
Verified against the scratchpad harness: an INT from CPL3 through a gate to a
CPL0 handler switches stacks, builds the frame, and returns across the boundary.
Both AMI and Quadtel POST and boot.

The gate-DPL-vs-CPL check that blocks a software INT to a more privileged
vector is now in, driven out by `test286.asm`. The two refinements once left
open are now done. A task switch validates each incoming segment register
(ts_load_seg): a bad selector for CS, SS, DS, or ES raises #TS with the
selector, a not-present segment raises #NP (or #SS for the stack), and the new
CS RPL sets the task's privilege level. Fault precedence needed no change: every
segment-load and control-transfer path already checks the present bit last, so
an invalid-type absent segment reports #GP or #TS rather than #NP, as the 286
does. The pmtest harness covers each of these with test_task_badseg.

## Candidate goals (planning menu)

With the CPU, protected mode, storage, serial, and the MDA/CGA/HGC displays in
place, these are the open directions laid out as the next goals to pick from.
Two of the originally listed options have already landed: the AT hard disk and
host filesystem (the storage section above, built as an ATA/IDE controller plus
hostfs), and the serial ports and mouse. The rest remain.

### Misc peripherals

- PC speaker (done, including PWM/PCM). speaker.c opens an SDL3 audio stream and
  renders the effective speaker output, the logical AND of port 61h bit 1 and
  the PIT channel 2 output. It uses a push model: the emulation thread records
  every output transition at its emulated cycle (port 61h writes and channel 2
  toggles) and integrates the single output bit over each 1/44100 s window, then
  queues the frame's samples to SDL. A one-pole DC blocker removes the resting
  offset. This one integrator covers both idioms at once: the normal square-wave
  beep (channel 2 in a periodic mode, both bits set) and direct bit-1 toggle
  playback (PWM/PCM "RealSound", where software pins the timer output high and
  flips bit 1 itself). A missing audio device is not fatal; the machine runs
  silent. Verified with a frequency test on both paths (PIT tone and a direct
  toggle) within 0.1% of the programmed value. This work also fixed a latent PIT
  bug: mode 3 with an odd reload decremented past zero and never toggled, so odd
  beep divisors (the common BIOS case) had produced no channel 2 output.
- Parallel port (done, LPT1-3). parallel.c implements standard SPP ports with
  the data, status, and control registers: LPT1 at 378h/IRQ7, LPT2 at 278h/IRQ5,
  and LPT3 at 3BCh. Each port is always present, as the hardware would be; the
  data latch reads back so BIOS POST detects it. LPT3 lives inside the mono
  adapter's 3B0h-3BFh block (where the real MDA/Hercules card put its printer
  port); it is registered before the display claims that block, so its three
  registers take precedence for those ports while the CRTC registers are
  untouched. A byte is latched on the rising edge of the Strobe control bit (the
  Centronics handshake) and appended to a host file given with --lpt (LPT1), so
  DOS PRN/LPT1 printing lands in a file. The status register reports a ready,
  online printer with paper, and an acknowledge raises the port's IRQ when the
  control IRQ-enable bit is set (printing is normally polled, so this is
  secondary). The LPT1 data-write and strobe-latch paths also feed the LPT DAC
  audio (see below). Verified with a unit test that drives the ports through the
  bus like INT 17h and checks per-port sinks, status, and readback.
- Joystick / game port (done). gameport.c implements the analog game port at
  201h: four axis one-shots and four buttons. A write fires the one-shots; each
  axis bit then stays high for 24.2 us + 1100 us * position, timed in emulated
  CPU cycles so the durations are real time and a game's runtime calibration
  lines up. The top four bits are the button lines, active low. A connected SDL
  gamepad maps its left stick to the two axes and A/B to buttons 1 and 2, polled
  once per frame with hotplug handled. With no joystick the port reads 0xF0, so
  detection code sees an empty port and does not hang. Verified with a unit test
  of the per-axis timing, button polarity, and the empty-port read.

### Audio

The PC speaker (above) established the SDL3 audio output path. It was factored
into a shared audiostream module (audiostream.c): a one-channel push-model
renderer that integrates a time-varying output level over each 44100 Hz window,
DC-blocks it, and queues it to an SDL stream. Several streams opened on the
default device mix in SDL, so each source owns one.

- Covox Speech Thing / Disney Sound Source (done). lptdac.c hangs an 8-bit DAC
  off the LPT data lines, selected with --lpt-audio covox|disney. Covox is a
  bare R-2R ladder: the DAC follows each byte written to the data register, so a
  data-port write latches the output level. The Disney Sound Source adds a
  16-byte FIFO clocked on the strobe and played out at about 7 kHz; the FIFO
  fill drives the LPT busy line its driver polls. Both feed the shared
  audiostream and mix with the speaker. Verified with a frequency test on both
  paths within 0.1% of the programmed value.
- AdLib (OPL2 FM): the synthesis core is done (opl2.c). It is a standalone
  YM3812: nine two-operator channels, FM and additive connection with operator
  feedback, the four OPL2 waveforms, per-operator ADSR envelopes with key
  scaling (rate and level), a tremolo/vibrato LFO, and the two detection
  timers. The signal path is the hardware's log-sine plus exponential, with all
  attenuations summed in the log domain; the tables are generated from the
  documented formulas at reset rather than copied from another emulator, so the
  module stays unlicensed. Percussion (rhythm) mode is done too: the 0xBD
  register retasks channels 6-8 into bass drum, hi-hat, snare, tom-tom, and top
  cymbal, with the hi-hat and cymbal mixing two operators' phase bits and a
  23-bit noise LFSR feeding the hi-hat, snare, and cymbal. A unit test
  (tests/opl2test.c) confirms a programmed note comes out on pitch, a 6 dB
  total-level step halves the amplitude, a slow attack ramps, the timers raise
  the status flags on the AdLib detection sequence, percussion is audible, and
  the noisy hi-hat is distinct from the tonal bass drum. The chip is wired to
  the machine by adlib.c: an AdLib card at ports 388h/389h, installed with
  --adlib (or [adlib] enable in the config). It owns an SDL audio stream fed
  the chip's 49716 Hz output (SDL resamples to the device) and maps emulated
  CPU cycles to that fixed rate; register writes and status reads catch the
  audio and the detection timers up to the current cycle first, so note timing
  is sample-accurate and the presence test sees the timer flags on time. The
  ports answer even when the audio device fails to open, so detection still
  works on a silent host. Remaining: a Sound Blaster (OPL mirror ports, DSP,
  DMA playback) on top of this.
- Sound Blaster: builds on the OPL2 above, plus DSP command handling and DMA
  playback.
  - The DSP core is done (sb.c/sb.h, standalone and unit-tested like the OPL2
    core). It models an 8-bit mono DSP reporting version 2.01: the reset
    handshake, command and argument assembly at the command port, the reply
    FIFO (version, identify), the time-constant rate decode, direct DAC, and
    single-cycle and auto-init DMA block accounting with the 8-bit interrupt
    and its status-port acknowledge. It is host-independent: the caller walks
    the DMA channel and feeds each byte in through sb_dsp_dma_byte.
  - The host wrapper is done (sbcard.c/sbcard.h). It installs a card at 220h
    (IRQ7, DMA1) with --sb or [soundblaster] enable: the DSP ports, the OPL2
    mirror at 228h/229h and 388h/389h (the latter yielding to a separate
    --adlib card if present), the DMA channel 1 pump paced at the programmed
    rate, the block-completion interrupt onto the PIC with its status-port
    acknowledge, and the FM plus PCM mix into one SDL stream. The pump is
    driven in small steps from the CPU loop so block interrupts fire and are
    acknowledged one at a time rather than collapsing across a video frame, and
    it runs even when the audio device fails to open, so detection holds on a
    silent host.
  - High-speed DMA is done (the SB 2.0 commands 0x90 auto-init and 0x91
    single-cycle). Each takes its length from the preceding 0x48 block size and
    no arguments of its own, and starting one puts the DSP in high-speed mode:
    the command port is then ignored until a DSP reset, which is how the higher
    sample rates are reached. The reply FIFO and the status-port interrupt
    acknowledge keep working, since those are other ports, so a driver can still
    service each auto-init block. The host pump needs nothing extra: the PCM
    resampler already paces any rate below the 49716 Hz output clock, and 8-bit
    mono tops out at 44.1 kHz.
  - Validated against real DOS code: a real-mode program booted under FreeDOS
    (AMI 5170 BIOS) ran the genuine SB sequence over port I/O - DSP reset
    handshake (0xAA), version query (2.01), then two 8-bit DMA blocks
    programmed on the 8237 with a hooked IRQ7: a normal single-cycle block
    (0x14) and a high-speed single-cycle block (0x48 block size then 0x91).
    Both played and their interrupts fired and were acknowledged, reproducibly.
    This is the path a game's SB driver takes.
  - That probe is kept as tests/sbtest.asm and wired into `make test` through
    the `sbdostest` target (tools/run-sbtest.sh). It assembles the probe, boots
    it headless on a FreeDOS floppy with --sb, and checks for the pass marker
    (SDV02.01PASSH, which prints only when both the normal and the high-speed
    block interrupt) on the 0xE9 channel. The runner self-guards: it skips
    without failing when the
    emulator is not built, or when nasm, mtools, the BIOS, or the floppy are
    missing, so `make test` still passes on a bare checkout. The BIOS and floppy
    paths are overridable (SB_DOS_BIOS_E/O, SB_DOS_FLOPPY); the Award BIOS does
    not boot headless, so the defaults use the AMI BIOS.
  - Target reached: the card above is a Sound Blaster 2.0 (CT1350): DSP 2.01,
    8-bit mono, auto-init and high-speed DMA. That is the agreed upper end. The
    SB 2.0 is single-OPL2 mono by design, so the FM here is complete.
  - Out of scope: the SB Pro and later generations (the mixer chip, 8-bit
    stereo DMA, dual-OPL2 or OPL3 FM, and 16-bit SB16 audio). The CT1350 has
    none of these.
  - Optional remainder within CT1350: ADPCM playback (the 2:1, 3:1, and 4:1
    compressed-PCM DMA commands). A CT1350 supports it, but few titles rely on
    it; it can be added later if a target program needs it.

### Display: EGA Wonder 800 remainder

The EGA design and first cut are specified in the display section above (the IBM
EGA core, built on the already-landed bus memory-handler table and shared vout).
Two display goals from the planning discussion sit inside that effort:

- Text modes for the Wonder 800 target: 720x350 monochrome and 640x350 color
  scanout, with the two text fonts the card uses (9x14 monochrome and 8x14
  color).
- Monochrome graphics modes: the card's Hercules-style and CGA-style monochrome
  graphics, consolidated under the EGA core rather than kept as the separate
  flat-window HGC and CGA paths.

## Device-model hardening

The device-model survey for the ideal-bios project found bugs and gaps in the
emulated hardware, recorded in `docs/idealpc-shortcomings.md`. This section
triages every finding there and places it on a schedule. Each entry below names
the finding, its disposition, and the reason. Line numbers in the source doc may
drift; the file, port, or function name is the stable reference.

The guiding principle follows the project's goal. idealpc is a faithful IBM
5170 AT (80286), meant to run that machine's software: DOS 3 through 6, Windows
2.x and 3.0 standard mode, and HIMEM/XMS. The schedule is set by fidelity to
that machine, not by waiting for a program to crash.

- A memory-safety defect is fixed first, then a silent success that hides an
  error from the guest (both done above).
- Fundamental AT behavior is implemented proactively, before a consumer appears.
  The failure mode of a missing fundamental is a hang or a wrong result on
  period software, discovered by crashing, which is a poor way to find it. "Wait
  until a guest needs it" is not an acceptable disposition for anything the real
  AT hardware or a stock AT BIOS relies on.
- Deferral is reserved for genuinely optional fidelity, and each deferred item
  names a concrete reason rather than "until something needs it".
- Features newer than the 5170 AT are out of scope, and their absence is
  faithful, not a gap. Each is called out so it is not mistaken for missing
  work: the PS/2 auxiliary-port mouse (PS/2 is 1987, after the AT), the port 92h
  fast-A20 gate (a PS/2 and late-clone addition), and the 16550 UART FIFO (a
  1987 part). The AT's own equivalents, the serial mouse, the 8042 A20 gate, and
  the 8250/16450 UART, are the targets, and the first two are already present.

The earlier note that some items "run off the PIT by BIOS design" refers to the
separate ideal-bios effort. idealpc boots stock AMI and Quadtel BIOSes, which
use the real AT mechanisms, for example the RTC periodic interrupt for INT 15h
waits, so those mechanisms are idealpc's to provide.

### Tier 1: correctness and safety (fix now) [done]

- **FDC buffer overflow** (`fdc.c`). Done. The one real memory-safety defect:
  the transfer was not bounded by the DMA buffer size, so an end-of-track byte
  (`cmd_buf[6]`, up to 255) could drive a read past the 18432-byte `dma_buf` or
  a ~130 KB memset. The read gather now breaks before `dma_len + FDC_SECTOR_SIZE`
  exceeds the buffer, and the write span is clamped to the buffer size.
- **PIC ICW1 SNGL path** (`chipset.c`). Done. In single mode (SNGL set, IC4
  clear) init wrongly consumed the next byte as ICW4 instead of ending after
  ICW2. Init now ends after ICW2 unless IC4 requests ICW4, mirroring the ICW3
  case. The AT cascade sequence (ICW1=11h) is unchanged; both BIOSes still boot.

### Tier 2: silent failures (surface the error) [done]

These reported success while doing nothing or the wrong thing. The BIOS keeps
its own bounds and completion checks and does not trust a bare device success,
so none of these blocked it; the fixes make the device honest for guest software
that does trust the status. The common signal for the DMA devices is whether the
8237 reached terminal count: `dma_transfer` now reports it through a `reached_tc`
out-parameter, since auto-init reloads the count and masks a bare register read.

- **Masked DMA floppy transfer** (`chipset.c`, `fdc.c`). Done. A masked channel
  moves no data and never reaches terminal count, so the FDC now returns abnormal
  termination (ST0 bit 6) with ST1 no-data instead of a normal ST0.
- **Floppy read past image end** (`fdc.c`). Done. When the gather runs out of
  real sectors before the DMA reaches terminal count, the read is reported as
  abnormal termination with ST1 no-data. The write path likewise flags a sector
  that falls past the image end. Verified: a normal boot shows 144 reads all
  with ST0=00, so the check does not misfire on legitimate short-of-track reads.
- **HDC out-of-range access** (`hdc.c`). Done. `hdc_lba_in_range` gates both the
  read-sector start and the write-sector store; an out-of-range LBA now raises
  IDNF (status DRDY|ERR, error IDNF) instead of a zero-filled read or a dropped
  write. This also closes the Tier 3 "IDNF never set" gap for the range case.
- **UART dropped transmit** (`uart.c`). Done. The backend `tx()` return is now
  honored: a refused byte (sink full) is held and the transmitter is marked busy
  (THRE/TEMT clear) so the guest sees back-pressure, and `uart_poll` retries the
  held byte when the sink drains. Covered by a new back-pressure check in
  tests/uarttest.c. A ready backend (file, loopback, none) is unchanged. The
  optional baud-paced transmit under "Serial host backends" (phase S3) can build
  on this later.

### Tier 3: fidelity gaps, by device

Each item carries a disposition: **[fundamental]** to implement proactively (the
AT hardware or a stock AT BIOS relies on it), **[bug]** a plain defect to fix,
**[optional]** lower-priority fidelity with a named reason, or
**[anachronistic]** newer than the 5170 AT and so out of scope, its absence
faithful. The fundamental items are the near-term queue:

- The RTC periodic and alarm interrupt on IRQ8 (done), which the AT BIOS INT 15h
  83h and 86h event-waits use.
- The 8042 keyboard parameter bytes (set-LEDs and set-typematic), so the BIOS
  lock-key LEDs and DOS keyboard control work (done).
- The plain bugs are all fixed (done): the CPU HLT-with-IF-clear wake, the PIT
  mode-0 reload of 0, and the FDC SENSE DRIVE STATUS result.
- The floppy verify path (done). The 5170 AT's 8272A has no VERIFY command, so
  the BIOS serves INT 13h AH=04h with a DMA verify transfer and an ordinary FDC
  READ; the 8237 now honours the verify transfer type (see the DMA section).

8259A PIC (`chipset.c`):
- **[fundamental]** RTC interrupt on IRQ8: done. The MC146818 now raises IRQ8
  from all three sources. `cmos_tick` advances them from the CPU cycle count
  beside `pit_tick`: the periodic interrupt at the register-A rate (register B
  bit 6), the alarm (bit 5, compared each emulated second), and the update-ended
  interrupt (bit 4, once per second). Register C returns the flags and clears
  them on read, which deasserts IRQ8, the way the INT 70h handler acknowledges.
  A stock AT BIOS services INT 15h AH=83h and AH=86h off the periodic interrupt,
  so this is what makes those event-waits complete. Covered by tests/cmostest.c;
  both BIOSes still boot.
- **[optional]** ICW3/ICW4 stored but ignored, cascade hard-wired on IR2, 8086
  and AEOI bits not decoded. The AT uses exactly the configuration we model, so
  this matters only for software that reprograms the controllers differently.
- **[optional]** OCW2 EOI types 00h/80h/C0h ignored and OCW3 poll mode absent;
  non-specific EOI (20h) and specific EOI work. Reason to add: rotate-on-EOI or
  polled interrupt service.
- **[anachronistic]** IRQ12 is the PS/2 mouse (out of scope) and IRQ13 the 287
  error line (no FPU is emulated). IRQ9 (redirected IRQ2) and IRQ15 (secondary
  ATA) arrive with the device that drives them.

8254 PIT (`chipset.c`):
- Mode-0 reload of 0 is a full 65536-count period (done). The counter loads 0
  and the per-tick decrement wraps a uint16_t to 0xFFFF, so it counts the whole
  range before terminal count instead of firing at once. Modes 2 and 3 already
  decrement unconditionally; mode 0 now matches. Covered by tests/pittest.c.
- Read-back status byte (done). The read-back command now latches a counter's
  status byte (bit 4 low) as well as its count (bit 5 low); when both are asked
  for, the status byte reads out first, then the latched count. The status byte
  carries the OUT state, the NULL COUNT flag (set while a written count has not
  yet loaded into the counting element), and the programmed rw/mode/BCD bits.
  Covered by tests/pittest.c.
- BCD counting mode (done). When the control word selects BCD, the counter
  decrements as four packed decimal digits (borrow across digits, wrap 0 ->
  9999), so a BCD reload is a decimal count and a BCD reload of 0 is a full
  10000-count period. Binary mode is unchanged. Covered by tests/pittest.c.
- Channel-2 gate starts low at power-on (done). Channels 0 and 1 have their gate
  tied high; channel 2's gate is port 61h bit 0 (speaker enable), low at power-on
  until the guest sets it. Covered by tests/pittest.c.

Port 61h (`chipset.c`):
- **[optional]** Bit 4 (refresh-detect) toggles every 8 CPU cycles rather than
  on the 15 us DRAM-refresh cadence, so a loop that times against it reads the
  wrong rate. The fix is a real refresh timer; low priority until a guest uses
  the bit as a time base.

8237 DMA (`chipset.c`):
- Verify transfer type (done). The mode register's transfer-type bits are
  decoded: a verify transfer (bits 3-2 = 00) advances the address and count and
  reaches terminal count but moves nothing on the host bus. The 5170 AT BIOS
  uses this for INT 13h AH=04h (verify sectors), since the AT's 8272A has no
  VERIFY command: it programs channel 2 for a verify transfer and issues an
  ordinary FDC READ. Covered by tests/dmatest.c and the DOS probe
  tests/vrfytest.asm (AH=04h returns success and leaves the caller's buffer
  untouched); verified on both the AMI and Quadtel BIOS.
- **[optional]** Transfers do not wrap at the 64 KB page boundary, and the
  read/write direction still comes from the calling device rather than the mode
  register's write/read bits (01/10). Real hardware wraps within the page, which
  is why DOS keeps a DMA buffer below a 64 KB boundary; a straddling buffer would
  read back differently. Our devices stay within a page today. Add the wrap and
  mode-driven read/write direction with the first device that depends on either.
- **[optional]** Channels 4-7 (the 16-bit secondary controller) only latch
  registers; no in-scope device uses them (the Sound Blaster is 8-bit).
- **[optional]** Command and request registers stored and ignored, software DMA
  request a no-op, status request bits never set, mode and mask registers not
  readable. Add per consumer.

8042 keyboard controller (`i8042.c`):
- **[fundamental]** Keyboard parameter bytes: done. Set-LEDs (EDh),
  set-typematic (F3h), and set-scan-set (F0h) are two-byte commands; `i8042.c`
  now ACKs the command, then consumes the next byte to 60h as the parameter and
  ACKs it rather than decoding it as a command. Set-scan-set with 0 reports the
  current set. Echo (EEh) replies EEh and resend (FEh) repeats the last byte the
  keyboard transmitted. Driving the lock-key LEDs and the typematic rate are
  ordinary AT operations (the BIOS sets the Num/Caps/Scroll LEDs, and DOS MODE
  CON RATE= sets typematic). Covered by tests/kbctest.c; both BIOSes still boot.
- The command-byte system flag (bit 2) mirrors into the status SYS bit (done).
  Writing the command byte now sets or clears status bit 2 to match, not just
  the AAh self-test. The BIOS writes the flag set after a passing POST and reads
  it back through the status port. Covered by tests/kbctest.c.
- **[anachronistic]** No auxiliary-device (mouse) interface (A7h/A8h/A9h; D4h
  only ACKs). The 5170 AT 8042 has no aux port; the PS/2 added it in 1987. The
  serial mouse is the AT's mouse and is implemented. Out of scope.
- **[optional]** Controller-command replies (not keyboard device replies, which
  already raise IRQ1) are poll-only and never raise an interrupt. The BIOS polls
  them, so this is low priority.

System control:
- A20 gate: done and fundamental. The 8042 output-port A20 gate (the `bus` A20
  mask, toggled through the 8042) is the authentic 5170 AT mechanism and is
  implemented; HIMEM/XMS and the protected-mode entry and return rely on it and
  work. This is not a gap.
- **[anachronistic]** Port 92h (System Control Port A, fast A20) is a PS/2 and
  late-clone addition newer than the 5170 AT, so its absence is faithful. It is
  cheap, and some memory managers and late-286/386 clones expect it, so it may
  be added later as a clone-compatibility convenience; it is not required for
  AT-targeted software, which selects the 8042 A20 method.

Floppy controller (`fdc.c`):
- Floppy verify (done, via the DMA path). The disk verify a guest asks for with
  INT 13h AH=04h works: the AT BIOS serves it with an ordinary FDC READ and a
  DMA channel programmed for a verify transfer, which the 8237 now honours (see
  the DMA section), so a track is read and CRC-checked without writing the guest
  buffer. The DOS FORMAT and FDFORMAT verify passes go through this path.
- **[anachronistic]** The FDC VERIFY command (0x16) returns 0x80 (invalid
  command), which is correct: the 5170 AT's NEC 765 / Intel 8272A has no VERIFY
  command. It first appeared on the later enhanced controllers (Intel 82072/
  82077AA, National PC8477B). AT software verifies through the BIOS DMA path
  above, not this command. READ TRACK and SCAN are also unimplemented and return
  0x80; add only if an in-scope guest issues them directly.
- SENSE DRIVE STATUS returns a correct ST3 (done). Each status line is set once
  from the real drive state: the selected drive (US0/US1) and head (HD), two-side
  for a double-sided drive (TS), track 0 (T0), ready when a disk is present (RY),
  and write protect (WP). The earlier result set the ready bit (0x20) twice and
  dropped the head, two-side, and write-protect lines. Covered by tests/fdctest.c.
- Write-protect is asserted from the image file (done). A read-only host image
  loads as a write-protected floppy, the usual convention (mtools, PCem, DOSBox):
  the guest's writes fail with the write-protect status and SENSE DRIVE STATUS
  reports it. Covered by tests/fdctest.c. **[optional]** The disk-change line
  (3F7h) still reads 0 (no change); DOS uses it to notice a swapped floppy, so
  add it when the host gains a runtime disk-swap path to signal.
- **[optional]** No motor state or spin-up delay (DOR motor bits unused) and the
  data rate (DSR/CCR) is not modeled. Timing and media-detection fidelity.
- FORMAT TRACK consumes its address-field buffer (mostly done). The command now
  reads the four bytes per sector (C/H/R/N) the guest hands it over DMA, places
  each sector by its own ID rather than a fixed 1..SC sequence, fills the data
  field with the command's filler byte (not a hard-coded 0xF6), reports the last
  record's ID in the result phase, and returns abnormal termination when the DMA
  channel delivers no records. An interleaved record list therefore lands every
  logical sector, and a format targeting specific IDs works. Covered by
  tests/fdctest.c. Still flat underneath: the physical sector ordering the list
  also encodes is a timing effect idealpc does not model, and the sector size is
  taken as 512 regardless of N (see the next item). Faithful interleave timing
  and non-sequential sector numbering that the flat offset map cannot express
  (an R set that is not 1..SC) would need a genuine per-track sector directory,
  which remains the larger change if a consumer ever needs it.
- Sector size is fixed at 512 bytes. `FDC_SECTOR_SIZE` is compile-time: READ,
  WRITE, and READ ID assume 512 and report N=2, and FORMAT TRACK stores 512 per
  sector even though it now echoes each record's N in the result. Formats with
  128, 256, or 1024-byte sectors (some non-PC and copy-protected disks) cannot
  work. Honour the N code once the per-track sector directory above lands, since
  sector size can vary per track.

Fixed-disk controller (`hdc.c`):
- IDNF is now raised for an out-of-range LBA (Tier 2). **[optional]** Device
  fault (DF) is still never set; add it if a guest expects a fault indication.
- **[optional]** READ/WRITE MULTIPLE, READ/WRITE LONG, FORMAT TRACK, and SET
  MULTIPLE are not implemented (unknown opcodes abort). Plain READ/WRITE SECTORS
  covers DOS and Windows; add per consumer.

Serial UART (`uart.c`):
- Single receive holding register (done). The 5170 AT UART is the 8250/16450
  with no FIFO, so FCR being absorbed is correct and the 16550 FIFO (a 1987 part)
  stays out of scope. The guest now sees exactly one unread receive byte, not a
  16-byte queue: `uart_receive` stages host bytes in a host-side ring, and
  `uart_tick` meters them into the holding register at the programmed baud rate
  on the machine loop's timer cadence. A byte clocked in while the previous one
  is still unread sets the overrun-error bit and keeps the newest byte, as the
  16450 does. Covered by tests/uarttest.c (overrun case) and verified end to end
  by a two-instance pipe crossover (each guest received the other's full
  greeting repeatedly with no corruption).
- **[optional]** LSR error bits (parity/framing/break) and bit 7 are never set
  and there is no receive timeout, so line errors cannot reach the guest. Add
  with the serial signal-handling work if needed.
- Receive is now metered at the line rate (done, replacing the once-per-frame
  deviation). Throughput scales with baud instead of a fixed per-frame cap: the
  backend is drained into the staging ring once per frame, and `uart_tick`
  clocks bytes into the guest at the character time for the current baud and
  frame format. The staging ring (256 bytes) is sized not to bottleneck a fast
  line; a host source faster than the ring can absorb back-pressures through the
  kernel socket or pipe buffer.

Parallel port (`parallel.c`):
- Centronics busy/acknowledge handshake (done). A strobe asserts BUSY for a
  short cycle window, then pulses the acknowledge line before returning to
  ready, computed lazily against the CPU cycle count; a guest that polls the
  busy line or waits on the acknowledge now sees a real sequence, and the
  acknowledge raises the port IRQ when enabled. nInit (active low) resets the
  handshake, as pulsing it resets a real printer. When a Covox/Disney DAC owns
  the port its FIFO state drives busy instead, so that path is unchanged.
  Covered by tests/lpttest.c.
- **[optional]** AutoLF and SelectIn are stored and read back but do not alter
  the modeled printer: it is a raw byte sink that is always online and never
  transforms data, so there is nothing for SelectIn (online) or AutoLF (append
  LF to CR) to change. Honor them if a real transforming printer model is added.
- **[optional]** Socket printer backend: stream printed bytes to a TCP or Unix
  socket instead of a file, output only, reusing the Centronics busy/ACK
  handshake above. A small addition for capturing a guest's print output over a
  socket. The parallel port is not a general cross-emulator link; its roles are a
  printer (file or socket), the Covox/Disney DAC, and PLIP. See "Cross-emulator
  links and networking" for the policy and why LapLink/Interlnk parallel is not a
  path here.
- LPT3 at 3BCh overlaps the Hercules 3B0h-3BFh block. Verified by running: LPT3
  wins its three registers (3BCh-3BEh) and the HGC keeps the rest of the block.
  A DOS probe under the default HGC display wrote 0xA5 to 3BCh and read it back
  (the LPT data register latches; the HGC default reads 0xFF), read 3BDh as 0xD8
  (the LPT status-ready byte), and read 3BFh as 0xFF (the HGC config port, just
  past LPT3's span). The cause is registration order: idealpc_init registers LPT3
  before run_machine registers the 3B0h-3BFh block, and bus_io dispatch returns
  the first matching handler. Reordering those init calls would hand 3BCh-3BEh to
  the display, so keep LPT before the mono adapter.

Display adapters:
- CGA (`cga.c`): the monochrome (BW) mode bit is now rendered, so the 320x200
  modes 4 and 5 differ: the BW bit selects mode 5's cyan/red/white palette in
  place of the colour-select palette. Covered by tests/cgatest.c (SDL-free, like
  the HGC test). The overscan border colour is deliberately not drawn: every
  adapter renders only the active display area into a framebuffer sized to it,
  with no overscan margin, so there is nowhere to paint a border; adding one
  would mean enlarging every adapter's framebuffer and window, a cosmetic change
  with no consumer. Still low-priority fidelity: CRTC regs 0-9 stored but unused,
  3D8h/3D9h write-only.
- HGC/MDA (`hgc.c`): the CRTC start address (regs 12/13) is now honoured, so
  text scanout begins at the programmed character offset and a guest can scroll
  or page the mono text window; the hardware cursor matches the absolute
  character address, tracking the start. Covered by tests/hgctest.c, which is
  SDL-free because the renderer no longer pulls in SDL (vout's SDL handles are
  forward-declared). Text intensity and blink are rendered too: the intensity
  attribute bit (3) draws the bright phosphor level and normal text a dimmer
  one, and with blink enabled in the mode register attribute bit 7 blinks the
  foreground off a per-render phase counter. All covered by tests/hgctest.c.
- EGA (`ega.c`): the Sequencer 04h odd/even bit and the memory-map aperture are
  now honoured (done). odd/even addressing requires the Sequencer Memory Mode
  odd/even bit (04h bit 2) clear as well as the Graphics Controller chain bit, so
  a program that selects sequential addressing through the Sequencer turns it off
  the way hardware does; and the card only responds within the window the
  Graphics Controller memory-map-select field decodes, so an access outside it
  floats high on read and is dropped on write rather than wrapping and aliasing
  onto in-window memory. Both are covered by tests/egatest.c. The hardware text
  cursor is done too: the CRTC cursor-location and cursor-start/end registers
  draw a blinking foreground-colour cursor in the addressed text cell, with the
  cursor-start disable bit honoured and the blink driven by a per-frame counter
  the host advances (ega_render_text, covered by tests/egashot.c). Character
  blink is done as well: the Attribute Mode Control register (10h) bit 3 selects
  whether attribute bit 7 blinks the cell (foreground alternating with the
  background on the blink clock, background then limited to eight colours) or is
  the high-intensity background bit (a sixteen-colour background), as hardware
  does; also covered by tests/egashot.c. Split screen is done too: the CRTC Line
  Compare register (18h plus Overflow 07h bit 4 as bit 8) resets the display
  address to zero below the split, so a scrolled top panel sits over a static
  bottom panel scanning from address 0. It is expressed through the per-line
  state table (ega_build_frame and the journal), which is what that table was
  built for; a mode with no split programs the line compare to its maximum
  (0x1FF), the disabled sentinel, as a BIOS mode table does. Covered by
  tests/egatest.c for the graphics line-state path and tests/egashot.c for text
  mode, where ega_render_text drops the character rows at or below the line
  compare to a bottom panel that scans from address 0. Horizontal pel panning is
  done: the Attribute
  Controller Pel Panning register (13h) shifts the image left by 0-7 pixels,
  captured per line-state so a mid-frame change takes effect per line, and the
  Pixel Panning Mode bit (10h bit 5) forces the pan to zero below a split so the
  static panel is not shifted. Covered by tests/egatest.c. Character-map select
  is done: the Sequencer Character Map Select register (03h) names two font banks
  in plane 2, and attribute bit 3 chooses between them, so two different maps give
  a 512-glyph set; with both maps equal (the reset state) bit 3 is just the
  foreground intensity and one font is used. Covered by tests/egashot.c. This
  closes the Commitment 3 / E3 render features. Still open and deferred: no DAC
  (a VGA feature); write mode 3 treated as mode 0 (VGA); 256-color. 256-color and
  write mode 3 are VGA-era, explicitly out of the first EGA cut. At reset the
  Sequencer map mask is 0 (writes discarded until the guest programs Sequencer
  02h), which is correct EGA behavior, not a bug.

### Tier 4: timing and model deviations

Most differ from real timing or semantics and are benign, kept as recorded. One
is a CPU-correctness item to fix, not a deviation to tolerate:

- HLT with interrupts disabled (done). A halted CPU now wakes on a maskable IRQ
  only when IF is set (`machine.c` HLT path). No NMI is modeled, so a maskable
  IRQ is the only wake source; with IF clear the IRQ is ignored and the CPU stays
  halted, so a deliberate `cli; hlt` dead stop stays stopped until a reset (the
  warm-reset path still breaks out). `sti; hlt` idle loops, which wake on an
  interrupt by design, are unaffected. Covered end to end by the DOS probe
  tests/hlttest.asm (sti; hlt wakes, cli; hlt stays halted) on both BIOSes.
- **Warm-reset scope** (`i8042.c` FEh, triple fault). A keyboard-pulse or
  triple-fault reset resets only the CPU; RAM, ROM, A20, PIC, PIT, DMA, and 8042
  survive. This matches the AT shutdown-and-return pattern the BIOS uses; keep
  it, but it is not a full machine reset.
- **CPU reset CS value** (`cpu286.c`). At reset CS reads as selector FFFFh (base
  FFFF0h), not the F000 the real 286 shows after the first far jump. The physical
  reset address is correct; only code inspecting CS before the far jump differs.
  Keep unless a conformance vector requires the real selector.
- **ROM stored in RAM** (`bus_map_rom`). The ROM image lives in the RAM array
  with writes to the F and C0000-C7FFF regions dropped; there is no separate
  read-only store, so a bug bypassing the write guard could modify the ROM in
  place. Consider a separate read-only backing if ROM integrity ever matters;
  low priority.
