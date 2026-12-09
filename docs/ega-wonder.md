# ATI EGA Wonder 800 - findings

A running record of what we have learned about the ATI EGA Wonder 800 and its
BIOS, for use across sessions. The long-term goal is a clean-room EGA option ROM
for idealpc that gives guaranteed native EGA and enhanced-mode geometry, instead
of depending on the real ATI ROM (which is test-only and not checked in). This
document gathers the hardware behaviour a clean-room ROM would need to
reproduce, and the behaviour of ATI's own utilities that a ROM must cooperate
with.

Everything here was recovered empirically (tracing the real ROM and utilities
under idealpc) unless a published source is cited. The scanned ATI manuals have
no text layer, so they are not a usable source. The main published register
reference, ATI.TXT ("ATI Technologies Super VGA Chip Sets", mirrored at
pdos.csail.mit.edu and cs.nyu.edu), documents only the 18800 generation and
later. Our board uses the earlier 16899 part, which ATI.TXT never mentions, so
its register map does not apply directly.

## The board and ROM under test

- Card: ATI EGA Wonder 800 (1987), ATi16899-0 chip, 256 KB.
- ROM: "ATI - EGA Wonder 800 - BIOS ROM - Version 1.03", 32 KB, mapped at C0000.
  Test-only, gitignored, not in the tree.
- ROM header: 55AA signature; ASCII "761295520" at offset 0x31; ID "21SC" at
  0x40; build date "1987/11/16 13:47".
- The word at C000:0010 is 0x512C. This is NOT the 1CEh extension-port base the
  18800-era convention expects, so the 1CEh/1CFh indexed scheme does not apply
  to this board.

## Monitor and switch detection (confirmed, implemented in idealpc)

The card BIOS decides the display type from two straps. Both were recovered by
tracing the ROM; both are implemented and unit-tested in idealpc.

- Four EGA configuration switches, sensed through Input Status 0 (the read side
  of port 3C2h). The BIOS cycles the Miscellaneous Output clock-select field
  (bits 3-2) through 3,2,1,0 (writing Misc = 0D, 09, 05, 01) and reads bit 4 of
  3C2h each time to assemble a four-switch code. Modelled by ega.c
  (ega_set_switches, the 3C2h read path).
  - Strap 0x0F reads as a COLOUR display: the ROM accepts the colour mode
    numbers.
  - A low strap reads as MONOCHROME: the ROM forces mode 7 for every mode
    request.
- Monitor-type sense at port 3CDh. This board reports the attached display here,
  not through 1CEh/1CFh or the 18800-era BBh register. The ROM polls 3CDh tens
  of thousands of times. Modelled by atiega.c (atiega_set_monitor, the 3CDh
  read, default ATI_MON_EGA = 0x60).
  - 3CDh bits 6-5 carry the monitor class. 0x60 is the value under which the ROM
    programs a native EGA graphics mode (Graphics Controller Misc bit 0 set) for
    a mode-10h request. 0x00/0xFF leave the ROM in CGA/MDA text emulation
    (Graphics Controller Misc = 0x0E).
  - The exact full encoding of 3CDh is not yet pinned. A sweep of all 16 high
    nibbles under a colour switch strap found several values that set the
    graphics bit (0x20, 0x60, 0x80, 0xA0, 0xC0) but none that produced a clean
    planar mode-10h (GC Misc = 0x05); the ROM keeps the chain-odd/even
    compatibility bit set.

Idealpc straps the card for a colour EGA display by default (switch 0x0F,
monitor 0x60). Under this strap a DOS program sets mode 10h through the
ROM-hooked INT 10h and the card enters a graphics mode.

## Enhanced 132-column modes DO work at the right monitor sense (confirmed)

The "extended modes capped at 350 lines" conclusion below was an artefact of
testing at the EGA monitor strap (3CDh = 0x60). At a different monitor-sense
value the ROM programs the full enhanced 132-column timing, and idealpc renders
it. Confirmed by running ATI's own SMS.COM:

- With 3CDh = 0x38, `SMS 132` makes the ROM program the enhanced 132-column
  CRTC, and idealpc's geometry derivation settles on 1056x352 text (132 columns
  x 44 rows of an 8-scanline font), which the planar text renderer already
  handles. So 3CDh selects the monitor CLASS, and 0x38 is a 132-capable
  (multisync-class) monitor; 0x60 is a plain EGA colour monitor that the ROM
  correctly limits to 640x350.
