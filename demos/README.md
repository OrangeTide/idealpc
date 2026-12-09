# EGA graphics demos

Small programs that show off the clean-room EGA Wonder option ROM
(`roms/egawonder.asm`) and idealpc's EGA rendering. Each demo is a 512-byte
boot sector: it needs only the BIOS and the EGA option ROM that come up at
POST, no operating system. That keeps them self-contained and freely
distributable.

## Demos

- `ega_bars.asm` - mode 0Dh (320x200 sixteen-colour planar). Draws one
  horizontal bar per palette colour with the INT 10h AH=09h character writer,
  then labels the screen with the AH=0Eh graphics teletype. Shows planar
  graphics and graphics-mode character output.
- `ega_hires.asm` - mode 54h (800x600 sixteen-colour planar, the Wonder 800's
  headline enhanced mode). Same colour bars and label at 800x600.
- `herc_stripes.asm` - puts the card into Hercules emulation (ATI extension
  register B4h) and the 720x348 Hercules graphics mode, then fills the page
  with a vertical-stripe pattern. Shows the Hercules monochrome graphics path.
- `cga_emul.asm` - switches the card into CGA emulation (ATI extension register
  B4h bit 0), drives the CGA mode-control register at 3D8h, and fills the 320x200
  four-colour page with a repeating colour pattern. Shows the CGA-emulation path.

## Building

    make demos

Each demo assembles with nasm and is padded to a 1.44 MB floppy image under
`_out/` (for example `_out/ega_bars.img`).

## Running

    sh tools/run-demo.sh ega_bars

The script assembles the demo, builds the floppy image, and boots it under
idealpc with the EGA option ROM. It expects the emulator and ROM to be built
(`make` and `make egarom`) and a 5170 BIOS in `bios/`; override the paths with
the `BIN`, `ROM`, `BIOS_E`, and `BIOS_O` environment variables if yours live
elsewhere. Each demo draws its screen and then halts, so it stays on display.
