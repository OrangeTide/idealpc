/* cmos.c - MC146818 CMOS RAM and real-time clock */
#include "cmos.h"
#include "idealpc.h"
#include <stdio.h>
#include <string.h>
#include <time.h>

/* RTC and status registers (low addresses of the CMOS space) */
#define RTC_SECONDS     0x00
#define RTC_MINUTES     0x02
#define RTC_HOURS       0x04
#define RTC_DAY_WEEK    0x06
#define RTC_DAY_MONTH   0x07
#define RTC_MONTH       0x08
#define RTC_YEAR        0x09
#define RTC_STATUS_A    0x0A
#define RTC_STATUS_B    0x0B
#define RTC_STATUS_C    0x0C
#define RTC_STATUS_D    0x0D

/* configuration bytes */
#define CMOS_DIAG       0x0E    /* POST diagnostic status */
#define CMOS_SHUTDOWN   0x0F    /* shutdown status, read on the 286 reset path */
#define CMOS_FLOPPY     0x10    /* floppy drive types */
#define CMOS_CFGSIG     0x11    /* config-valid signature (top two bits = 01) */
#define CMOS_HDTYPE     0x12    /* fixed disk types: hi nibble C:, lo nibble D: */
#define CMOS_HD0_EXT    0x19    /* drive 0 extended type (when 0x12 nibble = Fh) */
#define CMOS_HD1_EXT    0x1A    /* drive 1 extended type */
#define CMOS_HD0_PARM   0x1B    /* drive 0 user-defined parameter table */
#define CMOS_HD1_PARM   0x24    /* drive 1 user-defined parameter table */
#define CMOS_EQUIP      0x14    /* equipment byte */
#define CMOS_BASE_LO    0x15    /* base memory in KB */
#define CMOS_BASE_HI    0x16
#define CMOS_EXT_LO     0x17    /* extended memory in KB (SETUP-configured) */
#define CMOS_EXT_HI     0x18
#define CMOS_CSUM_HI    0x2E
#define CMOS_CSUM_LO    0x2F
#define CMOS_EXT2_LO    0x30    /* extended memory in KB (POST-sized copy) */
#define CMOS_EXT2_HI    0x31

/* register B interrupt-enable bits */
#define RTCB_UIE        0x10    /* update-ended interrupt enable */
#define RTCB_AIE        0x20    /* alarm interrupt enable */
#define RTCB_PIE        0x40    /* periodic interrupt enable */

/* register C flag bits */
#define RTCC_UF         0x10    /* update ended */
#define RTCC_AF         0x20    /* alarm matched */
#define RTCC_PF         0x40    /* periodic */
#define RTCC_IRQF       0x80    /* any enabled flag set (drives IRQ8) */

/*
 * Periodic-interrupt frequency for each register-A rate-select value (RS3-RS0),
 * with the 32.768 kHz time base the AT uses (divider bits = 010). Rate 0 turns
 * the periodic output off; 1 and 2 are the two out-of-sequence slow rates, and
 * 3..15 follow 32768 >> (RS - 1). The AT BIOS default is rate 6 (1024 Hz).
 */
static const int rtc_rate_hz[16] = {
    0, 256, 128, 8192, 4096, 2048, 1024, 512,
    256, 128, 64, 32, 16, 8, 4, 2,
};

static uint8_t to_bcd(int v)
{
    return (uint8_t)(((v / 10) << 4) | (v % 10));
}

/* Checksum of the configuration area (10h-2Dh), stored at 2Eh/2Fh. */
static void cmos_checksum(cmos_t *c)
{
    uint16_t sum = 0;
    for (int i = 0x10; i <= 0x2D; i++)
        sum += c->ram[i];
    c->ram[CMOS_CSUM_HI] = sum >> 8;
    c->ram[CMOS_CSUM_LO] = sum & 0xFF;
}

