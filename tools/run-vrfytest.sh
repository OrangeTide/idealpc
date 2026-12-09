#!/bin/sh
# run-vrfytest.sh - assemble tests/vrfytest.asm, run it under idealpc on a DOS
# floppy, and check for the verify pass marker on the 0xE9 channel.
#
# This proves the floppy verify path end to end: INT 13h AH=04h (verify sectors)
# returns success only if idealpc honours the DMA verify transfer type, since
# the AT BIOS serves the verify with an ordinary FDC READ and a DMA channel
# programmed to count without storing. With verify mode ignored the sectors
# would be written into the guest buffer or the transfer would miss terminal
# count and the call would report an error.
#
# Like run-rtctest.sh this is a guarded test: it needs things that are not in
# the source tree (a built emulator, nasm, mtools, a BIOS, and a bootable DOS
# floppy). When any is missing it prints a SKIP line and exits 0 so `make test`
# still passes on a bare checkout. It fails (exit 1) only when every prerequisite
# is present but the probe does not report a pass.
#
# Usage: sh tools/run-vrfytest.sh <idealpc> <ideal-bios.bin> <floppy>

set -eu

BIN=${1:?missing idealpc binary path}
BIOS=${2:?missing ideal-bios.bin path}
FLOPPY=${3:?missing DOS floppy image path}

ASM=tests/vrfytest.asm
PASS=VRFY04PASS
TIMEOUT=${VRFY_DOS_TIMEOUT:-30}

skip() {
    echo "vrfydostest: SKIP ($1)"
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

nasm -f bin -o "$work/VRFYTEST.COM" "$ASM"

# A scratch copy of the floppy with the probe dropped in and AUTOEXEC.BAT set to
# run it at boot. The original image is left untouched.
img=$work/vrfytest.img
cp "$FLOPPY" "$img"
mcopy -i "$img" -o "$work/VRFYTEST.COM" ::VRFYTEST.COM
mdel -i "$img" ::AUTOEXEC.BAT >/dev/null 2>&1 || true
printf 'VRFYTEST\r\n' > "$work/autoexec.tmp"
mcopy -i "$img" -o "$work/autoexec.tmp" ::AUTOEXEC.BAT

# Boot headless, bounded by timeout; the probe writes its result to the 0xE9
# debug port, which idealpc forwards to stderr. Dummy SDL drivers keep it off
# any real video or audio device.
log=$work/out.log
SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy \
    timeout "$TIMEOUT" "$BIN" --bios "$BIOS" --fda "$img" \
    > "$log" 2>&1 || true

if grep -q "$PASS" "$log"; then
    echo "vrfydostest: PASS ($(grep -o "${PASS}" "$log" | head -1))"
    exit 0
fi

echo "vrfydostest: FAIL (no '$PASS' on the 0xE9 channel within ${TIMEOUT}s)" >&2
echo "--- emulator output ---" >&2
tail -n 20 "$log" >&2
exit 1
