#!/bin/sh
# run-hlttest.sh - assemble tests/hlttest.asm, run it under idealpc on a DOS
# floppy, and check the HLT wake-on-interrupt behaviour on the 0xE9 channel.
#
# This proves a halted CPU wakes only when interrupts are enabled: "sti; hlt"
# wakes on the next timer IRQ (prints WOKE1) and "cli; hlt" stays halted forever
# (WOKE2 never appears). A correct machine therefore hangs on the second hlt, so
# the pass condition is WOKE1 present and WOKE2 absent. A machine that wakes a
# halted CPU with IF clear prints WOKE2, which is the failure.
#
# Because the correct machine never exits, the runner does not wait on a fixed
# timeout. It runs the emulator in the background and polls the log: it fails as
# soon as WOKE2 appears, and once WOKE1 appears it waits a short grace period for
# a (buggy) WOKE2 before declaring a pass and stopping the emulator. Run time is
# then boot time plus the grace period, independent of host and BIOS speed. A
# hard ceiling bounds a machine that never reaches the probe at all.
#
# Like the other DOS probes this is guarded: it needs things not in the source
# tree (a built emulator, nasm, mtools, a BIOS, a bootable DOS floppy). When any
# is missing it prints a SKIP line and exits 0 so `make test` still passes on a
# bare checkout.
#
# Usage: sh tools/run-hlttest.sh <idealpc> <ideal-bios.bin> <floppy>

set -eu

BIN=${1:?missing idealpc binary path}
BIOS=${2:?missing ideal-bios.bin path}
FLOPPY=${3:?missing DOS floppy image path}

ASM=tests/hlttest.asm
# Hard ceiling in seconds for WOKE1 to appear (boot plus reaching the probe),
# and the grace period after WOKE1 to watch for a buggy WOKE2.
CEILING=${HLT_DOS_CEILING:-40}
GRACE=${HLT_DOS_GRACE:-2}

skip() {
    echo "hltdostest: SKIP ($1)"
    exit 0
}

command -v nasm  >/dev/null 2>&1 || skip "nasm not found"
command -v mcopy >/dev/null 2>&1 || skip "mtools not found"
[ -x "$BIN" ]     || skip "emulator not built at $BIN; run make first"
[ -f "$BIOS" ]    || skip "ideal BIOS not built at $BIOS"
[ -f "$FLOPPY" ]  || skip "DOS floppy not found at $FLOPPY"

work=$(mktemp -d)
emu_pid=""
cleanup() {
    [ -n "$emu_pid" ] && kill "$emu_pid" 2>/dev/null || true
    rm -rf "$work"
}
trap cleanup EXIT

nasm -f bin -o "$work/HLTTEST.COM" "$ASM"

img=$work/hlttest.img
cp "$FLOPPY" "$img"
mcopy -i "$img" -o "$work/HLTTEST.COM" ::HLTTEST.COM
mdel -i "$img" ::AUTOEXEC.BAT >/dev/null 2>&1 || true
printf 'HLTTEST\r\n' > "$work/autoexec.tmp"
mcopy -i "$img" -o "$work/autoexec.tmp" ::AUTOEXEC.BAT

log=$work/out.log
: > "$log"
SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy \
    "$BIN" --bios "$BIOS" --fda "$img" > "$log" 2>&1 &
emu_pid=$!

fail() {
    echo "hltdostest: FAIL ($1)" >&2
    echo "--- emulator output ---" >&2
    tail -n 20 "$log" >&2
    exit 1
}

# Poll for WOKE1, failing immediately if a buggy WOKE2 shows up first.
waited=0
while :; do
    grep -q "WOKE2" "$log" && fail "cli; hlt woke with IF clear"
    grep -q "WOKE1" "$log" && break
    kill -0 "$emu_pid" 2>/dev/null || fail "emulator exited before WOKE1"
    i=0
    while [ "$i" -lt 5 ]; do sleep 0.1; i=$((i + 1)); done
    waited=$((waited + 1))
    [ "$waited" -ge $((CEILING * 2)) ] && fail "no WOKE1 within ${CEILING}s"
done

# WOKE1 is in; watch a short grace window for a buggy WOKE2 before passing.
g=0
while [ "$g" -lt $((GRACE * 2)) ]; do
    grep -q "WOKE2" "$log" && fail "cli; hlt woke with IF clear"
    sleep 0.5
    g=$((g + 1))
done

echo "hltdostest: PASS (sti; hlt woke, cli; hlt stayed halted)"
exit 0
