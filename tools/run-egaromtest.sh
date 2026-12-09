#!/bin/sh
# run-egaromtest.sh - boot the clean-room EGA option ROM under idealpc and check
# it on the 0xE9 channel: the ATI product-ID is present (ROM mapped/detectable),
# the standard text modes set and report through INT 10h (mode 3 and mode 7 read
# back 80 columns), the 8x8 font reached plane 2, the INT 10h text services work
# (teletype two characters, read the cursor, read the cell back), and the
# ATI/VGA extensions AH=1Ah/1Bh report an EGA identity and state block.
#
# Pass condition: "ATIID-OK", "M3=0350", "M7=0750", "FONT-OK", "TTY-OK" and
# "EXT-OK" all appear. The probe exits itself (INT 21h AH=4Ch); a timeout bounds
# the run.
#
# Like the other DOS probes this is guarded: it needs things not in the source
# tree (a built emulator, the built ROM, nasm, mtools, a BIOS, a bootable DOS
# floppy). When any is missing it prints a SKIP line and exits 0 so `make test`
# still passes on a bare checkout.
#
# Usage: sh tools/run-egaromtest.sh <idealpc> <ideal-bios.bin> <floppy> <rom>

set -eu

BIN=${1:?missing idealpc binary path}
BIOS=${2:?missing ideal-bios.bin path}
FLOPPY=${3:?missing DOS floppy image path}
ROM=${4:?missing EGA option ROM path}

ASM=tests/egaromtest.asm
TIMEOUT=${EGA_DOS_TIMEOUT:-30}

skip() {
    echo "egaromdostest: SKIP ($1)"
    exit 0
}

command -v nasm  >/dev/null 2>&1 || skip "nasm not found"
command -v mcopy >/dev/null 2>&1 || skip "mtools not found"
[ -x "$BIN" ]     || skip "emulator not built at $BIN; run make first"
[ -f "$ROM" ]     || skip "EGA ROM not built at $ROM; run make egarom"
[ -f "$BIOS" ]    || skip "ideal BIOS not built at $BIOS"
[ -f "$FLOPPY" ]  || skip "DOS floppy not found at $FLOPPY"

work=$(mktemp -d)
cleanup() { rm -rf "$work"; }
trap cleanup EXIT

nasm -f bin -o "$work/EGAP.COM" "$ASM"

img=$work/egaromtest.img
cp "$FLOPPY" "$img"
mcopy -i "$img" -o "$work/EGAP.COM" ::EGAP.COM
mdel -i "$img" ::AUTOEXEC.BAT >/dev/null 2>&1 || true
printf 'EGAP\r\n' > "$work/autoexec.tmp"
mcopy -i "$img" -o "$work/autoexec.tmp" ::AUTOEXEC.BAT

log=$work/out.log
: > "$log"
SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy \
    timeout "$TIMEOUT" "$BIN" --bios "$BIOS" --ega --ega-rom "$ROM" \
    --fda "$img" > "$log" 2>&1 || true

fail() {
    echo "egaromdostest: FAIL ($1)" >&2
    echo "--- emulator output ---" >&2
    tail -n 20 "$log" >&2
    exit 1
}

grep -q "ATIID-OK" "$log" || fail "ATI product-ID not detected at C000:0031"
grep -q "M3=0350" "$log" || fail "mode 3 did not set/report as 80-column text"
grep -q "M7=0750" "$log" || fail "mode 7 did not set/report as 80-column mono text"
grep -q "FONT-OK" "$log" || fail "8x8 font was not loaded into plane 2"
grep -q "TTY-OK" "$log" || fail "INT 10h teletype/cursor/read services failed"
grep -q "EXT-OK" "$log" || fail "INT 10h AH=1Ah/1Bh extension services failed"
grep -q "CG-OK" "$log" || fail "INT 10h AH=11h character-generator calls failed"
grep -q "CGA-OK" "$log" || fail "CGA-compatible graphics modes 4/6 failed"
grep -q "EGAGFX-OK" "$log" || fail "EGA graphics modes 0Dh/0Eh/0Fh failed"
grep -q "GCHAR-OK" "$log" || fail "planar graphics-mode character output failed"
grep -q "CGCHAR-OK" "$log" || fail "CGA graphics-mode character output failed"
grep -q "EMODE-OK" "$log" || fail "ATI enhanced modes 11h/12h/54h failed"
grep -q "WIDE-OK" "$log" || fail "132-column text modes 23h/37h failed"

# Second boot: strap the enhanced-features gate off (--ega-enhanced off) and
# confirm the card acts as a plain IBM EGA: AH=1Ah/1Bh are withheld and the ATI
# enhanced mode numbers fold to their standard equivalents.
nasm -f bin -o "$work/EGAG.COM" tests/egagatetest.asm

gimg=$work/egagatetest.img
cp "$FLOPPY" "$gimg"
mcopy -i "$gimg" -o "$work/EGAG.COM" ::EGAG.COM
mdel -i "$gimg" ::AUTOEXEC.BAT >/dev/null 2>&1 || true
printf 'EGAG\r\n' > "$work/autoexec.tmp"
mcopy -i "$gimg" -o "$work/autoexec.tmp" ::AUTOEXEC.BAT

glog=$work/gate.log
: > "$glog"
SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy \
    timeout "$TIMEOUT" "$BIN" --bios "$BIOS" --ega --ega-rom "$ROM" \
    --ega-enhanced off --fda "$gimg" > "$glog" 2>&1 || true

if ! grep -q "GATE-OK" "$glog"; then
    echo "egaromdostest: FAIL (enhanced-features gate did not withhold AH=1Ah/1Bh or fold enhanced modes)" >&2
    echo "--- emulator output ---" >&2
    tail -n 20 "$glog" >&2
    exit 1
fi

echo "egaromdostest: PASS (ROM; modes; font; text; ext; char-gen; cga-gfx; ega-gfx; gchar; cga-char; enhanced; 132col; gate)"
exit 0
