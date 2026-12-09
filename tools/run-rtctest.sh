#!/bin/sh
# run-rtctest.sh - assemble tests/rtctest.asm, run it under idealpc on a FreeDOS
# floppy, and check for the RTC wait pass marker on the 0xE9 channel.
#
# This proves the RTC IRQ8 path end to end: INT 15h AH=86h (wait) returns only
# if the MC146818 periodic interrupt is delivered on IRQ8, so a pass means the
# whole chain works. With IRQ8 broken the guest call hangs and this runner times
# out and fails.
#
# Like run-sbtest.sh this is a guarded test: it needs things that are not in the
# source tree (a built emulator, nasm, mtools, a BIOS, and a bootable DOS
# floppy). When any is missing it prints a SKIP line and exits 0 so `make test`
# still passes on a bare checkout. It fails (exit 1) only when every
# prerequisite is present but the probe does not report a pass.
#
# Usage: sh tools/run-rtctest.sh <idealpc> <ideal-bios.bin> <floppy>

set -eu

BIN=${1:?missing idealpc binary path}
BIOS=${2:?missing ideal-bios.bin path}
FLOPPY=${3:?missing DOS floppy image path}

ASM=tests/rtctest.asm
PASS=RTC86PASS
TIMEOUT=${RTC_DOS_TIMEOUT:-30}

skip() {
    echo "rtcdostest: SKIP ($1)"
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

nasm -f bin -o "$work/RTCTEST.COM" "$ASM"

# A scratch copy of the floppy with the probe dropped in and AUTOEXEC.BAT set to
# run it at boot. The original image is left untouched.
img=$work/rtctest.img
cp "$FLOPPY" "$img"
mcopy -i "$img" -o "$work/RTCTEST.COM" ::RTCTEST.COM
mdel -i "$img" ::AUTOEXEC.BAT >/dev/null 2>&1 || true
printf 'RTCTEST\r\n' > "$work/autoexec.tmp"
mcopy -i "$img" -o "$work/autoexec.tmp" ::AUTOEXEC.BAT

# Boot headless, bounded by timeout; the probe writes its result to the 0xE9
# debug port, which idealpc forwards to stderr. Dummy SDL drivers keep it off
# any real video or audio device.
log=$work/out.log
SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy \
    timeout "$TIMEOUT" "$BIN" --bios "$BIOS" --fda "$img" \
    > "$log" 2>&1 || true

if grep -q "$PASS" "$log"; then
    echo "rtcdostest: PASS ($(grep -o "${PASS}[^ ]* [0-9A-F]*" "$log" | head -1))"
    exit 0
fi

echo "rtcdostest: FAIL (no '$PASS' on the 0xE9 channel within ${TIMEOUT}s)" >&2
echo "--- emulator output ---" >&2
tail -n 20 "$log" >&2
exit 1
