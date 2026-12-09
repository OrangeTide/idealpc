#!/bin/sh
# run-kbdtest.sh - boot idealpc's own system BIOS and check that non-ASCII keys
# and the extended (E0- and E1-prefixed) keys reach INT 16h and the BDA flags.
# The emulator injects, via --keys (set-2 scancodes), an F1 press, a gray Up
# arrow, a right-Ctrl, a Num Lock, a keypad 7, a second gray Up, a Pause
# (E1 14 77), and a final keypad 7. The BIOS must: enqueue F1 as 3B00 and the
# gray Up as 4800 through the standard read (scan in AH, 00 in AL); track
# right-Ctrl in BDA 40:96 bit 2 and 40:17 bit 2; return keypad 7 as 4737 with
# Num Lock on; return the second gray Up through the enhanced read (AH=10h) in
# its enhanced-keyboard form 48E0; and swallow the Pause sequence so its 45h
# (which aliases Num Lock) does not toggle the lock, leaving the final keypad 7
# still 4737. The probe prints RCTRL=, KP7=, ENH= and PAUSE=.
#
# Pass condition: 3B00, 4800, RCTRL=1404, KP7=4737, ENH=48E0, and PAUSE=4737 all
# appear. Guarded like the other probes: a missing tool or file prints SKIP and
# exits 0.
#
# Usage: sh tools/run-kbdtest.sh <idealpc> <ideal-bios.bin>

set -eu

BIN=${1:?missing idealpc binary path}
BIOS=${2:?missing ideal-bios.bin path}

ASM=tests/kbdtest.asm
TIMEOUT=${BIOS_TEST_TIMEOUT:-20}

skip() {
    echo "kbdtest: SKIP ($1)"
    exit 0
}

command -v nasm >/dev/null 2>&1 || skip "nasm not found"
[ -x "$BIN" ]  || skip "emulator not built at $BIN; run make first"
[ -f "$BIOS" ] || skip "ideal BIOS not built at $BIOS"

work=$(mktemp -d)
cleanup() { rm -rf "$work"; }
trap cleanup EXIT

nasm -f bin -o "$work/boot.bin" "$ASM"
img=$work/kbdtest.img
dd if=/dev/zero of="$img" bs=512 count=2880 status=none
dd if="$work/boot.bin" of="$img" conv=notrunc status=none

log=$work/out.log
: > "$log"
SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy \
    timeout "$TIMEOUT" "$BIN" --bios "$BIOS" \
    --keys "05 E0 75 E0 14 77 6C E0 75 E1 14 77 6C" \
    --fda "$img" > "$log" 2>&1 || true

fail() {
    echo "kbdtest: FAIL ($1)" >&2
    echo "--- emulator output ---" >&2
    grep -vE "^$" "$log" | tail -n 20 >&2
    exit 1
}

grep -q "3B00" "$log" || fail "F1 (scan code 3Bh) was not enqueued"
grep -q "4800" "$log" || fail "Up arrow (scan code 48h) was not enqueued"
grep -q "RCTRL=1404" "$log" || fail "right-Ctrl extended key not tracked in 40:96/40:17"
grep -q "KP7=4737" "$log" || fail "keypad 7 under Num Lock did not yield the digit '7'"
grep -q "ENH=48E0" "$log" || fail "enhanced read (AH=10h) did not return the gray key E0 form"
grep -q "PAUSE=4737" "$log" || fail "Pause (E1 1D 45) was not swallowed; it corrupted Num Lock"

echo "kbdtest: PASS (F1 3B00; gray Up 4800/enh 48E0; right-Ctrl; Num Lock keypad 7; Pause swallowed)"
exit 0
