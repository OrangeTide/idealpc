/* fdctest.c - unit checks for floppy geometry detection and override */

/*
 * The flat floppy image is a plain C/H/S sector dump, so the controller infers
 * geometry from the image size. These checks confirm that every IBM standard
 * format and every extended FDFORMAT / DMF layout resolves to the right
 * cylinders, heads, and sectors per track, that a best-effort factorisation
 * handles an off-table size, and that fdc_set_geometry overrides the result.
 *
 * fdc_load_image_mem and fdc_set_geometry touch only the fdc_t, so the stubs
 * below satisfy the controller's other references to the PIC, DMA, and bus.
 */
#include "idealpc.h"
#include "fdc.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

static int failures;

static void check(int cond, const char *msg)
{
    printf("%s: %s\n", cond ? "ok" : "FAIL", msg);
    if (!cond)
        failures++;
}

/* stubs: the controller links against the PIC, DMA, and bus */
void pic_raise_irq(pic_t *pic, int irq) { (void)pic; (void)irq; }
void pic_lower_irq(pic_t *pic, int irq) { (void)pic; (void)irq; }

/* a mock DMA channel backed by a byte array, enough to feed FORMAT TRACK its
 * C/H/R/N records; the terminal-count flag trips once the array is drained */
static uint8_t g_dma_mem[4096];
static int g_dma_len;           /* bytes the channel is programmed to move */
static int g_dma_pos;           /* bytes moved so far */

int dma_transfer(dma_t *dma, idealpc_t *pc, int channel,
    uint8_t *buf, int count, bool to_memory, bool *reached_tc)
{
    (void)dma; (void)pc; (void)channel;
    if (g_dma_len == 0) {               /* channel masked / not programmed */
        if (reached_tc)
            *reached_tc = false;
        return 0;
    }
    int moved = 0;
    while (moved < count && g_dma_pos < g_dma_len) {
        if (to_memory)
            g_dma_mem[g_dma_pos] = buf[moved];
        else
            buf[moved] = g_dma_mem[g_dma_pos];
        g_dma_pos++;
        moved++;
    }
    if (reached_tc)
        *reached_tc = (g_dma_pos >= g_dma_len);
    return moved;
}

/* the FDC registers one read and one write handler over the bus; capture them
 * so the command path can be driven the way the guest would */
static io_read_fn g_fdc_read;
static io_write_fn g_fdc_write;

void bus_register_io(bus_t *bus, uint16_t base, uint16_t count,
    io_read_fn read, io_write_fn write)
{
    (void)bus; (void)count;
    if (base == 0x3F0) {                /* the command/data port block */
        g_fdc_read = read;
        g_fdc_write = write;
    }
}

static fdc_t fdc;

/* load a zero-filled image of the given size and report the inferred geometry */
static void geom_of(long size, int *c, int *h, int *s)
{
    uint8_t *buf = calloc(1, size);
    if (!buf) {
        fprintf(stderr, "out of memory for %ld bytes\n", size);
        exit(2);
    }
    fdc_load_image_mem(&fdc, 0, buf, size);
    free(buf);
    *c = fdc.drive[0].cylinders;
    *h = fdc.drive[0].heads;
    *s = fdc.drive[0].sectors;
}

static void check_geom(long size, int ec, int eh, int es, const char *name)
{
    int c, h, s;
    geom_of(size, &c, &h, &s);
    char msg[128];
    snprintf(msg, sizeof(msg), "%s (%ld bytes) is %d/%d/%d", name, size,
        ec, eh, es);
    check(c == ec && h == eh && s == es, msg);
}

