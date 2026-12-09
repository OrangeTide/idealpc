#!/bin/sh
# run-pmswtest.sh - boot idealpc's own system BIOS and check its INT 15h
# AH=89h switch to protected mode on the 0xE9 channel. The probe
# (tests/pmswtest.asm) builds the GDT the service expects, calls it, and on
# success resumes in protected mode and prints PMODE-OK.
#
# Pass condition: PMODE-OK appears. Guarded like the other probes: a missing
# tool or file prints SKIP and exits 0.
#
# Usage: sh tools/run-pmswtest.sh <idealpc> <ideal-bios.bin>

set -eu

BIN=${1:?missing idealpc binary path}
BIOS=${2:?missing ideal-bios.bin path}

ASM=tests/pmswtest.asm
TIMEOUT=${BIOS_TEST_TIMEOUT:-20}

skip() {
    echo "pmswtest: SKIP ($1)"
    exit 0
}

command -v nasm >/dev/null 2>&1 || skip "nasm not found"
[ -x "$BIN" ]  || skip "emulator not built at $BIN; run make first"
[ -f "$BIOS" ] || skip "ideal BIOS not built at $BIOS"

work=$(mktemp -d)
cleanup() { rm -rf "$work"; }
trap cleanup EXIT

nasm -f bin -o "$work/boot.bin" "$ASM"
img=$work/pmswtest.img
dd if=/dev/zero of="$img" bs=512 count=2880 status=none
dd if="$work/boot.bin" of="$img" conv=notrunc status=none

log=$work/out.log
: > "$log"
SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy \
    timeout "$TIMEOUT" "$BIN" --bios "$BIOS" --fda "$img" > "$log" 2>&1 || true

fail() {
    echo "pmswtest: FAIL ($1)" >&2
    echo "--- emulator output ---" >&2
    tail -n 20 "$log" >&2
    exit 1
}

grep -q "PMODE-OK" "$log" || fail "did not resume in protected mode"

echo "pmswtest: PASS (INT 15h AH=89h switch to protected mode)"
exit 0
