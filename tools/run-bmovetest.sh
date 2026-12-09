#!/bin/sh
# run-bmovetest.sh - boot idealpc's own system BIOS and check its INT 15h
# AH=87h block move on the 0xE9 channel. The probe (tests/bmovetest.asm)
# copies a pattern from conventional memory up into extended memory and back,
# then compares. It needs extended memory, so the emulator runs with --ext.
#
# Pass condition: BMOVE-OK appears and BMOVE-FAIL does not. Guarded like the
# other probes: a missing tool or file prints SKIP and exits 0.
#
# Usage: sh tools/run-bmovetest.sh <idealpc> <ideal-bios.bin>

set -eu

BIN=${1:?missing idealpc binary path}
BIOS=${2:?missing ideal-bios.bin path}

ASM=tests/bmovetest.asm
TIMEOUT=${BIOS_TEST_TIMEOUT:-20}

skip() {
    echo "bmovetest: SKIP ($1)"
    exit 0
}

command -v nasm >/dev/null 2>&1 || skip "nasm not found"
[ -x "$BIN" ]  || skip "emulator not built at $BIN; run make first"
[ -f "$BIOS" ] || skip "ideal BIOS not built at $BIOS"

work=$(mktemp -d)
cleanup() { rm -rf "$work"; }
trap cleanup EXIT

nasm -f bin -o "$work/boot.bin" "$ASM"
img=$work/bmovetest.img
dd if=/dev/zero of="$img" bs=512 count=2880 status=none
dd if="$work/boot.bin" of="$img" conv=notrunc status=none

log=$work/out.log
: > "$log"
SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy \
    timeout "$TIMEOUT" "$BIN" --bios "$BIOS" --ext 64 --fda "$img" \
    > "$log" 2>&1 || true

fail() {
    echo "bmovetest: FAIL ($1)" >&2
    echo "--- emulator output ---" >&2
    tail -n 20 "$log" >&2
    exit 1
}

grep -q "BMOVE-FAIL" "$log" && fail "the round-trip pattern did not match"
grep -q "BMOVE-OK"   "$log" || fail "probe did not complete (block move hung?)"

echo "bmovetest: PASS (INT 15h AH=87h round trip through extended memory)"
exit 0
