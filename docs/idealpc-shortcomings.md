# idealpc device-model shortcomings

Findings from the device-model survey done for the ideal-bios project (see
`ideal-bios.md` section 4.4). These are gaps and bugs in idealpc's emulated
hardware, not BIOS work. They are recorded here so they can be triaged and fixed
on their own schedule.

Line numbers are from the tree at survey time and may drift. Where a line is
uncertain the entry names the file, function, or port instead.

Severity:
- **bug**: incorrect or unsafe behavior that can crash or corrupt.
- **silent**: an operation reports success while doing nothing or the wrong
  thing, which hides errors from the guest.
- **gap**: a hardware feature real software or a BIOS may use is missing or
  faked.
- **deviation**: behavior that differs from real timing or semantics but is
  usually benign.

## Correctness and safety bugs

- **bug, FDC buffer overflow.** `fdc.c` (read gather around fdc.c:291-300, write
  memset around fdc.c:352) does not bound the transfer by the DMA buffer size.
  `dma_buf` is `FDC_SECTOR_SIZE * 36` = 18432 bytes and lives inside `fdc_t`. The
  end-of-track byte (EOT, `cmd_buf[6]`) is taken raw and can be up to 255, so a
  read can write up to 255*512 bytes into the 18432-byte buffer and the write
  path can memset about 130 KB. Normal guests use EOT up to 36, so it is not hit
  in ordinary use, but a buggy or hostile guest can trigger an out-of-bounds
  write. Clamp the sector span to the buffer size. This is the one finding that
  is a real memory-safety defect.

- **bug, PIC ICW1 SNGL path.** `chipset.c:89-91`: when ICW1 sets SNGL (single,
  bit 1) with IC4 clear, init jumps from ICW2 straight to ICW4 and consumes the
  next data byte as ICW4 instead of ending initialization. Real hardware ends
  init after ICW2 in single mode. The normal AT cascade sequence (ICW1=11h) is
  fine; only the single-controller path is wrong.

## Silent failures (success reported, nothing done)

These are the most likely to mislead, because the guest sees no error.

- **silent, masked DMA floppy transfer.** If DMA channel 2 is masked,
  `dma_transfer` returns 0 (`chipset.c:731-732`) and the FDC still returns a
  normal ST0. A floppy read or write then "succeeds" having moved no data.
- **silent, floppy read past image end.** `fdc.c` stops the gather at the image
  end and returns short with normal status, with no error bit.
- **silent, HDC out-of-range access.** `hdc.c:124-127` and `hdc.c:133-134`: an
  out-of-range LBA returns success with a zero-filled buffer on read and silently
  drops the data on write. IDNF is never raised.
- **silent, UART dropped transmit.** `uart.c:246-247`: the backend `tx()` return
  value is ignored, so a refused byte is dropped with no overrun or error
  indication. There is no transmit back-pressure.

## Unimplemented or faked hardware features

### 8259A PIC (chipset.c)
- **gap** ICW3 and ICW4 are stored but ignored. The cascade is hard-wired on
  IR2 and the 8086 and AEOI mode bits are not decoded. Fine for a standard AT
  BIOS, wrong for software that reprograms the controllers differently.
- **gap** OCW2 EOI types 00h, 80h, and C0h are ignored. OCW3 poll mode is not
  implemented.
- **gap** No IRQ source for IRQ8 (RTC), IRQ9, IRQ12, IRQ13, or IRQ15. The RTC
  raises no interrupt at all, so RTC-driven waits do not work.

### 8254 PIT (chipset.c)
- **fixed** Read-back command (43h with bits 7:6 set, bit 4 clear) latches and
  returns a status byte (OUT, NULL COUNT, rw/mode/BCD); with bit 5 also clear the
  status reads out before the latched count.
- **fixed** A reload value of 0 in mode 0 now gives a full 65536-count period:
  the counter loads 0 and the decrement wraps to 0xFFFF, so it counts the whole
  range before terminal count instead of firing at once.
