# Hard disk boot blobs

Boot code used by `tools/mkhdd.sh` to assemble a bootable 20 MB demo hard
disk image (`disks/demohdd.img`).

- `mbr.bin` - the first 440 bytes of a master boot record: the boot code
  that loads and runs the active partition's boot sector. The partition
  table and signature are not included; `mkhdd.sh` writes the table with
  `mpartition` and overlays only this boot code.
- `vbr.bin` - a FAT16 volume boot record (partition boot sector) that loads
  the FreeDOS kernel. `mformat -B` installs it and rewrites the BPB for the
  freshly formatted partition.

Both blobs come from FreeDOS, the same distribution whose `KERNEL.SYS` and
`COMMAND.COM` already ship inside `disks/demodisk.img`. FreeDOS is licensed
under the GNU GPL. These boot sectors keep that license. They are bundled
data, separate from idealpc's own sources.