static void cmos_set_time(cmos_t *c)
{
    time_t t = time(NULL);
    struct tm tmv;
    gmtime_r(&t, &tmv);

    c->ram[RTC_SECONDS] = to_bcd(tmv.tm_sec);
    c->ram[RTC_MINUTES] = to_bcd(tmv.tm_min);
    c->ram[RTC_HOURS] = to_bcd(tmv.tm_hour);
    c->ram[RTC_DAY_WEEK] = to_bcd(tmv.tm_wday + 1);
    c->ram[RTC_DAY_MONTH] = to_bcd(tmv.tm_mday);
    c->ram[RTC_MONTH] = to_bcd(tmv.tm_mon + 1);
    c->ram[RTC_YEAR] = to_bcd(tmv.tm_year % 100);
}

/* Alarm registers (01h/03h/05h): a value with both top bits set is a don't-care
 * that matches any seconds/minutes/hours. Compare against the current time. */
static bool cmos_alarm_matches(cmos_t *c)
{
    static const int pair[3][2] = {
        { RTC_SECONDS, 0x01 }, { RTC_MINUTES, 0x03 }, { RTC_HOURS, 0x05 },
    };
    cmos_set_time(c);                   /* refresh the time registers first */
    for (int i = 0; i < 3; i++) {
        uint8_t alarm = c->ram[pair[i][1]];
        if ((alarm & 0xC0) == 0xC0)
            continue;                   /* don't care */
        if (c->ram[pair[i][0]] != alarm)
            return false;
    }
    return true;
}

void cmos_tick(cmos_t *c, idealpc_t *pc, uint64_t cpu_cycles)
{
    uint64_t elapsed = cpu_cycles - c->rtc_last_cycle;
    c->rtc_last_cycle = cpu_cycles;
    if (elapsed == 0)
        return;

    int clock_hz = pc->turbo ? IDEALPC_CLOCK_HZ_TURBO : IDEALPC_CLOCK_HZ;
    uint8_t regb = c->ram[RTC_STATUS_B];
    uint8_t newflags = 0;

    /* periodic interrupt: the register-A rate picks a frequency; accumulate
     * CPU cycles and raise the periodic flag once per period. The divider runs
     * regardless of the enable, so the flag sets whether or not PIE is on. */
    int hz = rtc_rate_hz[c->ram[RTC_STATUS_A] & 0x0F];
    if (hz > 0) {
        c->rtc_pf_accum += elapsed * (uint64_t)hz;
        if (c->rtc_pf_accum >= (uint64_t)clock_hz) {
            c->rtc_pf_accum %= (uint64_t)clock_hz;
            newflags |= RTCC_PF;
        }
    } else {
        c->rtc_pf_accum = 0;
    }

    /* update-ended and alarm, evaluated once per emulated second */
    c->rtc_sec_accum += elapsed;
    while (c->rtc_sec_accum >= (uint64_t)clock_hz) {
        c->rtc_sec_accum -= (uint64_t)clock_hz;
        newflags |= RTCC_UF;
        if (cmos_alarm_matches(c))
            newflags |= RTCC_AF;
    }

    if (!newflags)
        return;
    c->ram[RTC_STATUS_C] |= newflags;

    /* raise IRQ8 on the edge of a newly set flag whose interrupt is enabled, so
     * the line pulses once per event rather than re-asserting every tick */
    if (newflags & regb & (RTCC_UF | RTCC_AF | RTCC_PF)) {
        c->ram[RTC_STATUS_C] |= RTCC_IRQF;
        pic_raise(pc, 8);
    }
}