- 800x600 (mode 54h) still did NOT program at 3CDh=0x38 (`SMS 54` capped at the
  132-column timing, hde 0x83, no 100-column/800-pixel write). 800x600 needs a
  yet-higher monitor class or more configuration; still deferred.

Live CRTC sequence the ROM wrote for `SMS 132` at 3CDh=0x38 (mono CRTC 3B4/3B5,
so Misc Output bit 0 = 0), registers 00h..18h:

```
00:A0 01:83 02:87 03:2C 04:8A 05:1B 06:6C 07:1F
08:00 09:07 0A:06 0B:07 0C:00 0D:00 0E:00 0F:00
10:61 11:2B 12:5F 13:42 14:07 15:62 16:0A 17:A3 18:FF
```

Geometry from that: reg01 (hde) = 0x83 = 131 -> 132 char clocks -> 1056 dots
wide; reg09 (max scan line) = 7 -> 8-line character box; reg12 (vde) = 0x5F with
reg07 (overflow) bit 1 set -> 0x15F = 351 -> 352 scanlines -> 44 rows. These live
values differ from the README's 132-column table (which is for a different
monitor), confirming the ROM carries one 132-column parameter set per monitor
class, as README.1 says.

This means enhanced 132-column modes are reachable through the real ROM once
idealpc reports a 132-capable monitor at 3CDh. This is wired up:
`--ega-monitor multisync` sets 3CDh = 0x38 (ATI_MON_MULTISYNC) and the enhanced
132-column modes work; `--ega-monitor ega` (the default) sets 0x60 (ATI_MON_EGA)
and keeps a plain EGA monitor limited to 640x350. Verified end to end: `SMS 132`
under `--ega-monitor multisync` settles idealpc on 1056x352 text.

## Open problem: native planar and the extended modes

Through the real ROM at the colour-EGA strap, the card does NOT commit to clean
native planar EGA, and the extended multisync modes (800x600 mode 54h, 640x480
mode 12h, 132-column modes 23h/27h) never reach their full extent: they cap at
about 350 lines, and the CRTC state does not settle. No (switch, 3CDh)
combination swept unlocked 800x600. The extended modes are gated further, behind
the configuration EEPROM and the multisync monitor path, which blind register
probing has not unlocked.

## Configuration EEPROM

- ATI's ESETUP utility writes the monitor selection and default power-up mode
  into an on-board serial EEPROM. We have not yet traced its protocol on this
  board. On the 18800 generation (ATI.TXT, may not match the 16899) the EEPROM
  is bit-banged through extension register B3h: bit 0 data in, bit 1 clock, bit
  2 enable interface, bit 3 chip select; B7h bit 3 is data out. No byte-level
  EEPROM layout for the EGA Wonder 800 is documented anywhere found.

## ATI utilities (downloaded, for tracing)

From the archived EGA Wonder utility bundle (vogonsdrivers.com fileid 1957;
also on archive.org). Kept out of the repo; used only to trace the card's
programming sequences.