- **fixed** BCD mode counts as four packed decimal digits (borrow across digits,
  wrap 0 to 9999); a BCD reload of 0 is a full 10000-count period. Binary mode is
  unchanged.
- **deviation** Channel 2 gate is high at power-on; real hardware starts it low.

### Port 61h (chipset.c)
- **deviation** Bit 4 (refresh-detect) toggles every 8 CPU cycles rather than on
  a 15 microsecond DRAM-refresh cadence, so timing loops that measure it read the
  wrong rate.

### 8237 DMA (chipset.c)
- **gap** Channels 4-7 (the secondary controller) only latch registers; they
  never run a transfer.
- **gap** The command and request registers are stored and ignored, software DMA
  request is a no-op, and the status request bits are never set.
- **gap** Transfer direction comes from the calling device, not from the mode
  register read/write bits. Transfers do not wrap at the 64 KB page boundary.
- **gap** Mode and mask registers are not readable (reads return FFh).

### 8042 keyboard controller (i8042.c)
- **gap** No auxiliary/mouse support (A7h, A8h, A9h interface commands; D4h only
  ACKs). No AC diagnostic dump, no C1h/C2h input-port poll, and E0h test-inputs
  returns a fixed 0.
- **gap** Keyboard parameter bytes are mishandled: the parameters of set
  typematic (F3h) and set LEDs (EDh) are each ACKed as if they were commands. No
  ECh echo and no FEh resend.
- **fixed** The command-byte system flag (bit 2) now mirrors into status bit SYS
  when the command byte is written, not just on the AAh self-test.
- **deviation** Controller-command replies are poll-only: they appear after a
  64h status read and never raise IRQ1.

### System control
- **gap** No port 92h (System Control Port A). A20 is controllable only through
  the 8042 output port.

### Floppy controller (fdc.c)
- **partly fixed** Write-protect is now asserted from the image file: a read-only
  host image loads as a write-protected floppy, so the guest's writes fail and
  SENSE DRIVE STATUS reports it. The disk-change line (3F7h) still always reads 0
  (no change), pending a runtime disk-swap path.
- **gap** No motor state or spin-up delay; the DOR motor bits are stored and
  unused. Data rate (DSR/CCR) is not modeled.
- **not-a-gap** The FDC VERIFY command (0x16) returns 0x80 (invalid command),
  which is correct for the 5170 AT: its NEC 765 / 8272A has no VERIFY command
  (added later on the 82072/82077AA and PC8477B). Guest disk verify (INT 13h
  AH=04h) works through the BIOS DMA verify-transfer path instead, which is now
  honoured. READ TRACK and the SCAN commands do return 0x80; add only if an
  in-scope guest issues them directly.
- **fixed** SENSE DRIVE STATUS now returns a correct ST3: the selected drive and
  head, two-side, track 0, ready, and write protect, each bit set once. The old
  result set the ready bit twice and dropped the head, two-side, and write-protect
  lines.

### Fixed-disk controller (hdc.c)
- **gap** Device fault (DF) and ID-not-found (IDNF) status bits are never set.
- **gap** READ/WRITE MULTIPLE, READ/WRITE LONG, FORMAT TRACK, and SET MULTIPLE
  are not implemented; unknown opcodes abort.

### Serial UART (uart.c)
- **gap** FCR is absorbed, so there is no real 16550 FIFO behavior, yet the
  receive side is always a 16-byte software FIFO, so overrun timing matches
  neither a 16450 (one-byte) nor a 16550.
- **gap** LSR error bits (parity, framing, break) and bit 7 are never set, so the
  guest cannot see line errors and there is no hardware receive timeout.
- **deviation** Receive is pumped once per frame, capping sustained input at
  about 960 bytes per second with up to one frame of latency.

