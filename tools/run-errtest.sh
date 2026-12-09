#!/bin/sh
# run-errtest.sh - check the POST error summary and the F1-resume / F2-Setup
# prompt. The emulator loads a CMOS image whose diagnostic-status byte (0Eh) has
# the "configuration checksum bad" bit set. idealpc recomputes a valid checksum
# for the configuration area at startup, but 0Eh is outside that range and is
# left as the file set it, so POST finds the recorded soft error. The BIOS must
# list it and stop with "press F1 to resume, F2 to run SETUP". The driver, over
# the serial console, sends a non-ESC byte to resume; the machine must then boot
# the probe (which prints BIOS-OK).
#
# Guarded like the other probes: a missing tool or file prints SKIP and exits 0.
#
# Usage: sh tools/run-errtest.sh <idealpc> <ideal-bios.bin> <setupdrv>

set -eu

BIN=${1:?missing idealpc binary path}
BIOS=${2:?missing ideal-bios.bin path}
DRV=${3:?missing setupdrv path}

ASM=tests/biostest.asm
TIMEOUT=${BIOS_TEST_TIMEOUT:-20}

skip() {
    echo "errtest: SKIP ($1)"
    exit 0
}

command -v nasm >/dev/null 2>&1 || skip "nasm not found"
[ -x "$BIN" ]  || skip "emulator not built at $BIN; run make first"
[ -f "$BIOS" ] || skip "ideal BIOS not built at $BIOS"
[ -x "$DRV" ]  || skip "setupdrv not built at $DRV"

work=$(mktemp -d)
cleanup() {
    [ -n "${emupid:-}" ] && kill "$emupid" 2>/dev/null || true
    rm -rf "$work"
}
trap cleanup EXIT

nasm -f bin -o "$work/boot.bin" "$ASM"
img=$work/errtest.img
dd if=/dev/zero of="$img" bs=512 count=2880 status=none
dd if="$work/boot.bin" of="$img" conv=notrunc status=none

# a 128-byte CMOS image: base memory 640 KB (15h/16h) so the boot probe's
# INT 12h check passes, and the diagnostic-status byte (0Eh) carrying the
# checksum-bad bit (6). The emulator fixes the configuration checksum and the
# floppy/equipment bytes at startup, so the machine still boots; 0Eh is outside
# the checksum range and survives to the guest.
cmos=$work/err.cmos
dd if=/dev/zero of="$cmos" bs=1 count=128 status=none
printf '\200' | dd of="$cmos" bs=1 seek=21 count=1 conv=notrunc status=none  # 15h lo=0x80
printf '\002' | dd of="$cmos" bs=1 seek=22 count=1 conv=notrunc status=none  # 16h hi=0x02
printf '\100' | dd of="$cmos" bs=1 seek=14 count=1 conv=notrunc status=none  # 0Eh bit6

base=$work/pipe
cap=$work/cap.txt
emulog=$work/emu.log
: > "$cap"
: > "$emulog"

SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy \
    timeout "$TIMEOUT" "$BIN" --bios "$BIOS" --cmos "$cmos" \
    --com1 "pipe:$base" --fda "$img" > "$emulog" 2>&1 &
emupid=$!

# one script step: when the resume/Setup prompt appears, send a byte to resume
"$DRV" "$base" "$cap" "run SETUP" "R" || true

kill "$emupid" 2>/dev/null || true
wait "$emupid" 2>/dev/null || true

fail() {
    echo "errtest: FAIL ($1)" >&2
    echo "--- captured console ---" >&2
    tr -d '\r' < "$cap" >&2
    exit 1
}

grep -q "POST errors:"       "$cap" || fail "no POST error summary"
grep -q "162"                "$cap" || fail "checksum error (162) not listed"
grep -q "F2 to run SETUP"    "$cap" || fail "resume/Setup prompt missing"
grep -q "BIOS-OK"         "$emulog" || fail "machine did not boot after resume"

echo "errtest: PASS (POST error summary; F1 resume boots)"
exit 0