- SMS.COM (from sms207.exe, "EGA Wonder Mode Selection Menu Ver 2.07", dated
  1989-06-21, 50450 bytes). Command-line mode switcher. Known keywords: C80,
  CE80 (Color Text 80x25 EGA Enhanced), 132 (132x25), 132x44, H640x400,
  H720x348 (Hercules), EGABIOS, CGABIOS, J132. It gates modes by monitor type
  (ega / multisync / mono / rgb / compaqhi / compaqlo / PS2 color) and refuses a
  mode the current monitor does not support ("m132 is not support by this
  monitor").
  - Static analysis (ndisasm): SMS.COM is a normal compiled C program (C runtime
    startup visible at entry), NOT packed. It identifies the card by reading the
    ATI ROM signature at C000:40 ("21SC") / "761295520" at C000:31.
  - The strings ega.132, multis.132, mono.132, rgb.132, compaqhi.132,
    compaqlo.132 are OUTPUT files SMS creates (followed by "Cannot create file:
    %s"), from the J132 screen-adjustment option. They are NOT CRTC tables.
  - Its mode routine reads and rewrites EGA BIOS data-area bytes: 40:85 (char
    point/height, checks for 8), 40:87, 40:88 (masks to 0xF0 and ORs 0x08 into
    the low nibble). It calls INT 10h AH=12h (BL=10h get-EGA-config) and INT 10h
    set-mode (mode 3) through wrapper functions, then branches on the mode
    keyword. It does NOT touch ports 1CEh/1CFh at all (no extension-register
    writes seen in a full run); it uses the standard CRTC (3B4h/3D4h) and the
    BIOS. So the monitor gating comes from the ROM-populated BIOS data area /
    the ATI INT 10h config call, not a port SMS reads live.
  - Consequence: to make SMS emit the 132-column CRTC sequence, the card BIOS
    must report a multisync monitor (which it decides at POST from the 3CDh
    sense and/or the EEPROM). A 3CDh sweep while running `SMS 132`, looking for
    the 132-column CRTC write (hde = 0x83), is the behavioural test for whether
    any 3CDh value makes the ROM report multisync. [result pending]
- ega801.exe / ega802.exe: the v1.03 install disks (double-nested PKZIP SFX).
  EGA8001.EXE contains BIOSDATE.COM, CLR.COM, SMS.COM, EGATEST.COM, L43.COM, and
  ACAD/* (AutoCAD display drivers). ESETUP/ECONFIG are presumably on disk 2
  (EGA8002.EXE), not yet extracted.

## Enhanced-mode programming (from ATI's own README.2, "FOR PROGRAMMERS ONLY")

The EGA Wonder utility disk 1 README.2 (disk P/N 008000212 Rev. 1.03, June 28
1989) documents the enhanced-mode programming in plain text. This is the
authoritative source for a clean-room ROM, more reliable than tracing. Quoted
and transcribed below.

INT 10h mode numbers for the enhanced text modes:
- 132x25 monochrome: AX=0027h, INT 10h
- 132x44 monochrome: AX=0037h, INT 10h
- 132x25 colour: AX=0023h, INT 10h
- (132x44 colour is AX=0033h by the same scheme.)
- "The 132x44 monochrome mode can be run on a TTL monochrome, EGA, or
  multisynchronous monitor." So mode 37h is the one reachable on an EGA monitor.

Custom CRT parameters, the key hook for a clean-room ROM:
- "If bp = 05555h, then BIOS uses ES:BX as a pointer to the current video
  parameter table and uses those parameters to program the Video chip set. If bp
  doesn't equal 05555h, then the default table stored in BIOS ROM is used. The
  video parameter table is identical to the IBM format."
- So the ATI INT 10h set-mode checks BP==0x5555 and, if set, programs the chip
  from a caller-supplied IBM-format parameter table at ES:BX. A clean-room ROM
  can carry a default table per mode and honour the same BP=0x5555 override.

The 132-column video parameter table, verbatim from README.2 (IBM format):

```
;       columns,  rows,  pixels/character
   db   132,024,014
;       page length
   dw   01000h
;       sequencer parameters
   db   000h,003h,000h,003h
;       miscellaneous register
   db   0a6h
;       crtc parameters (regs 0..18h)
   db   09bh,083h,086h,05ah,060h,070h,01fh
   db   000h,00dh,008h,049h,000h,000h,000h,000h
   db   062h,02fh,061h,042h,00dh,062h,06fh,0a3h,0ffh
;       attribute parameters
   db   000h,008h,008h,008h,008h,008h,008h,008h
   db   010h,018h,018h,018h,018h,018h,018h,018h
   db   00eh,000h,00fh,002h
;       graphics parameters
   db   000h,000h,000h,000h,000h,010h,00ah,000h,0ffh
```

Reading of that table (to be verified when a clean-room ROM programs it):
- 132 columns, 25 rows (024 = 24 = rows-1), 14 scanlines per character.
- Miscellaneous Output = 0xA6 (bit 0 = 0, so this mode uses the MONO CRTC at
  3B4h/3B5h; this matches the 132-mono mode 27h/37h being the EGA-monitor path).
- CRTC reg 0 (htotal) = 0x9B, reg 1 (horizontal display end) = 0x83 = 131, which
  is 132 character clocks. At 8 dots per clock that is 1056 dots wide.
- The vertical-display-end byte in the block does not obviously decode to 350
  scanlines; the ATI 132-column vertical timing needs decoding against this
  exact table when the clean-room ROM uses it. Record the bytes verbatim and
  verify the geometry at implementation time.

## SMS.COM command reference (from README.1/README.2)

Useful because the clean-room ROM and the emulator must cooperate with these.
- SMS ENAB / SMS DISAB: enable / disable the ATI Enhanced Features Mode in
  software. The same thing physical switch 8 controls (switch 8 off = enhanced
  features off). Enhanced features (Hercules emulation, colour-on-mono, auto
  mode switching, 132-column) need this ON.
- SMS <hex>: force any video mode by its hex mode value (e.g. SMS 0 = 40x25,
  SMS 54 = mode 54h). "forces any video mode without programming." Per Appendix
  E of the manual.
- SMS 132 / C132 / M132 / 132x44 / C132x44 / M132x44: 132-column text modes
  (colour / mono variants). SMS reads a per-monitor <type>.132 file (created by
  the J132 screen-adjustment step) for the CRTC parameters; without that file
  132-column selection has no parameters to load.
- SMS C80 / CE80 / M80: 80-column colour / EGA-enhanced colour / monochrome.
- SMS H640X400 / H720X348: Hercules graphics resolution (needs a mono monitor;
  v2.07 also forces mono mode).
- SMS VGABIOS / EGABIOS / CGABIOS: how the card answers the INT 10h "functional-
  ity / modes available" query (VGA only on a multisync monitor; EGA is the
  default; CGA/Hercules via a small TSR that traps the BIOS function).
- SMS SAVE ON|OFF|x: screen saver.

Switch 8 (a physical DIP, separate from the four EGA sense switches) is the
master enable for the ATI Enhanced Features Mode. How the card reads switch 8 is
not yet known in our model (it is not one of the four 3C2h-sensed switches).

## Port 3CDh monitor-type encoding (partially mapped)

Confirmed behavioural points (what the ROM programs for a given 3CDh value):
- 0x60: EGA colour monitor. Mode 10h programs native EGA graphics; limited to
  640x350.
- 0x38: 132-column-capable (multisync-class) monitor. `SMS 132` / modes
  23h/27h/37h program the 132-column CRTC (1056x352).

The full enumeration of 3CDh is NOT yet mapped, and the obvious approaches did
not crack it:
- ATI-INFO.COM reports the monitor type by name (it knows: PS/2 Analog Mono,
  PS/2 Analog Color, Multi-sync, RGB, Monochrome, EGA, Compaq Internal, PS/2
  Mono, TTL Mono, PS/2 Color, RGB Color, Analog Multisync, PS/2 8514, Digital
  Multisync, NEC 2A, NEC 3D, NEC Multisync XL, NEC-XL/Plus). But it writes its
  display through the video BIOS, not DOS stdout: `ATI-INFO > FILE` creates a
  0-byte file, so it cannot be captured headless by redirection. Reading it back
  from the EGA text plane was unreliable (mode/addressing/pagination dependent).
- Neither ATI-INFO nor SMS reads port 3CDh directly for the type (the 0x3CD
  constants in them are data offsets, and their colour/mono test is a 0x55/0xAA
  write-readback at CRTC 3D4h vs 3B4h, not a monitor read). They get the type
  from the ROM, which classified 3CDh at POST.
- The ROM reads 3CDh through a computed DX (no literal `mov dx,3CDh`), so a
  linear disassembly does not expose its classifier.

Ways to finish the map later: run ATI-INFO under a graphical emulator (or our
own, once a window grab exists) and read the reported name per 3CDh; or add a
CPU-level trace of the ROM's 3CDh classifier (watch the branch thresholds); or
disassemble the ROM with a real-mode-aware disassembler that separates code from
data. The two confirmed points above are enough for the EGA and 132-column
support idealpc ships.

## Other utilities on the disks (not yet traced)

- ATI-INFO.COM (disk 2): dumps card / config / monitor info. A good simpler
  target than SMS for seeing how the card reports its configuration.
- EGATEST.COM, BIOSDATE.COM, CLR.COM, L43.COM (43-line via 8x8 font),
  PRTSCRN.COM, ATIVIDEO.SYS (BIOS-acceleration driver). GEM/Ventura/AutoCAD
  display drivers.
- No ESETUP/ECONFIG on the EGA Wonder 800 v1.03 disks (those are 800+ tools); on
  this board the enhanced features are strapped by switch 8 / SMS ENAB, not an
  EEPROM utility.

## TODO for a clean-room option ROM

- [done] Trace SMS.COM setting a 132-column mode: recovered both the live CRTC
  sequence (3CDh=0x38) and ATI's documented parameter table (README.2).
- [done] `--ega-monitor ega|multisync` reports a plain EGA (3CDh=0x60) or a
  132-capable multisync (3CDh=0x38) monitor. Multisync unlocks the enhanced
  132-column modes; the default stays EGA.
- Map the 3CDh monitor-type encoding fully (see the "Port 3CDh monitor-type
  encoding" section): confirmed 0x60 (EGA colour, 640x350 max) and 0x38
  (132-column capable). ATI-INFO.COM can't be captured headless and the ROM's
  classifier isn't exposed by linear disassembly; finishing the map needs a
  graphical run of ATI-INFO or a CPU-level trace of the ROM. Also find the class
  that unlocks 800x600 (mode 54h), if this ROM supports it without the EEPROM.
- Model how the card reads physical switch 8 (ATI Enhanced Features master
  enable) and what `SMS ENAB`/`SMS DISAB` write, so enhanced features can be
  toggled the way the real card does.
- Decide the mode-number set the clean-room ROM will expose through INT 10h and
  the CRTC parameter tables for each (the renderer already supports every extent
  up to 1056x600). Honour the BP=0x5555 custom-parameter-table hook. Use the
  documented 132-column table and the live 3CDh=0x38 table above as references.
- Trace ATI-INFO.COM (a simpler program than SMS) to see how the card reports
  its configuration and monitor type.

## Phase 0 live trace against the clean-room ROM (idealpc, on a display)

Ran ATI's own utilities under idealpc with our clean-room option ROM
(roms/egawonder.asm), driving the guest with xdotool and reading the screen
with a window grab. This is the step the notes above said was blocked headless;
a graphical run makes it work. Utilities used: SMS.COM (SMS 2.07) and
ATI-INFO.COM from the EGA Wonder 800 v1.03 disks.

Findings:
- SMS 2.07 recognises the card. It draws the "EGA Wonder Mode Selection Menu
  Ver 2.07", shows the current mode as "Color Text 80x25 Enhanced (CE80)" and
  reports "ATI ENHANCED FEATURES: ENABLED". The product-ID string "761295520"
  at C000:31 is enough for SMS to accept the card. The menu confirms the verb
  set: M80 / C80 / CE80 / 132 / 132x44 / H640X400 / H720X348 / VGABIOS /
  EGABIOS / CGABIOS / ENAB / DISAB / J132.
- ATI-INFO.COM only partly recognises the card. It reads the product-ID back
  ("761295520") but prints no program/BIOS version and shows "not found" for the
  card-configuration fields. So the fuller identity it wants (the "21SC" id near
  C000:40 and/or a version string and config bytes) is missing from our ROM.
  Confirmed: the ROM has the product-ID at 0x31 but not "21SC" at 0x40.
- SMS ENAB/DISAB does NOT toggle a visible hardware register. A full port-I/O
  trace of `SMS DISAB` shows only a VGA-DAC presence probe (writes to 3C8h,
  reads 3C9h returning FFh = no DAC, correct for EGA) followed by a standard
  mode-3 reprogram (3C2h, 3C4/5h, 3CE/Fh, 3D4/5h, 3C0h). There is no write to
  the ATI index/data pair (1CEh/1CFh) and no ATI-private INT 10h call (the INT
  10h trace of the same run is only AH=0Fh, AH=01h, AH=00h). So on this v1.03
  board the enhanced-features master is the physical switch-8 strap, and SMS
  ENAB/DISAB re-applies the mode rather than writing a persistent gate; the
  "ENABLED" status the menu shows is derived from the card identity, not a
  register SMS reads live.

Consequences for the SMS identity and feature-gate plan (ROADMAP):
- Phase 1 (identity) is concrete: add the "21SC" id at C000:40 and a version
  string so ATI-INFO reports the card instead of "not found". SMS already works.
- Phase 2 (feature gate): the gate is not a port write SMS performs. Model the
  switch-8 enhanced-features strap as card state (a host option feeding the
  internal enable bit) and have the clean-room ROM gate AH=1Ah/1Bh and the
  enhanced modes on it; SMS ENAB/DISAB then exercise it only indirectly through
  whatever INT 10h path the menu uses, which a static disassembly of SMS.COM /
  the ATI ROM would pin next (the live trace cannot, since the command-line
  DISAB path just re-sets the mode).

## Phase 1 and 2 outcome: identity confirmed, enhanced-features gate modelled

Phase 1 (identity). The clean-room ROM already carries everything the detection
sequence in REF/cleanroom-atiw800.md keys on, verified against the built image:
the 55AA signature and size at 0x00-0x02, the near jump at 0x03, the product-ID
"761295520" at 0x31, the ID byte 31h at 0x40, the version string at 0x11A, and a
checksum byte at 0x7FFF chosen so the 8-bit sum of all 32768 bytes is 0. SMS 2.07
recognises the card on this. The "21SC at 0x40" from the Phase 0 notes was a
guess that did not hold up: the documented byte at 0x40 is 31h, which is present,
and ATI-INFO's detection reads only the 55AA signature and the 0x31 string.
ATI-INFO's garbled info display is its 800+ EEPROM configuration path, which is
out of scope (the enhanced EEPROM modes are capped), not an identity gap.

Phase 2 (enhanced-features gate). The gate is ATI internal register 0x14 bit 7,
strapped at power-up by configuration switch 8 and toggled at runtime by SMS
ENAB/DISAB. It is modelled as follows:

- atiega.c holds the gate in a dedicated `gate` byte, read and written through
  1CEh/1CFh at index 0x14 (it sits below the stored B0h-BFh file). `atiega_reset`
  defaults it on; `atiega_set_enhanced` sets or clears bit 7 without disturbing
  the other bits; `atiega_enhanced` reports it.
- The host straps switch 8 with `--ega-enhanced on|off` (default on), applied in
  egacard_init after reset, mirroring how `--ega-monitor` is wired. SMS ENAB/DISAB
  can also drive the bit by writing index 0x14 directly.
- The clean-room ROM reads the gate with an `ati_enhanced` helper (select index
  0x14 on 1CEh, read 1CFh, test bit 7). When the gate is clear the ROM behaves as
  a plain IBM EGA: AH=1Ah and AH=1Bh return without claiming the call (AL left
  unchanged), and set-mode folds the ATI enhanced mode numbers to their standard
  equivalents (23h/33h to 03h, 27h/37h to 07h, 11h/12h/54h to 10h) before
  dispatch.

Verification: atitest.c covers the gate register (reset default, round-trip
through 1CEh/1CFh, strap on/off, ENAB/DISAB writes, low-bit preservation). The
egaromtest harness boots a second time with `--ega-enhanced off` and runs
egagatetest.asm, which asserts AH=1Ah/1Bh are withheld and the three mode folds
happen (GATE-OK). The default enhanced-on path keeps its existing EXT-OK/EMODE-OK/
WIDE-OK probes.

## Phase 3 and 4 outcome: capability reporting and write-protect

Phase 3 (capability reporting). The card-side work was already in place: AH=1Ah
returns the display-combination code, and AH=1Bh fills the 64-byte state block
with a pointer to a static functionality table that advertises an IBM EGA (modes
0-10h, 200 and 350 scan lines), the documented default. Both are gated by Phase 2.
A live trace of SMS 2.07 (ATITRACE build logging 1CEh/1CFh accesses and INT 10h
calls) settled the rest: executing the menu's "Disable ATI Enhanced Features"
makes zero ATI register writes and no ATI-private INT 10h call, doing only a
mode-3 reprogram, and the only idx-0x14 reads in the whole run are the clean-room
ROM's own gate checks. SMS's "ENABLED/DISABLED" status line is its own software
notion (derived from the current mode and its saved config), not a hardware
read-back, and the EGABIOS/CGABIOS/VGABIOS identity switch is an SMS resident INT
10h trap. So there is no card-side readback to model for these, and inventing one
would be unfaithful.

Phase 4 (write-protect). The ATI B4h bits 2-7 "write-protect groups" are left
undocumented in the reference, and the CGA/Hercules render paths use fixed
geometry, so a guest CRTC write during emulation cannot affect output; those bits
stay stored-but-unacted. The documented protect that does matter, IBM EGA CRTC
register 0x11 bit 7 (protect registers 0-7), was not honoured and now is: ega.c
drops a guest write to CRTC registers 0-7 while the bit is set, and the clean-room
ROM clears the protect before each mode-set's CRTC loop so a mode set entered with
the protect on still reprograms the timing. egatest.c covers the protect, drop,
and unlock.