static uint8_t cmos_read(idealpc_t *pc, uint16_t port)
{
    cmos_t *c = &pc->cmos;
    if (port == 0x70)
        return 0xFF;                /* index register is write-only */

    uint8_t idx = c->index;
    if (idx == RTC_STATUS_A) {
        /*
         * Cycle the update-in-progress bit. A real RTC raises UIP briefly
         * before each one-second update and clears it afterward, and POST
         * waits to see it go high and then low to confirm the clock runs.
         * Drive it from a phase counter: high for a short span of reads,
         * low for the rest, so a tight polling loop always catches a cycle.
         */
        uint8_t uip = ((c->uip_phase++ & 0x3F) < 4) ? 0x80 : 0x00;
        return (c->ram[idx] & 0x7F) | uip;
    }
    if (idx == RTC_STATUS_C) {
        /* Reading register C returns the interrupt flags and clears them, which
         * deasserts IRQ8. This is how the INT 70h handler acknowledges the RTC. */
        uint8_t v = c->ram[RTC_STATUS_C];
        c->ram[RTC_STATUS_C] = 0;
        pic_lower(pc, 8);
        return v;
    }
    /* Clock registers reflect the host time, so the RTC actually advances. */
    if (idx <= RTC_YEAR && !(c->ram[RTC_STATUS_B] & 0x80))
        cmos_set_time(c);
    return c->ram[idx];
}

static void cmos_write(idealpc_t *pc, uint16_t port, uint8_t val)
{
    cmos_t *c = &pc->cmos;
    if (port == 0x70) {
        c->index = val & 0x7F;
        c->nmi_disabled = (val & 0x80) != 0;
        return;
    }

    /* port 71h: status C and D are read-only; everything else is writable */
    if (c->index == RTC_STATUS_C || c->index == RTC_STATUS_D)
        return;
    /* a rate change restarts the periodic divider */
    if (c->index == RTC_STATUS_A &&
        (val & 0x0F) != (c->ram[RTC_STATUS_A] & 0x0F))
        c->rtc_pf_accum = 0;
    c->ram[c->index] = val;
}

/*
 * Standard AT fixed-disk type table, indexed by CMOS type number. Only the
 * entries idealpc's image geometries can produce are filled in; a geometry
 * that matches one of these is named by its type number in CMOS 12h, which
 * every AT BIOS already knows how to translate. Anything else uses the
 * user-defined type-47 path below.
 */
static int cmos_match_hd_type(int cyl, int heads, int spt)
{
    static const struct { int type, c, h, s; } table[] = {
        { 1, 306, 4, 17 },
        { 2, 615, 4, 17 },
        { 3, 615, 6, 17 },
        { 4, 940, 8, 17 },
        { 5, 940, 6, 17 },
        { 16, 612, 4, 17 },
    };
    for (size_t i = 0; i < sizeof(table) / sizeof(table[0]); i++) {
        if (table[i].c == cyl && table[i].h == heads && table[i].s == spt)
            return table[i].type;
    }
    return -1;
}

/*
 * Record a fixed disk in CMOS so POST detects it and the INT 13h BIOS can
 * read its geometry. drive 0 is C:, drive 1 is D:. A geometry that matches a
 * standard type is stored as that type number; any other geometry uses the
 * user-defined type 47/48 area, where the BIOS reads the parameters directly.
 */
void cmos_set_hdd(cmos_t *c, int drive, int cyl, int heads, int spt)
{
    int type = cmos_match_hd_type(cyl, heads, spt);
    int shift = (drive == 0) ? 4 : 0;

    if (type > 0 && type < 15) {
        c->ram[CMOS_HDTYPE] =
            (c->ram[CMOS_HDTYPE] & ~(0x0F << shift)) | (type << shift);
    } else {
        /* type 15 in the nibble means "see the extended type byte" */
        c->ram[CMOS_HDTYPE] |= (0x0F << shift);
        int ext = (drive == 0) ? CMOS_HD0_EXT : CMOS_HD1_EXT;
        int p = (drive == 0) ? CMOS_HD0_PARM : CMOS_HD1_PARM;
        c->ram[ext] = (drive == 0) ? 47 : 48;
        c->ram[p + 0] = cyl & 0xFF;         /* cylinders */
        c->ram[p + 1] = (cyl >> 8) & 0xFF;
        c->ram[p + 2] = heads;              /* heads */
        c->ram[p + 3] = 0xFF;               /* write precomp: none */
        c->ram[p + 4] = 0xFF;
        c->ram[p + 5] = (heads > 8) ? 0xC8 : 0x00;  /* control byte */
        c->ram[p + 6] = cyl & 0xFF;         /* landing zone */
        c->ram[p + 7] = (cyl >> 8) & 0xFF;
        c->ram[p + 8] = spt;                /* sectors per track */
    }

    cmos_checksum(c);
}

