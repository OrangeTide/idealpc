#!/bin/sh
# run-optromtest.sh - boot idealpc's own system BIOS with an EGA adapter and its
# option ROM, and check the POST option-ROM scan ran the ROM. The probe
# (tests/optromtest.asm) reads the INT 10h vector: a hooked vector (segment
# C000h) proves the BIOS found and initialized the ROM.
#
# Pass condition: OPTROM-OK appears and OPTROM-FAIL does not. Guarded like the
# other probes: a missing tool or file prints SKIP and exits 0.
#
# Usage: sh tools/run-optromtest.sh <idealpc> <ideal-bios.bin> <egawonder.rom>

set -eu

BIN=${1:?missing idealpc binary path}
BIOS=${2:?missing ideal-bios.bin path}
ROM=${3:?missing egawonder.rom path}

ASM=tests/optromtest.asm
TIMEOUT=${BIOS_TEST_TIMEOUT:-20}

skip() {
    echo "optromtest: SKIP ($1)"
    exit 0
}

command -v nasm >/dev/null 2>&1 || skip "nasm not found"
[ -x "$BIN" ]  || skip "emulator not built at $BIN; run make first"
[ -f "$BIOS" ] || skip "ideal BIOS not built at $BIOS"
[ -f "$ROM" ]  || skip "EGA option ROM not built at $ROM; run make egarom"

work=$(mktemp -d)
cleanup() { rm -rf "$work"; }
trap cleanup EXIT

nasm -f bin -o "$work/boot.bin" "$ASM"
img=$work/optromtest.img
dd if=/dev/zero of="$img" bs=512 count=2880 status=none
dd if="$work/boot.bin" of="$img" conv=notrunc status=none

log=$work/out.log
: > "$log"
SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy \
    timeout "$TIMEOUT" "$BIN" --bios "$BIOS" --ega --ega-rom "$ROM" \
    --fda "$img" > "$log" 2>&1 || true

fail() {
    echo "optromtest: FAIL ($1)" >&2
    echo "--- emulator output ---" >&2
    tail -n 20 "$log" >&2
    exit 1
}

grep -q "OPTROM-FAIL" "$log" && fail "INT 10h not hooked (ROM init not run?)"
grep -q "OPTROM-OK"   "$log" || fail "probe did not complete (boot path?)"

echo "optromtest: PASS (POST option-ROM scan ran the EGA ROM)"
exit 0
