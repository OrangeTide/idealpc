# Ideal286 PC emulator

This project emulates a 286 AT clone. It attempts to be compatible with the IBM
5170 PC/AT Type 3 motherboard and typical bare bones expansion cards of the era.

## Architecture - IBM 5170 PC/AT

* [Motherboard Versions](https://www.minuszerodegrees.net/5170/motherboard/5170_motherboard_revisions.htm)

## BIOS

This project needs and IBM 5170 compatible BIOS.
The Quadtel BIOS is nice.

## Graphics

Display output is drawn with SDL3. The end goal is to emulate an
[ATI EGA Wonder 800](https://www.dosdays.co.uk/topics/Manufacturers/ati/ati_ega_wonder_800.php),
not just a Hercules card. The Wonder 800 is a superset that also speaks CGA,
MDA, and Hercules, so the plan is to reach it incrementally.

The first compatible display is the Hercules Graphics Card (HGC): monochrome
720x348 graphics and 80x25 text. It is a small, self-contained starting point
on the way to the EGA Wonder 800. See [ROADMAP.md](ROADMAP.md) for the plan.

## References

* [minuszerodegrees.net](https://www.minuszerodegrees.net/bios/bios.htm)
* [Knapp IC 286 PC/AT Rev1](https://knaapic.nl/atx-286-at-rev1/)
* [Knaap IC 286 PC/AT Rev3e](https://knaapic.nl/atx-80286-pc-at-mainboard-rev3e/) and [github project](https://github.com/rodneyknaap/ATX-286AT-V3E-mainboard)
* [Knaap IC 286 PC/AT Rev4](https://knaapic.nl/atx-286-at-rev4/)
* [PicoGUS](https://github.com/polpo/picogus)