/*
 * Configure the installed floppy drives to match what is actually inserted.
 * With no floppy present the drive-type byte is cleared, so POST does not try
 * (and fail) to boot an empty A: and instead falls through to the hard disk.
 *
 * The equipment byte's bit 0 differs by BIOS (see cmos_detect_equip). On the
 * default convention bit 0 means "floppy drive installed", so it tracks the
 * floppy count. On the AMI convention bit 0 must stay set for POST to accept
 * the configuration, so only the drive-count bits change and bit 0 is left as
 * cmos_init seeded it. Called after images are attached.
 */
void cmos_set_floppy(cmos_t *c, bool drive_a, bool drive_b)
{
    uint8_t types = 0;
    if (drive_a)
        types |= 0x40;          /* drive 0: 1.44 MB 3.5" (type 4) */
    if (drive_b)
        types |= 0x04;          /* drive 1: 1.44 MB 3.5" */
    c->ram[CMOS_FLOPPY] = types;

    int n = (drive_a ? 1 : 0) + (drive_b ? 1 : 0);
    uint8_t eq = c->ram[CMOS_EQUIP] & ~0xC0;    /* clear the drive-count bits */
    if (!c->ami_equip)                          /* bit 0 = floppy installed */
        eq = (eq & ~0x01) | (n > 0 ? 0x01 : 0x00);
    if (n > 0)
        eq |= ((n - 1) & 3) << 6;
    c->ram[CMOS_EQUIP] = eq;

    cmos_checksum(c);
}

void cmos_set_video(cmos_t *c, bool color)
{
    /* Equipment-byte bits 5:4 hold the display type: 10 = 80x25 colour,
     * 11 = 80x25 monochrome. INT 10h and POST read this to pick the adapter. */
    uint8_t eq = c->ram[CMOS_EQUIP] & ~0x30;
    eq |= color ? 0x20 : 0x30;
    c->ram[CMOS_EQUIP] = eq;
    cmos_checksum(c);
}

void cmos_set_video_ega(cmos_t *c)
{
    /* EGA and VGA carry their own BIOS, so the equipment-byte display bits are
     * 00: the system BIOS defers the display type to the adapter's option ROM. */
    c->ram[CMOS_EQUIP] &= ~0x30;
    cmos_checksum(c);
}

void cmos_set_ext_mem(cmos_t *c, int ext_kb)
{
    /*
     * A 286 addresses 16 MB, so at most 15 MB (15360 KB) sits above the first
     * megabyte. Clamp to that; the CMOS fields are 16-bit KB counts either way.
     */
    if (ext_kb < 0)
        ext_kb = 0;
    if (ext_kb > 15360)
        ext_kb = 15360;

    c->ram[CMOS_EXT_LO] = ext_kb & 0xFF;
    c->ram[CMOS_EXT_HI] = (ext_kb >> 8) & 0xFF;
    c->ram[CMOS_EXT2_LO] = ext_kb & 0xFF;
    c->ram[CMOS_EXT2_HI] = (ext_kb >> 8) & 0xFF;

    /* 17h/18h are inside the checksum range; 30h/31h are not, but recompute
     * once to keep 17h/18h covered. */
    cmos_checksum(c);
}