int main(void)
{
    /* IBM standard formats */
    check_geom(163840,  40, 1,  8, "160K");
    check_geom(184320,  40, 1,  9, "180K");
    check_geom(327680,  40, 2,  8, "320K");
    check_geom(368640,  40, 2,  9, "360K");
    check_geom(737280,  80, 2,  9, "720K");
    check_geom(1228800, 80, 2, 15, "1.2M");
    check_geom(1474560, 80, 2, 18, "1.44M");
    check_geom(2949120, 80, 2, 36, "2.88M");

    /* extended FDFORMAT formats */
    check_geom(204800,  40, 1, 10, "200K");
    check_geom(209920,  41, 1, 10, "205K");
    check_geom(409600,  40, 2, 10, "400K");
    check_geom(419840,  41, 2, 10, "410K");
    check_geom(819200,  80, 2, 10, "800K");
    check_geom(839680,  82, 2, 10, "820K");
    check_geom(1511424, 82, 2, 18, "1.48M");
    check_geom(1638400, 80, 2, 20, "1.6M");
    check_geom(1679360, 82, 2, 20, "1.64M");

    /* DMF */
    check_geom(1720320, 80, 2, 21, "1.68M DMF");
    check_geom(1763328, 82, 2, 21, "1.72M DMF");

    /* off-table size: best-effort factorisation (77 * 2 * 18 * 512) */
    check_geom(1419264, 77, 2, 18, "off-table 77/2/18");

    /* named-format lookup */
    {
        int c, h, s;
        check(fdc_format_geometry("dmf", &c, &h, &s) == 0 &&
            c == 80 && h == 2 && s == 21, "name 'dmf' is 80/2/21");
        check(fdc_format_geometry("DMF", &c, &h, &s) == 0 &&
            c == 80 && h == 2 && s == 21, "name lookup ignores case");
        check(fdc_format_geometry("360k", &c, &h, &s) == 0 &&
            c == 40 && h == 2 && s == 9, "name '360k' is 40/2/9");
        check(fdc_format_geometry("1.44m", &c, &h, &s) == 0 &&
            c == 80 && h == 2 && s == 18, "name '1.44m' is 80/2/18");
        check(fdc_format_geometry("1.72m", &c, &h, &s) == 0 &&
            c == 82 && h == 2 && s == 21, "name '1.72m' is 82/2/21");
        check(fdc_format_geometry("bogus", &c, &h, &s) != 0,
            "unknown name is rejected");
    }

    /* explicit override replaces the inferred value */
    {
        uint8_t *buf = calloc(1, 1474560);
        fdc_load_image_mem(&fdc, 0, buf, 1474560);
        free(buf);
        check(fdc_set_geometry(&fdc, 0, 80, 2, 21) == 0,
            "fdc_set_geometry accepts 80/2/21");
        check(fdc.drive[0].cylinders == 80 && fdc.drive[0].heads == 2 &&
            fdc.drive[0].sectors == 21, "override takes effect");
        check(fdc_set_geometry(&fdc, 0, 80, 3, 18) != 0,
            "fdc_set_geometry rejects 3 heads");
        check(fdc_set_geometry(&fdc, 5, 80, 2, 18) != 0,
            "fdc_set_geometry rejects a bad drive");
    }

    /* FORMAT TRACK consumes the C/H/R/N records from DMA, places each sector by
     * its own ID (so interleaved order still lands every sector), and fills the
     * data field with the command's filler byte */
    {
        idealpc_t pc;
        memset(&pc, 0, sizeof(pc));
        fdc_init(&pc.fdc, &pc);         /* captures the I/O handlers */

        uint8_t *src = calloc(1, 368640);   /* a blank 360K image: 40/2/9 */
        fdc_load_image_mem(&pc.fdc, 0, src, 368640);
        free(src);
        pc.fdc.dma_mode = true;

        /* nine ID records for cylinder 0, head 0, sectors in interleaved order */
        int order[9] = { 1, 3, 5, 7, 9, 2, 4, 6, 8 };
        for (int i = 0; i < 9; i++) {
            g_dma_mem[i * 4 + 0] = 0;           /* C */
            g_dma_mem[i * 4 + 1] = 0;           /* H */
            g_dma_mem[i * 4 + 2] = order[i];    /* R */
            g_dma_mem[i * 4 + 3] = 2;           /* N = 512 bytes */
        }
        g_dma_len = 9 * 4;
        g_dma_pos = 0;

        /* FORMAT TRACK: cmd, HDS=drv0/head0, N=2, SC=9, GPL=0x50, filler=0xE5 */
        g_fdc_write(&pc, 0x3F5, 0x0D);
        g_fdc_write(&pc, 0x3F5, 0x00);
        g_fdc_write(&pc, 0x3F5, 0x02);
        g_fdc_write(&pc, 0x3F5, 0x09);
        g_fdc_write(&pc, 0x3F5, 0x50);
        g_fdc_write(&pc, 0x3F5, 0xE5);

        uint8_t *d = pc.fdc.drive[0].data;      /* 40/2/9: sector s at (s-1)*512 */
        int filled = 1;
        for (int s = 1; s <= 9; s++)
            for (int b = 0; b < FDC_SECTOR_SIZE; b++)
                if (d[(s - 1) * FDC_SECTOR_SIZE + b] != 0xE5)
                    filled = 0;
        check(filled, "FORMAT TRACK fills every sector from its record");
        check(d[9 * FDC_SECTOR_SIZE] == 0x00,
            "FORMAT TRACK does not touch the next track");
        check(g_dma_pos == 9 * 4, "FORMAT TRACK consumes the whole record list");

        /* result phase: normal ST0 and the last record's ID fields */
        check(g_fdc_read(&pc, 0x3F5) == 0x00, "result ST0 is normal");
        g_fdc_read(&pc, 0x3F5);                 /* ST1 */
        g_fdc_read(&pc, 0x3F5);                 /* ST2 */
        g_fdc_read(&pc, 0x3F5);                 /* C */
        g_fdc_read(&pc, 0x3F5);                 /* H */
        check(g_fdc_read(&pc, 0x3F5) == 8, "result R is the last record (8)");
        check(g_fdc_read(&pc, 0x3F5) == 2, "result N is 512-byte code");

        /* a masked channel (no records delivered) is abnormal, not silent */
        g_dma_len = 0;
        g_dma_pos = 0;
        pc.fdc.phase = 0;               /* FDC_PHASE_IDLE */
        pc.fdc.msr = 0x80;
        g_fdc_write(&pc, 0x3F5, 0x0D);
        g_fdc_write(&pc, 0x3F5, 0x00);
        g_fdc_write(&pc, 0x3F5, 0x02);
        g_fdc_write(&pc, 0x3F5, 0x09);
        g_fdc_write(&pc, 0x3F5, 0x50);
        g_fdc_write(&pc, 0x3F5, 0xE5);
        check((g_fdc_read(&pc, 0x3F5) & 0xC0) == 0x40,
            "FORMAT TRACK with no DMA reports abnormal termination");
    }

    /* SENSE DRIVE STATUS returns ST3, the drive's status lines. Each bit is set
     * once from the real drive state: drive number, head, two-side, track 0,
     * ready, and write protect. */
    {
        idealpc_t pc;
        memset(&pc, 0, sizeof(pc));
        fdc_init(&pc.fdc, &pc);

        uint8_t *src = calloc(1, 1474560);  /* 1.44M: 80/2/18, double sided */
        fdc_load_image_mem(&pc.fdc, 0, src, 1474560);
        free(src);

        /* drive 0, head 0, at track 0, inserted, not write protected:
         * two-side 0x08 | track0 0x10 | ready 0x20 = 0x38 */
        pc.fdc.cur_cyl[0] = 0;
        pc.fdc.drive[0].write_protect = false;
        pc.fdc.phase = 0; pc.fdc.msr = 0x80;
        g_fdc_write(&pc, 0x3F5, 0x04);
        g_fdc_write(&pc, 0x3F5, 0x00);      /* HDS: drive 0, head 0 */
        check(g_fdc_read(&pc, 0x3F5) == 0x38, "ST3 drive0 head0 track0 ready");

        /* head 1 selected through HDS bit 2 adds 0x04 */
        pc.fdc.phase = 0; pc.fdc.msr = 0x80;
        g_fdc_write(&pc, 0x3F5, 0x04);
        g_fdc_write(&pc, 0x3F5, 0x04);      /* HDS: drive 0, head 1 */
        check(g_fdc_read(&pc, 0x3F5) == 0x3C, "ST3 reflects the selected head");

        /* off track 0 clears the track-0 bit (0x10) */
        pc.fdc.cur_cyl[0] = 5;
        pc.fdc.phase = 0; pc.fdc.msr = 0x80;
        g_fdc_write(&pc, 0x3F5, 0x04);
        g_fdc_write(&pc, 0x3F5, 0x00);
        check(g_fdc_read(&pc, 0x3F5) == 0x28, "ST3 drops track 0 off cylinder 0");

        /* a write-protected disk sets 0x40 */
        pc.fdc.cur_cyl[0] = 0;
        pc.fdc.drive[0].write_protect = true;
        pc.fdc.phase = 0; pc.fdc.msr = 0x80;
        g_fdc_write(&pc, 0x3F5, 0x04);
        g_fdc_write(&pc, 0x3F5, 0x00);
        check(g_fdc_read(&pc, 0x3F5) == 0x78, "ST3 sets write protect");

        /* a single-sided drive leaves the two-side bit clear */
        uint8_t *ss = calloc(1, 163840);    /* 160K: 40/1/8, single sided */
        fdc_load_image_mem(&pc.fdc, 1, ss, 163840);
        free(ss);
        pc.fdc.cur_cyl[1] = 0;
        pc.fdc.phase = 0; pc.fdc.msr = 0x80;
        g_fdc_write(&pc, 0x3F5, 0x04);
        g_fdc_write(&pc, 0x3F5, 0x01);      /* HDS: drive 1, head 0 */
        /* drive 1 (0x01) | track0 0x10 | ready 0x20 = 0x31, no two-side */
        check(g_fdc_read(&pc, 0x3F5) == 0x31, "ST3 clears two-side on a 1-head drive");
    }

    /* a read-only image file loads as a write-protected floppy */
    {
        char path[] = "/tmp/idealpc-fdwp-XXXXXX";
        int fd = mkstemp(path);
        if (fd < 0) {
            perror("mkstemp");
            return 2;
        }
        uint8_t *img = calloc(1, 163840);   /* a 160K image: 40/1/8 */
        if (write(fd, img, 163840) != 163840) {
            perror("write");
            return 2;
        }
        free(img);
        close(fd);

        /* writable file: not write protected */
        chmod(path, 0644);
        check(fdc_load_image(&fdc, 0, path) == 0, "load a writable image");
        check(fdc.drive[0].write_protect == false,
            "a writable image is not write protected");

        /* read-only file: write protected */
        chmod(path, 0444);
        check(fdc_load_image(&fdc, 0, path) == 0, "load a read-only image");
        check(fdc.drive[0].write_protect == true,
            "a read-only image is write protected");

        chmod(path, 0644);
        unlink(path);
    }

    if (failures) {
        printf("\n%d check(s) FAILED\n", failures);
        return 1;
    }
    printf("\nall FDC geometry checks passed\n");
    return 0;
}
