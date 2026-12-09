#!/bin/sh
# run-sbtest.sh - assemble tests/sbtest.asm, run it under idealpc on a FreeDOS
# floppy, and check for the Sound Blaster pass marker on the 0xE9 channel.
#
# This is a guarded test: it needs things that are not in the source tree (a
# built emulator, nasm, mtools, a BIOS, and a bootable DOS floppy). When any of
# them is missing it prints a SKIP line and exits 0, so `make test` still
# passes on a bare checkout. It fails (exit 1) only when every prerequisite is
# present but the probe does not report a pass.
#
# Usage: sh tools/run-sbtest.sh <idealpc> <ideal-bios.bin> <floppy>

set -eu

BIN=${1:?missing idealpc binary path}
BIOS=${2:?missing ideal-bios.bin path}
FLOPPY=${3:?missing DOS floppy image path}

ASM=tests/sbtest.asm
PASS=SDV02.01PASS
TIMEOUT=${SB_DOS_TIMEOUT:-30}

skip() {
    echo "sbdostest: SKIP ($1)"
    exit 0
}

command -v nasm  >/dev/null 2>&1 || skip "nasm not found"
command -v mcopy >/dev/null 2>&1 || skip "mtools not found"
command -v timeout >/dev/null 2>&1 || skip "timeout not found"
[ -x "$BIN" ]     || skip "emulator not built at $BIN; run make first"
[ -f "$BIOS" ]    || skip "ideal BIOS not built at $BIOS"
[ -f "$FLOPPY" ]  || skip "DOS floppy not found at $FLOPPY"

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

nasm -f bin -o "$work/SBTEST.COM" "$ASM"

# A scratch copy of the floppy with the probe dropped in and AUTOEXEC.BAT set
# to run it at boot. The original image is left untouched.
img=$work/sbtest.img
cp "$FLOPPY" "$img"
mcopy -i "$img" -o "$work/SBTEST.COM" ::SBTEST.COM
mdel -i "$img" ::AUTOEXEC.BAT >/dev/null 2>&1 || true
printf 'SBTEST\r\n' > "$work/autoexec.tmp"
mcopy -i "$img" -o "$work/autoexec.tmp" ::AUTOEXEC.BAT

# Boot headless. The emulator runs until killed, so bound it with timeout; the
# probe writes its result to the 0xE9 debug port, which idealpc forwards to
# stderr. Dummy SDL drivers keep it off any real video or audio device.
log=$work/out.log
SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy \
    timeout "$TIMEOUT" "$BIN" --bios "$BIOS" --sb --fda "$img" \
    > "$log" 2>&1 || true

if grep -q "$PASS" "$log"; then
    echo "sbdostest: PASS ($PASS)"
    exit 0
fi

echo "sbdostest: FAIL (no '$PASS' on the 0xE9 channel within ${TIMEOUT}s)" >&2
echo "--- emulator output ---" >&2
tail -n 20 "$log" >&2
exit 1