void cmos_init(cmos_t *c, idealpc_t *pc)
{
    memset(c, 0, sizeof(*c));

    cmos_set_time(c);
    c->ram[RTC_STATUS_A] = 0x26;    /* oscillator on, ~1 KHz rate */
    c->ram[RTC_STATUS_B] = 0x02;    /* 24-hour mode, BCD */
    c->ram[RTC_STATUS_C] = 0x00;
    c->ram[RTC_STATUS_D] = 0x80;    /* valid RAM and time (battery good) */

    c->ram[CMOS_DIAG] = 0x00;       /* no POST errors recorded */
    c->ram[CMOS_SHUTDOWN] = 0x00;   /* normal power-on */
    c->ram[CMOS_FLOPPY] = 0x40;     /* drive A = 1.44 MB 3.5", drive B = none */
    /*
     * The Quadtel BIOS treats the CMOS as uninitialized (and reports a bad
     * checksum, forcing SETUP) unless this signature byte has bits 7:6 = 01.
     * SETUP would write it; seed it so a cold boot sees valid configuration.
     * It is inside the checksum range, so the stored checksum stays correct.
     */
    c->ram[CMOS_CFGSIG] = 0x40;
    /* equipment: floppy present, 80x25 mono display, one floppy drive */
    c->ram[CMOS_EQUIP] = 0x31;
    c->ram[CMOS_BASE_LO] = 640 & 0xFF;
    c->ram[CMOS_BASE_HI] = 640 >> 8;
    c->ram[CMOS_EXT_LO] = 0;        /* no extended memory for now */
    c->ram[CMOS_EXT_HI] = 0;

    cmos_checksum(c);

    bus_register_io(&pc->bus, 0x70, 2, cmos_read, cmos_write);
}

/*
 * Choose the equipment-byte convention from the BIOS in ROM. The AMI 5170 BIOS
 * treats a cleared equipment-byte bit 0 as a configuration error and stops POST
 * for SETUP ("CMOS system options not set"), so it needs the bit kept set. The
 * Quadtel BIOS instead reads bit 0 as "floppy drive installed" and loops on a
 * diskette error when it is set with no disk. The safe default is the floppy
 * meaning (clear it when diskless); switch to keeping it set only for a BIOS
 * known to want that, identified by its signature in the ROM.
 */
void cmos_detect_equip(cmos_t *c, const uint8_t *rom, size_t rom_size)
{
    static const char sig[] = "American Megatrends";
    size_t len = sizeof(sig) - 1;

    c->ami_equip = false;
    if (!rom || rom_size < len)
        return;
    for (size_t i = 0; i + len <= rom_size; i++) {
        if (memcmp(rom + i, sig, len) == 0) {
            c->ami_equip = true;
            return;
        }
    }
}

void cmos_attach_backing(cmos_t *c, const char *path)
{
    c->backing = path;

    FILE *f = fopen(path, "rb");
    if (!f)
        return;                 /* no file yet: created on flush at shutdown */

    uint8_t buf[CMOS_SIZE];
    size_t n = fread(buf, 1, sizeof(buf), f);
    fclose(f);
    if (n != CMOS_SIZE) {
        fprintf(stderr, "idealpc: ignoring CMOS file %s (%zu bytes, want %d)\n",
            path, n, CMOS_SIZE);
        return;
    }

    memcpy(c->ram, buf, CMOS_SIZE);
    /*
     * The clock registers are refreshed from host time on read, so the saved
     * values there do not matter. Force the invariants a running oscillator
     * must present even if the file was written by an odd BIOS: the clock is
     * enabled and the battery and saved RAM read as valid.
     */
    c->ram[RTC_STATUS_A] = (c->ram[RTC_STATUS_A] & 0x7F) | 0x20;
    c->ram[RTC_STATUS_D] |= 0x80;
}

void cmos_flush(cmos_t *c)
{
    if (!c->backing)
        return;

    FILE *f = fopen(c->backing, "wb");
    if (!f) {
        fprintf(stderr, "idealpc: cannot write CMOS file %s\n", c->backing);
        return;
    }
    if (fwrite(c->ram, 1, CMOS_SIZE, f) != CMOS_SIZE)
        fprintf(stderr, "idealpc: short write on CMOS file %s\n", c->backing);
    fclose(f);
}
