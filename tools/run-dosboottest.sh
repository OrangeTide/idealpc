#!/bin/sh
# run-dosboottest.sh - boot a real DOS on idealpc's own clean-room system BIOS
# and confirm it reaches a running DOS program.
#
# This is the end-to-end check for the ideal BIOS: the machine powers on, POST
# runs, INT 19h reads the FreeDOS boot sector through the BIOS INT 13h floppy
# path, and DOS loads and runs tests/dosboottest.asm from AUTOEXEC.BAT. The
# probe asks DOS for its version (INT 21h AH=30h) and writes DOSBOOT-OK plus the
# version to the 0xE9 channel, which idealpc forwards to stderr. A pass proves
# the clean-room BIOS carries a stock DOS all the way to user code; a BIOS that
# could not boot DOS never runs the probe, so the marker never appears.
#
# Unlike the split-ROM DOS probes, this boots the ideal BIOS as a flat image
# with --bios. Like the others it is guarded: it needs things that are not in
# the source tree (a built emulator, nasm, mtools, the BIOS, and a bootable DOS
# floppy). When any is missing it prints a SKIP line and exits 0 so `make test`
# still passes on a bare checkout. It fails (exit 1) only when every prerequisite
# is present but the probe does not report a pass.
#
# Usage: sh tools/run-dosboottest.sh <idealpc> <ideal-bios.bin> <floppy>

set -eu

BIN=${1:?missing idealpc binary path}
BIOS=${2:?missing ideal-bios.bin path}
FLOPPY=${3:?missing DOS floppy image path}

ASM=tests/dosboottest.asm
PASS=DOSBOOT-OK
TIMEOUT=${DOSBOOT_TIMEOUT:-45}

skip() {
    echo "dosboottest: SKIP ($1)"
    exit 0
}

command -v nasm  >/dev/null 2>&1 || skip "nasm not found"
command -v mcopy >/dev/null 2>&1 || skip "mtools not found"
command -v timeout >/dev/null 2>&1 || skip "timeout not found"
[ -x "$BIN" ]    || skip "emulator not built at $BIN; run make first"
[ -f "$BIOS" ]   || skip "ideal BIOS not built at $BIOS"
[ -f "$FLOPPY" ] || skip "DOS floppy not found at $FLOPPY"

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

nasm -f bin -o "$work/DOSBOOT.COM" "$ASM"

# A scratch copy of the floppy with the probe dropped in and AUTOEXEC.BAT set to
# run it at boot. The original image is left untouched.
img=$work/dosboot.img
cp "$FLOPPY" "$img"
mcopy -i "$img" -o "$work/DOSBOOT.COM" ::DOSBOOT.COM
mdel -i "$img" ::AUTOEXEC.BAT >/dev/null 2>&1 || true
printf 'DOSBOOT\r\n' > "$work/autoexec.tmp"
mcopy -i "$img" -o "$work/autoexec.tmp" ::AUTOEXEC.BAT

# Boot headless, bounded by timeout; DOS keeps running after the probe exits, so
# the timeout firing is expected and not itself a failure. The marker on the
# 0xE9 channel (forwarded to stderr) is the pass signal.
log=$work/out.log
SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy \
    timeout "$TIMEOUT" "$BIN" --bios "$BIOS" --fda "$img" \
    > "$log" 2>&1 || true

if grep -a -q "$PASS" "$log"; then
    echo "dosboottest: PASS ($(grep -a -o "${PASS} v[0-9.]*" "$log" | head -1))"
    exit 0
fi

echo "dosboottest: FAIL (no '$PASS' on the 0xE9 channel within ${TIMEOUT}s)" >&2
echo "--- emulator output ---" >&2
tail -n 20 "$log" >&2
exit 1
