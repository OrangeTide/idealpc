/* cmos.h - MC146818 CMOS RAM and real-time clock, ports 70h/71h
 *
 * The AT keeps its configuration and a battery-backed clock in an MC146818.
 * POST reads the clock, the valid-RAM flag, and the configuration bytes, and
 * refuses to boot if they are missing or the checksum is wrong. This models
 * enough of it to satisfy POST: a readable clock, the status registers, and a
 * default configuration with a correct checksum.
 */
#ifndef CMOS_H
#define CMOS_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

struct idealpc;

#define CMOS_SIZE 128

typedef struct cmos {
    uint8_t ram[CMOS_SIZE];
    uint8_t index;          /* selected register (low 7 bits of port 70h) */
    bool nmi_disabled;      /* port 70h bit 7 */
    uint32_t uip_phase;     /* advances per status-A read to cycle the UIP bit */
    const char *backing;    /* file the configuration is saved to, or NULL */
    bool ami_equip;         /* equipment byte bit 0 stays set (AMI convention) */

    /* RTC interrupt timing (IRQ8), advanced by cmos_tick from CPU cycles */
    uint64_t rtc_last_cycle;    /* cycle count at the previous tick */
    uint64_t rtc_pf_accum;      /* fractional periodic-interrupt accumulator */
    uint64_t rtc_sec_accum;     /* cycles toward the next one-second update */
} cmos_t;

void cmos_init(cmos_t *c, struct idealpc *pc);

/*
 * Advance the real-time clock's interrupt sources to the given CPU cycle count
 * and raise IRQ8 when an enabled source fires. The MC146818 has three: the
 * periodic interrupt (register A rate, register B bit 6), the alarm (register B
 * bit 5), and the update-ended interrupt (register B bit 4). A stock AT BIOS
 * uses the periodic interrupt for its INT 15h AH=83h/86h event-waits, so this
 * must run for those to complete. Called from the machine loop beside pit_tick.
 */
void cmos_tick(cmos_t *c, struct idealpc *pc, uint64_t cpu_cycles);

/*
 * Back the CMOS configuration with a file. If the file exists and is the right
 * size, its contents replace the seeded defaults, so settings POST or SETUP
 * wrote on an earlier run (and the clean checksum that stops the BIOS asking
 * for SETUP) survive. The volatile clock still tracks host time. The file is
 * written out by cmos_flush at shutdown. Call after cmos_init and before the
 * hard disk and floppy geometry are recorded, so those always reflect the
 * images actually attached.
 */
void cmos_attach_backing(cmos_t *c, const char *path);

/* Write the CMOS contents to the backing file, if one is attached. */
void cmos_flush(cmos_t *c);

/* Record a fixed disk's geometry in CMOS: drive 0 is C:, drive 1 is D:. */
void cmos_set_hdd(cmos_t *c, int drive, int cyl, int heads, int spt);

/* Configure installed floppy drives to match inserted images (A:, B:). */
void cmos_set_floppy(cmos_t *c, bool drive_a, bool drive_b);

/* Set the equipment-byte display type: colour selects 80x25 colour (CGA),
 * otherwise 80x25 monochrome (MDA/Hercules). Recomputes the CMOS checksum. */
void cmos_set_video(cmos_t *c, bool color);
void cmos_set_video_ega(cmos_t *c);

/*
 * Record how much extended memory (above the first 1 MB) is installed, in KB.
 * POST sizes memory, compares it against the configured value, and the INT 15h
 * AH=88h service reports it, so the value must match the RAM the bus actually
 * backs or POST flags a size mismatch. Written to both the SETUP-configured
 * bytes (17h/18h) and the POST-sized copy (30h/31h). Recomputes the checksum.
 */
void cmos_set_ext_mem(cmos_t *c, int ext_kb);

/*
 * Pick the equipment-byte convention from the loaded BIOS. The equipment byte's
 * bit 0 is read differently by different ATs, so cmos_set_floppy needs to know
 * which BIOS is running. Call once after the BIOS ROM is loaded.
 */
void cmos_detect_equip(cmos_t *c, const uint8_t *rom, size_t rom_size);

#endif /* CMOS_H */
