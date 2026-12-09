#!/bin/sh
# mkhdd.sh : build a bootable 20 MB FreeDOS hard disk image for idealpc.
#
# Produces a flat sector image with a single active FAT16 partition that
# boots to C:\>. The DOS system files (KERNEL.SYS, COMMAND.COM, HOSTFS.COM)
# are taken from the demo floppy; the master boot record and volume boot
# record come from tools/hdd/. No emulator and no interactive step are
# needed: mtools partitions, formats, and populates the image on the host.
#
# Usage: mkhdd.sh <output.img> [source-floppy.img]

set -eu

OUT=${1:?usage: mkhdd.sh <output.img> [source-floppy.img]}
SRC=${2:-disks/demodisk.img}
HDD=tools/hdd

# Geometry: 615 x 4 x 17 = 41820 sectors, the 20 MB CMOS type 2 drive idealpc
# writes to CMOS for an image this size. The partition starts one track in.
CYL=615
HEADS=4
SPT=17
BYTES=21411840
PART_LBA=17

for t in truncate mpartition mformat mcopy dd; do
    command -v "$t" >/dev/null 2>&1 || { echo "mkhdd: need '$t' (install mtools)" >&2; exit 1; }
done
[ -f "$SRC" ] || { echo "mkhdd: no source floppy: $SRC" >&2; exit 1; }
[ -f "$HDD/mbr.bin" ] && [ -f "$HDD/vbr.bin" ] || \
    { echo "mkhdd: missing boot blobs in $HDD" >&2; exit 1; }

export MTOOLS_SKIP_CHECK=1

WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT
CONF=$WORK/mtools.conf

# Pull the DOS system files out of the demo floppy.
mcopy -i "$SRC" ::KERNEL.SYS ::COMMAND.COM ::HOSTFS.COM "$WORK/"

# Config and startup files that look to C: instead of the floppy's A:.
printf 'LASTDRIVE=Z\r\nINSTALL=C:\\HOSTFS.COM\r\nSHELL=C:\\COMMAND.COM /P\r\n' \
    > "$WORK/FDCONFIG.SYS"
printf '@ECHO OFF\r\nPATH C:\\\r\nSET DIRCMD=/O:GNE\r\nVER\r\n' \
    > "$WORK/AUTOEXEC.BAT"

# Fresh image: blank it, partition it, install the MBR boot code.
truncate -s "$BYTES" "$OUT"
printf 'drive z: file="%s" partition=1 cylinders=%d heads=%d sectors=%d mformat_only\n' \
    "$OUT" "$CYL" "$HEADS" "$SPT" > "$CONF"
# The -I step wipes the table and warns that no partition is active yet; that
# is expected here and -c -a creates the active partition next.
MTOOLSRC=$CONF mpartition -I z: 2>/dev/null
MTOOLSRC=$CONF mpartition -c -a z:
# mpartition writes the table; overlay only the 440-byte boot code so the
# table and signature it just wrote survive.
dd if="$HDD/mbr.bin" of="$OUT" bs=1 count=440 conv=notrunc status=none

# FAT16 filesystem with the FreeDOS volume boot record.
MTOOLSRC=$CONF mformat -c 4 -B "$HDD/vbr.bin" -v DEMOHDD z:
# mformat clears the hidden-sector count; the partition begins at PART_LBA,
# so the boot sector needs it to find the filesystem. Patch the little-endian
# BPB field at offset 0x1C of the volume boot record. Octal \NNN escapes are
# portable to a POSIX printf (unlike \xHH).
printf "\\$(printf '%03o' $((PART_LBA & 255)))\\$(printf '%03o' $((PART_LBA >> 8 & 255)))\\$(printf '%03o' $((PART_LBA >> 16 & 255)))\\$(printf '%03o' $((PART_LBA >> 24 & 255)))" | \
    dd of="$OUT" bs=1 seek=$((PART_LBA * 512 + 28)) conv=notrunc status=none

# Populate the drive.
MTOOLSRC=$CONF mcopy "$WORK/KERNEL.SYS" "$WORK/COMMAND.COM" "$WORK/HOSTFS.COM" \
    "$WORK/FDCONFIG.SYS" "$WORK/AUTOEXEC.BAT" z:

echo "mkhdd: wrote $OUT (bootable 20 MB FreeDOS C:)"
