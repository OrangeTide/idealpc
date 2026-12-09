#!/bin/sh
# run-setuptest.sh - drive idealpc's in-ROM Setup over a serial pipe and check
# it. The emulator exposes COM1 as a pair of FIFOs (--com1 pipe:PATH); setupdrv
# plays an expect/send script against the Setup menu (ESC to enter, "1" to exit)
# and captures everything the Setup prints. The captured text must show the
# title and the memory and equipment fields, and the machine must boot after
# Setup returns (the boot probe prints BIOS-OK).
#
# Guarded like the other probes: a missing tool or file prints SKIP and exits 0.
#
# Usage: sh tools/run-setuptest.sh <idealpc> <ideal-bios.bin> <setupdrv>

set -eu

BIN=${1:?missing idealpc binary path}
BIOS=${2:?missing ideal-bios.bin path}
DRV=${3:?missing setupdrv path}

ASM=tests/biostest.asm
TIMEOUT=${BIOS_TEST_TIMEOUT:-20}

skip() {
    echo "setuptest: SKIP ($1)"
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
img=$work/setuptest.img
dd if=/dev/zero of="$img" bs=512 count=2880 status=none
dd if="$work/boot.bin" of="$img" conv=notrunc status=none

base=$work/pipe
cap=$work/cap.txt
emulog=$work/emu.log
: > "$cap"
: > "$emulog"

SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy \
    timeout "$TIMEOUT" "$BIN" --bios "$BIOS" --com1 "pipe:$base" \
    --fda "$img" > "$emulog" 2>&1 &
emupid=$!

"$DRV" "$base" "$cap" || true

kill "$emupid" 2>/dev/null || true
wait "$emupid" 2>/dev/null || true

fail() {
    echo "setuptest: FAIL ($1)" >&2
    echo "--- captured Setup output ---" >&2
    tr -d '\r' < "$cap" >&2
    exit 1
}

grep -q "idealpc SETUP" "$cap" || fail "Setup title did not appear"
grep -q "Base memory"   "$cap" || fail "base memory field missing"
grep -q "640 KB"        "$cap" || fail "base memory value wrong"
grep -q "Equipment"     "$cap" || fail "equipment field missing"
grep -q "Set to: 12:34:56" "$cap" || fail "set-time edit did not write the RTC"
grep -q "1.2 MB"           "$cap" || fail "diskette A edit did not take"
grep -q "type 47"          "$cap" || fail "fixed disk 0 edit did not take"
grep -q "786/4/26"         "$cap" || fail "type-47 geometry edit did not take"
grep -q "Set to: 12/08/25" "$cap" || fail "set-date edit did not write the RTC"
grep -q "MDA 80x25"        "$cap" || fail "display-mode edit did not take"
grep -q "BIOS-OK" "$emulog"    || fail "did not boot after Setup returned"

echo "setuptest: PASS (serial Setup: time, date, diskette, disk, display edits; boots)"
exit 0
