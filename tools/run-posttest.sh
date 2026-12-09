#!/bin/sh
# run-posttest.sh - boot idealpc's own system BIOS with POST checkpoints echoed
# (--debug=i) and confirm the power-on self test runs to completion. Each POST
# step latches a code to port 80h; the sequence 01..0D then FF proves the CPU
# register/flag test (01), 8042 self-test and keyboard reset (04), ROM checksum
# (07), base memory test (08), extended memory check (09), floppy (0B) and
# fixed-disk (0C) controller self-tests, and the option-ROM scan (0D) each ran
# and passed (reached the next checkpoint). The run uses --ext so the extended
# memory probe actually exercises RAM above 1 MB. A diagnostic failure would halt
# at an error code (C0h..CEh) and never reach FF.
#
# A boot probe (tests/biostest.asm) is used only to give INT 19h something to
# load; this test checks the POST trace, not the probe's own markers. Guarded
# like the other probes: a missing tool or file prints SKIP and exits 0.
#
# Usage: sh tools/run-posttest.sh <idealpc> <ideal-bios.bin>

set -eu

BIN=${1:?missing idealpc binary path}
BIOS=${2:?missing ideal-bios.bin path}

ASM=tests/biostest.asm
TIMEOUT=${BIOS_TEST_TIMEOUT:-20}

skip() {
    echo "posttest: SKIP ($1)"
    exit 0
}

command -v nasm >/dev/null 2>&1 || skip "nasm not found"
[ -x "$BIN" ]  || skip "emulator not built at $BIN; run make first"
[ -f "$BIOS" ] || skip "ideal BIOS not built at $BIOS"

work=$(mktemp -d)
cleanup() { rm -rf "$work"; }
trap cleanup EXIT

nasm -f bin -o "$work/boot.bin" "$ASM"
img=$work/posttest.img
dd if=/dev/zero of="$img" bs=512 count=2880 status=none
dd if="$work/boot.bin" of="$img" conv=notrunc status=none

log=$work/out.log
: > "$log"
SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy \
    timeout "$TIMEOUT" "$BIN" --debug=ij --bios "$BIOS" --ext 1024 --fda "$img" \
    > "$log" 2>&1 || true

fail() {
    echo "posttest: FAIL ($1)" >&2
    echo "--- POST trace ---" >&2
    grep "POST" "$log" >&2 || true
    exit 1
}

grep -qE "POST C2" "$log" && fail "8042 self-test failed"
grep -qE "POST C3" "$log" && fail "base memory test failed"
grep -qE "POST C4" "$log" && fail "interrupt controller test failed"
grep -qE "POST C5" "$log" && fail "timer count test failed"
grep -qE "POST C7" "$log" && fail "timer IRQ not reaching INT 08h"
grep -qE "POST C8" "$log" && fail "DMA controller test failed"
grep -qE "POST C9" "$log" && fail "real-time clock test failed"
grep -qE "POST CA" "$log" && fail "floppy controller test failed"
grep -qE "POST C0" "$log" && fail "CPU register/flag test failed"
grep -qE "POST C6" "$log" && fail "RTC periodic interrupt not firing"
grep -qE "POST CB" "$log" && fail "fixed-disk controller test failed"
grep -qE "POST CC" "$log" && fail "RTC update interrupt not firing"
grep -qE "POST CD" "$log" && fail "extended memory check failed"
grep -qE "POST CE" "$log" && fail "keyboard IRQ not reaching INT 09h"
for code in 01 02 03 04 05 06 07 08 09 0A 0B 0C 0D FF; do
    grep -qE "POST $code" "$log" || fail "missing POST checkpoint $code"
done
grep -q "SPKR ON" "$log" || fail "no POST-success beep"

echo "posttest: PASS (POST run; CPU, PIC, PIT, 8042+reset, mem, extmem, RTC, DMA, FDC, HDC, option-ROM, IRQ0/1, RTC periodic+update, beep)"
exit 0