### Parallel port (parallel.c)
- **fixed** A strobe now runs a Centronics handshake: BUSY is asserted for a
  short cycle window, then the acknowledge line pulses low before the port
  returns to ready, so a status-polling guest sees a real sequence and the
  acknowledge raises the IRQ when enabled. A DAC that owns the port still drives
  busy from its FIFO.
- **partly fixed** nInit (active low) now resets the handshake. AutoLF and
  SelectIn are still stored and read back only: the modeled printer is a raw,
  always-online byte sink, so neither has anything to change.
- **deviation** LPT3 at 3BCh overlaps the Hercules port block 3B0h-3BFh. Bus
  dispatch returns the first registered handler, and LPT registers before the
  display, so LPT3 wins on 3BCh-3BEh and the HGC keeps the rest. Verified by
  running a DOS probe under the HGC display (3BCh latched a written 0xA5, 3BDh
  read the LPT ready byte 0xD8, 3BFh read the HGC config port 0xFF).

### Display adapters
- **CGA** (cga.c): the BW bit is not rendered (composite modes 4 and 5 look
  identical), the border color is not drawn, CRTC timing registers 0-9 are stored
  but unused, and 3D8h/3D9h are write-only (reads give FFh).
- **HGC/MDA** (hgc.c): blink and intensity are not implemented, and the CRTC
  start address is ignored, so text is always read from B0000h.
- **EGA** (ega.c): no DAC (3C6h-3C9h read FFh, writes ignored); write mode 3 is
  treated as mode 0; the Sequencer 04h odd/even bit is not honored (only Misc bit
  1 selects chain odd/even); the memory aperture is not enforced on the bus, so
  out-of-window accesses wrap or alias; and there is no hardware cursor, blink,
  character-map select, pel panning, split screen, or 256-color mode. At reset
  the Sequencer map mask is 0, so writes are discarded until the guest programs
  Sequencer 02h.

## Timing and model deviations

- **fixed, HLT with interrupts disabled.** A halted CPU now wakes on a maskable
  IRQ only when IF is set (`machine.c` HLT path). No NMI is modeled, so a maskable
  IRQ is the only wake source; with IF clear the IRQ is ignored and the CPU stays
  halted, so a `cli; hlt` halts until a reset (the warm-reset path still breaks
  out). The earlier code woke on any pending IRQ regardless of IF.
- **deviation, warm reset scope.** A keyboard-pulse reset (FEh) or a triple fault
  resets only the CPU. RAM, ROM, A20, PIC, PIT, DMA, and 8042 state all survive.
  This matches the AT shutdown-and-return pattern, but it is not a full machine
  reset.
- **deviation, CPU reset CS value.** At reset CS reads as selector FFFFh (base
  FFFF0h), not the F000 segment a real 286 would show after the first far jump.
  The physical reset address is correct; only code that inspects CS before the
  far jump sees the difference.
- **note, ROM stored in RAM.** `bus_map_rom` copies the ROM image into the RAM
  array and drops writes to the F segment and C0000-C7FFF. There is no separate
  read-only store, so a bug that bypassed the write guard could modify the ROM
  image in place.

## What this means for the BIOS

Most of these do not block the BIOS; several shape it. The BIOS-relevant ones are
already carried into `ideal-bios.md`:

- No IRQ8 means the INT 1Ah tick and the INT 15h 83h/86h waits run off the PIT,
  not the RTC.
- No UART or LPT timeout means INT 14h and INT 17h time out on the timer.
- The option-ROM loader does no validation, so the POST C000 scan validates the
  signature, length, and checksum itself.
- A20 is 8042-only, so the INT 15h 24h extension goes through the output port.
- The silent-success behaviors (masked DMA, out-of-range disk, short floppy
  reads) mean the BIOS keeps its own bounds and completion checks and does not
  trust a bare success from the device.

The one item worth fixing in idealpc regardless of the BIOS is the FDC buffer
overflow, since it is a memory-safety defect.
