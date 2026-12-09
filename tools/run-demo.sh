#!/bin/sh
# run-demo.sh - build and boot one of the EGA graphics demos under idealpc.
#
# The demos are self-contained boot sectors (demos/*.asm): they need the BIOS
# and the clean-room EGA Wonder option ROM, but no operating system. This
# script assembles the demo, pads it to a floppy image, and boots it.
#
# Usage: sh tools/run-demo.sh <name>
#   <name> is one of the demos in demos/ without the extension, e.g. ega_bars,
#   ega_hires, herc_stripes.
#
# Environment overrides:
#   BIN        idealpc binary (default _out/idealpc)
#   ROM        EGA option ROM (default _out/egawonder.rom)
#   BIOS       system BIOS, a flat image (default bios/ideal/ideal-bios.bin)

set -eu

NAME=${1:?usage: sh tools/run-demo.sh <name> (e.g. ega_bars)}

OUT=${OUT:-_out}
BIN=${BIN:-$OUT/idealpc}
ROM=${ROM:-$OUT/egawonder.rom}
BIOS=${BIOS:-bios/ideal/ideal-bios.bin}

SRC=demos/$NAME.asm
[ -f "$SRC" ] || { echo "no such demo: $SRC" >&2; exit 1; }
command -v nasm >/dev/null 2>&1 || { echo "nasm not found" >&2; exit 1; }
[ -x "$BIN" ] || { echo "idealpc not built at $BIN; run make first" >&2; exit 1; }
[ -f "$ROM" ] || { echo "EGA ROM not built at $ROM; run make egarom" >&2; exit 1; }
[ -f "$BIOS" ] || { echo "system BIOS not found at $BIOS; run make bios" >&2; exit 1; }

IMG=$OUT/$NAME.img
nasm -f bin -o "$IMG" "$SRC"
truncate -s 1474560 "$IMG"

exec "$BIN" --bios "$BIOS" --ega --ega-rom "$ROM" --fda "$IMG"
