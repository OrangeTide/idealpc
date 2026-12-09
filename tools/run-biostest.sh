#!/bin/sh
# run-biostest.sh - boot idealpc's own system BIOS and check it on the 0xE9
# channel. The BIOS loads the probe boot sector (tests/biostest.asm) through its
# INT 19h/13h path; the probe exercises INT 12h/11h/15h/16h/10h and prints a
# marker per check, ending in "BIOS-OK".
#
# Pass condition: MEM-OK, EQUIP-OK, CFG-OK, KBD-OK, VID-OK, FONT-OK and BIOS-OK all
# appear and BIOS-FAIL does not. Guarded like the other DOS probes: if a needed
# tool or file is missing it prints SKIP and exits 0.
#
# Usage: sh tools/run-biostest.sh <idealpc> <ideal-bios.bin>

set -eu

BIN=${1:?missing idealpc binary path}
BIOS=${2:?missing ideal-bios.bin path}

ASM=tests/biostest.asm
TIMEOUT=${BIOS_TEST_TIMEOUT:-20}

skip() {
    echo "biostest: SKIP ($1)"
    exit 0
}

command -v nasm >/dev/null 2>&1 || skip "nasm not found"
[ -x "$BIN" ]  || skip "emulator not built at $BIN; run make first"
[ -f "$BIOS" ] || skip "ideal BIOS not built at $BIOS"

work=$(mktemp -d)
cleanup() { rm -rf "$work"; }
trap cleanup EXIT

nasm -f bin -o "$work/boot.bin" "$ASM"
img=$work/biostest.img
dd if=/dev/zero of="$img" bs=512 count=2880 status=none
dd if="$work/boot.bin" of="$img" conv=notrunc status=none

log=$work/out.log
: > "$log"
SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy \
    timeout "$TIMEOUT" "$BIN" --bios "$BIOS" --fda "$img" > "$log" 2>&1 || true

fail() {
    echo "biostest: FAIL ($1)" >&2
    echo "--- emulator output ---" >&2
    tail -n 20 "$log" >&2
    exit 1
}

grep -q "BIOS-FAIL" "$log" && fail "a BIOS service check failed"
grep -q "MEM-OK"   "$log" || fail "INT 12h memory size wrong"
grep -q "EQUIP-OK" "$log" || fail "INT 11h equipment wrong"
grep -q "CFG-OK"   "$log" || fail "INT 15h AH=C0h config wrong"
grep -q "KBD-OK"   "$log" || fail "INT 16h status wrong"
grep -q "VID-OK"   "$log" || fail "INT 10h get-mode wrong"
grep -q "FONT-OK"  "$log" || fail "INT 10h AH=1130h ROM 8x8 font pointer wrong"
grep -q "BIOS-OK"  "$log" || fail "probe did not complete (boot path?)"

echo "biostest: PASS (boot; mem; equip; config; keyboard; video; font)"
exit 0
