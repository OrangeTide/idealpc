/* fdc.c - NEC 765 floppy disk controller for idealpc */
#include "fdc.h"
#include "idealpc.h"
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdio.h>
#include <unistd.h>

/*
 * NEC 765 / Intel 8272A FDC. Floppy transfers use DMA channel 2.
 *
 * I/O ports:
 *   3F2h: Digital Output Register (DOR)  motor, drive select, DMA, reset
 *   3F4h: Main Status Register (MSR)     read only
 *   3F5h: Data register                  command/result/data FIFO
 *   3F7h: Digital Input / Data Rate Select (AT)
 */

/* command bytes (low 5 bits of the first command byte) */
#define FDC_CMD_READ_DATA       0x06
#define FDC_CMD_READ_DELETED    0x0C
#define FDC_CMD_WRITE_DATA      0x05
#define FDC_CMD_WRITE_DELETED   0x09
#define FDC_CMD_READ_TRACK      0x02
#define FDC_CMD_VERIFY          0x16
#define FDC_CMD_FORMAT_TRACK    0x0D
#define FDC_CMD_READ_ID         0x0A
#define FDC_CMD_RECALIBRATE     0x07
#define FDC_CMD_SENSE_INT       0x08
#define FDC_CMD_SPECIFY         0x03
#define FDC_CMD_SENSE_DRIVE     0x04
#define FDC_CMD_SEEK            0x0F
#define FDC_CMD_SCAN_EQUAL      0x11
#define FDC_CMD_SCAN_LO_EQ      0x19
#define FDC_CMD_SCAN_HI_EQ      0x1D

/* parameter byte count per command, indexed by command & 0x1F */
static const int cmd_param_count[32] = {
    [FDC_CMD_READ_DATA]     = 8,
    [FDC_CMD_READ_DELETED]  = 8,
    [FDC_CMD_WRITE_DATA]    = 8,
    [FDC_CMD_WRITE_DELETED] = 8,
    [FDC_CMD_READ_TRACK]    = 8,
    [FDC_CMD_FORMAT_TRACK]  = 5,
    [FDC_CMD_READ_ID]       = 1,
    [FDC_CMD_RECALIBRATE]   = 1,
    [FDC_CMD_SENSE_INT]     = 0,
    [FDC_CMD_SPECIFY]       = 2,
    [FDC_CMD_SENSE_DRIVE]   = 1,
    [FDC_CMD_SEEK]          = 2,
};

static void fdc_start_command(fdc_t *fdc, idealpc_t *pc);

/*
 * Known floppy geometries, keyed on exact image size. A flat image is a plain
 * C/H/S sector dump, so the controller has to know the layout to map an address
 * to an offset. The IBM standard formats come first, then the extended layouts
 * that FDFORMAT and Microsoft's Distribution Media Format (DMF) produce: more
 * sectors per track (up to 21) and one or two extra cylinders (41 or 82). DMF
 * is the 1.68 MB entry (80 cylinders, 21 sectors). Every format uses 512-byte
 * sectors, so each size is distinct and maps to exactly one geometry.
 */
static const struct {
    long size;
    int cyl, heads, sectors;
    const char *name;           /* shorthand for --fdX-geom */
} floppy_geom[] = {
    {  163840, 40, 1,  8, "160k"  },    /* 160K */
    {  184320, 40, 1,  9, "180k"  },    /* 180K */
    {  204800, 40, 1, 10, "200k"  },    /* 200K  (FDFORMAT) */
    {  209920, 41, 1, 10, "205k"  },    /* 205K  (FDFORMAT) */
    {  327680, 40, 2,  8, "320k"  },    /* 320K */
    {  368640, 40, 2,  9, "360k"  },    /* 360K */
    {  409600, 40, 2, 10, "400k"  },    /* 400K  (FDFORMAT) */
    {  419840, 41, 2, 10, "410k"  },    /* 410K  (FDFORMAT) */
    {  737280, 80, 2,  9, "720k"  },    /* 720K */
    {  819200, 80, 2, 10, "800k"  },    /* 800K  (FDFORMAT) */
    {  839680, 82, 2, 10, "820k"  },    /* 820K  (FDFORMAT) */
    { 1228800, 80, 2, 15, "1.2m"  },    /* 1.2M */
    { 1474560, 80, 2, 18, "1.44m" },    /* 1.44M */
    { 1511424, 82, 2, 18, "1.48m" },    /* 1.48M (FDFORMAT) */
    { 1638400, 80, 2, 20, "1.6m"  },    /* 1.6M  (FDFORMAT) */
    { 1679360, 82, 2, 20, "1.64m" },    /* 1.64M (FDFORMAT) */
    { 1720320, 80, 2, 21, "1.68m" },    /* 1.68M DMF (FDFORMAT) */
    { 1763328, 82, 2, 21, "1.72m" },    /* 1.72M DMF (FDFORMAT) */
    { 2949120, 80, 2, 36, "2.88m" },    /* 2.88M */
};

/*
 * Infer drive geometry from the image size. A size in the table above resolves
 * exactly. For anything else (an arbitrary FDFORMAT /T /N layout, say), fall
 * back to a best effort: assume 512-byte sectors and try the standard sector
 * counts against two heads, then one, taking the first that divides into a
 * plausible cylinder count. If nothing fits, assume a 1.44M-style 80/2/18 and
 * warn, since --fdX-geom can state the geometry explicitly.
 */
static void detect_geometry(fdc_drive_t *drv)
{
    for (size_t i = 0; i < sizeof(floppy_geom) / sizeof(floppy_geom[0]); i++) {
        if ((long)drv->size == floppy_geom[i].size) {
            drv->cylinders = floppy_geom[i].cyl;
            drv->heads = floppy_geom[i].heads;
            drv->sectors = floppy_geom[i].sectors;
            return;
        }
    }

    static const int spt_try[] = { 18, 21, 20, 15, 9, 36, 10, 8 };
    if (drv->size % FDC_SECTOR_SIZE == 0) {
        long total = (long)drv->size / FDC_SECTOR_SIZE;
        for (int h = 2; h >= 1; h--) {
            for (size_t i = 0; i < sizeof(spt_try) / sizeof(spt_try[0]); i++) {
                int spt = spt_try[i];
                if (total % ((long)h * spt) != 0)
                    continue;
                long cyl = total / ((long)h * spt);
                if (cyl >= 1 && cyl <= 84) {
                    drv->cylinders = (int)cyl;
                    drv->heads = h;
                    drv->sectors = spt;
                    return;
                }
            }
        }
    }

    fprintf(stderr, "idealpc: unrecognized floppy image size %ld bytes; "
        "assuming 80/2/18 (use --fdX-geom C/H/S to set it)\n",
        (long)drv->size);
    drv->cylinders = 80;
    drv->heads = 2;
    drv->sectors = 18;
}

static uint8_t fdc_read(idealpc_t *pc, uint16_t port)
{
    fdc_t *fdc = &pc->fdc;

    switch (port) {
    case 0x3F4: /* Main Status Register */
        return fdc->msr;

    case 0x3F5: /* data register */
        if (fdc->phase == FDC_PHASE_RESULT &&
            fdc->result_pos < fdc->result_len) {
            uint8_t val = fdc->result_buf[fdc->result_pos++];
            if (fdc->result_pos >= fdc->result_len) {
                fdc->phase = FDC_PHASE_IDLE;
                fdc->msr = 0x80; /* RQM, ready */
            }
            return val;
        }
        return 0xFF;

    case 0x3F7: /* Digital Input Register (AT) */
        return 0x00; /* no disk change */
    }
    return 0xFF;
}

static void fdc_write(idealpc_t *pc, uint16_t port, uint8_t val)
{
    fdc_t *fdc = &pc->fdc;

    switch (port) {
    case 0x3F2: /* Digital Output Register */
    {
        bool was_reset = !(fdc->dor & 0x04);
        fdc->dor = val;
        fdc->selected_drive = val & 0x03;

        if (was_reset && (val & 0x04)) {
            /* leaving reset: the controller signals an interrupt */
            fdc->phase = FDC_PHASE_IDLE;
            fdc->msr = 0x80; /* RQM */
            fdc->st[0] = 0xC0; /* abnormal termination, polling (reset) */
            fdc->irq_pending = true;
            if (pc->debug & DBG_FDC)
                fprintf(stderr, "FDC: reset release DOR=%02X\n", val);
            if (val & 0x08) /* DMA/IRQ enabled */
                pic_raise_irq(&pc->pic, 6);
        }
        if (!(val & 0x04)) {
            /* entering reset */
            if (pc->debug & DBG_FDC)
                fprintf(stderr, "FDC: entering reset DOR=%02X\n", val);
            fdc->phase = FDC_PHASE_IDLE;
            fdc->msr = 0x00;
        }
        fdc->dma_mode = (val & 0x08) != 0;
        break;
    }

    case 0x3F5: /* data register */
        if (fdc->phase == FDC_PHASE_IDLE) {
            /* first byte is the command */
            fdc->cmd_buf[0] = val;
            fdc->cmd_pos = 1;

            int cmd = val & 0x1F;
            int params = (cmd < 32) ? cmd_param_count[cmd] : 0;

            if (params == 0) {
                fdc->cmd_len = 1;
                fdc_start_command(fdc, pc);
            } else {
                fdc->cmd_len = 1 + params;
                fdc->phase = FDC_PHASE_COMMAND;
                fdc->msr = 0x90; /* RQM + command busy */
            }
        } else if (fdc->phase == FDC_PHASE_COMMAND) {
            if (fdc->cmd_pos < 16)
                fdc->cmd_buf[fdc->cmd_pos++] = val;
            if (fdc->cmd_pos >= fdc->cmd_len)
                fdc_start_command(fdc, pc);
        }
        break;

    case 0x3F7: /* Data Rate Select (AT): absorbed */
        break;
    }
}

/* linear byte offset of a C/H/S address within the image */
static long chs_to_offset(fdc_drive_t *drv, int c, int h, int s)
{
    return ((long)c * drv->heads * drv->sectors +
        (long)h * drv->sectors +
        (long)(s - 1)) * FDC_SECTOR_SIZE;
}

static void fdc_start_command(fdc_t *fdc, idealpc_t *pc)
{
    int cmd = fdc->cmd_buf[0] & 0x1F;

    if (pc->debug & DBG_FDC) {
        fprintf(stderr, "FDC: cmd %02X", cmd);
        for (int i = 1; i < fdc->cmd_len; i++)
            fprintf(stderr, " %02X", fdc->cmd_buf[i]);
        fprintf(stderr, "\n");
    }

    switch (cmd) {
    case FDC_CMD_SENSE_INT:
        /* return ST0 and the present cylinder */
        fdc->result_buf[0] = fdc->st[0];
        fdc->result_buf[1] = fdc->cur_cyl[fdc->selected_drive];
        fdc->result_len = 2;
        fdc->result_pos = 0;
        fdc->phase = FDC_PHASE_RESULT;
        fdc->msr = 0xD0; /* RQM + DIO + CB */
        fdc->irq_pending = false;
        pic_lower_irq(&pc->pic, 6);
        break;

    case FDC_CMD_SPECIFY:
        /* absorb SRT/HUT/HLT/ND parameters */
        fdc->phase = FDC_PHASE_IDLE;
        fdc->msr = 0x80;
        break;

    case FDC_CMD_SENSE_DRIVE:
    {
        /*
         * Return ST3, the drive's status lines, each bit set once:
         *   0-1 US0/US1 the selected drive number
         *   2   HD      the head the command byte selected
         *   3   TS      two-side, high for a double-sided drive
         *   4   T0      track 0, high when the head is at cylinder 0
         *   5   RY      ready, high when a disk is present
         *   6   WP      write protected
         *   7   FT      fault (no fault is modeled)
         */
        int drv_num = fdc->cmd_buf[1] & 0x03;
        int head = (fdc->cmd_buf[1] >> 2) & 1;
        fdc_drive_t *drv = &fdc->drive[drv_num];

        uint8_t st3 = (uint8_t)(drv_num | (head << 2));
        if (drv->heads > 1)
            st3 |= 0x08;                    /* two-side */
        if (fdc->cur_cyl[drv_num] == 0)
            st3 |= 0x10;                    /* track 0 */
        if (drv->inserted)
            st3 |= 0x20;                    /* ready */
        if (drv->write_protect)
            st3 |= 0x40;                    /* write protected */

        fdc->result_buf[0] = st3;
        fdc->result_len = 1;
        fdc->result_pos = 0;
        fdc->phase = FDC_PHASE_RESULT;
        fdc->msr = 0xD0;
        break;
    }

    case FDC_CMD_RECALIBRATE:
    {
        int drv_num = fdc->cmd_buf[1] & 0x03;
        fdc->cur_cyl[drv_num] = 0;
        fdc->st[0] = 0x20 | drv_num; /* seek end */
        fdc->irq_pending = true;
        pic_raise_irq(&pc->pic, 6);
        fdc->phase = FDC_PHASE_IDLE;
        fdc->msr = 0x80;
        break;
    }

    case FDC_CMD_SEEK:
    {
        int drv_num = fdc->cmd_buf[1] & 0x03;
        fdc->cur_cyl[drv_num] = fdc->cmd_buf[2];
        fdc->st[0] = 0x20 | drv_num; /* seek end */
        fdc->irq_pending = true;
        pic_raise_irq(&pc->pic, 6);
        fdc->phase = FDC_PHASE_IDLE;
        fdc->msr = 0x80;
        break;
    }

    case FDC_CMD_READ_DATA:
    case FDC_CMD_READ_DELETED:
    {
        int drv_num = fdc->cmd_buf[1] & 0x03;
        int cyl     = fdc->cmd_buf[2];
        int head    = fdc->cmd_buf[3];
        int sector  = fdc->cmd_buf[4];
        int eot     = fdc->cmd_buf[6]; /* end of track */
        int end_sector = sector;

        fdc_drive_t *drv = &fdc->drive[drv_num];
        if (pc->debug & DBG_FDC)
            fprintf(stderr, "FDC: READ drv=%d C=%d H=%d S=%d EOT=%d "
                "inserted=%d\n", drv_num, cyl, head, sector, eot,
                drv->inserted);
        if (!drv->inserted) {
            fdc->st[0] = 0x48 | drv_num; /* abnormal, not ready */
            fdc->st[1] = 0x01; /* missing address mark */
            fdc->st[2] = 0x00;
            goto read_result;
        }

        /* gather the sectors from the starting sector through EOT. The
         * initial sector is always read; EOT only bounds continuation. */
        fdc->dma_len = 0;
        for (int s = sector; ; s++) {
            long offset = chs_to_offset(drv, cyl, head, s);
            if (offset < 0 || offset + FDC_SECTOR_SIZE > (long)drv->size)
                break;
            /* EOT (cmd_buf[6]) is taken raw and can be up to 255, so bound
             * the gather by the DMA buffer before it overflows. */
            if (fdc->dma_len + FDC_SECTOR_SIZE > (int)sizeof(fdc->dma_buf))
                break;
            memcpy(fdc->dma_buf + fdc->dma_len, drv->data + offset,
                FDC_SECTOR_SIZE);
            fdc->dma_len += FDC_SECTOR_SIZE;
            if (s >= eot)
                break;
        }

        /* DMA terminal count stops the transfer; the count of bytes the
         * controller actually moved sets the result sector. The DMA reaching
         * terminal count is the normal-completion signal: the guest got every
         * byte it programmed. If it did not, either channel 2 was masked (no
         * data moved) or the gather ran out of real sectors before the request
         * was satisfied (a read past the image end). Report abnormal
         * termination with no-data rather than a silent success. */
        int xfer = 0;
        bool complete = !fdc->dma_mode;   /* PIO path: unchanged (normal) */
        if (fdc->dma_mode && fdc->dma_len > 0) {
            xfer = dma_transfer(&pc->dma, pc, 2, fdc->dma_buf,
                fdc->dma_len, true, &complete);
        }
        end_sector = sector + (xfer + FDC_SECTOR_SIZE - 1) / FDC_SECTOR_SIZE;

        if (complete) {
            fdc->st[0] = drv_num | (head << 2);
            fdc->st[1] = 0x00;
        } else {
            fdc->st[0] = 0x40 | drv_num | (head << 2); /* abnormal termination */
            fdc->st[1] = 0x04;                         /* ND: no data */
        }
        fdc->st[2] = 0x00;
        if (pc->debug & DBG_FDC)
            fprintf(stderr, "FDC: READ result ST0=%02X xfer=%d/%d "
                "end_sec=%d\n", fdc->st[0], xfer, fdc->dma_len, end_sector);

read_result:
        fdc->result_buf[0] = fdc->st[0];
        fdc->result_buf[1] = fdc->st[1];
        fdc->result_buf[2] = fdc->st[2];
        fdc->result_buf[3] = cyl;
        fdc->result_buf[4] = head;
        fdc->result_buf[5] = end_sector;
        fdc->result_buf[6] = 2; /* sector size code: 512 bytes */
        fdc->result_len = 7;
        fdc->result_pos = 0;
        fdc->phase = FDC_PHASE_RESULT;
        fdc->msr = 0xD0;
        fdc->irq_pending = true;
        pic_raise_irq(&pc->pic, 6);
        break;
    }

    case FDC_CMD_WRITE_DATA:
    case FDC_CMD_WRITE_DELETED:
    {
        int drv_num = fdc->cmd_buf[1] & 0x03;
        int cyl     = fdc->cmd_buf[2];
        int head    = fdc->cmd_buf[3];
        int sector  = fdc->cmd_buf[4];
        int eot     = fdc->cmd_buf[6];
        int end_sector = sector;

        fdc_drive_t *drv = &fdc->drive[drv_num];
        if (!drv->inserted || drv->write_protect) {
            fdc->st[0] = 0x48 | drv_num;
            fdc->st[1] = drv->write_protect ? 0x02 : 0x01;
            fdc->st[2] = 0x00;
        } else {
            int total = (eot - sector + 1) * FDC_SECTOR_SIZE;
            /* EOT is raw (up to 255); clamp the span to the DMA buffer so a
             * memset and transfer cannot run past it. */
            if (total > (int)sizeof(fdc->dma_buf))
                total = (int)sizeof(fdc->dma_buf);
            bool complete = !fdc->dma_mode; /* PIO path: unchanged (normal) */
            bool dropped = false;
            if (fdc->dma_mode && total > 0) {
                memset(fdc->dma_buf, 0, total);
                int xfer = dma_transfer(&pc->dma, pc, 2, fdc->dma_buf,
                    total, false, &complete);
                int nsec = xfer / FDC_SECTOR_SIZE;
                for (int s = 0; s < nsec; s++) {
                    long offset = chs_to_offset(drv, cyl, head, sector + s);
                    if (offset >= 0 &&
                        offset + FDC_SECTOR_SIZE <= (long)drv->size)
                        memcpy(drv->data + offset,
                            fdc->dma_buf + s * FDC_SECTOR_SIZE,
                            FDC_SECTOR_SIZE);
                    else
                        dropped = true; /* sector beyond the image end */
                }
                end_sector = sector + nsec;
            }
            /* As in the read path, the DMA reaching terminal count means the
             * guest's request was satisfied. A masked channel (no data moved)
             * or a sector that fell past the image end is abnormal, not a
             * silent success. */
            if (complete && !dropped) {
                fdc->st[0] = drv_num | (head << 2);
                fdc->st[1] = 0x00;
            } else {
                fdc->st[0] = 0x40 | drv_num | (head << 2);
                fdc->st[1] = 0x04;
            }
            fdc->st[2] = 0x00;
        }

        fdc->result_buf[0] = fdc->st[0];
        fdc->result_buf[1] = fdc->st[1];
        fdc->result_buf[2] = fdc->st[2];
        fdc->result_buf[3] = cyl;
        fdc->result_buf[4] = head;
        fdc->result_buf[5] = end_sector;
        fdc->result_buf[6] = 2;
        fdc->result_len = 7;
        fdc->result_pos = 0;
        fdc->phase = FDC_PHASE_RESULT;
        fdc->msr = 0xD0;
        fdc->irq_pending = true;
        pic_raise_irq(&pc->pic, 6);
        break;
    }

    case FDC_CMD_FORMAT_TRACK:
    {
        int drv_num    = fdc->cmd_buf[1] & 0x03;
        int head       = (fdc->cmd_buf[1] >> 2) & 1;
        int n          = fdc->cmd_buf[2]; /* bytes-per-sector code */
        int sc         = fdc->cmd_buf[3]; /* sectors to format */
        uint8_t filler = fdc->cmd_buf[5]; /* fill byte for each data field */
        fdc_drive_t *drv = &fdc->drive[drv_num];
        int cyl = fdc->cur_cyl[drv_num];

        /* ID fields reported in the result phase (the last sector laid down) */
        int last_c = cyl, last_h = head, last_r = sc, last_n = n;

        if (!drv->inserted || drv->write_protect) {
            fdc->st[0] = 0x48 | drv_num | (head << 2); /* abnormal, not ready */
            fdc->st[1] = drv->write_protect ? 0x02 : 0x01;
            fdc->st[2] = 0x00;
        } else if (!fdc->dma_mode) {
            /* no DMA configured: fall back to a plain sequential wipe of the
             * current track with the filler byte */
            for (int s = 1; s <= sc; s++) {
                long offset = chs_to_offset(drv, cyl, head, s);
                if (offset >= 0 &&
                    offset + FDC_SECTOR_SIZE <= (long)drv->size)
                    memset(drv->data + offset, filler, FDC_SECTOR_SIZE);
            }
            last_r = sc;
            fdc->st[0] = drv_num | (head << 2);
            fdc->st[1] = 0x00;
            fdc->st[2] = 0x00;
        } else {
            /*
             * The guest hands the controller four bytes per sector over DMA:
             * cylinder, head, sector number (R), and size code (N). These are
             * the ID fields written into each sector's address mark, so honour
             * them: place each sector by its own C/H/R rather than a fixed
             * 1..SC sequence (which is how interleave and custom numbering are
             * expressed), and fill its data field with the filler byte. The
             * flat image keys on the logical sector number, so a reordered
             * (interleaved) record list lands the same content; the physical
             * ordering it also encodes is a timing effect idealpc does not
             * model. The sector size is taken as 512 bytes regardless of N,
             * which is the only size the flat image represents.
             */
            int cap = sc > 64 ? 64 : sc;       /* bound the ID buffer */
            uint8_t ids[64 * 4];
            bool complete = false;
            int got = 0;
            if (cap > 0)
                got = dma_transfer(&pc->dma, pc, 2, ids, cap * 4, false,
                    &complete);
            int records = got / 4;

            for (int i = 0; i < records; i++) {
                int rc = ids[i * 4 + 0];
                int rh = ids[i * 4 + 1];
                int rr = ids[i * 4 + 2];
                int rn = ids[i * 4 + 3];
                long offset = chs_to_offset(drv, rc, rh, rr);
                if (offset >= 0 && offset + FDC_SECTOR_SIZE <= (long)drv->size)
                    memset(drv->data + offset, filler, FDC_SECTOR_SIZE);
                last_c = rc; last_h = rh; last_r = rr; last_n = rn;
            }

            if (complete) {
                fdc->st[0] = drv_num | (head << 2);
                fdc->st[1] = 0x00;
            } else {
                /* masked channel or a short record list: the track was not
                 * fully laid down */
                fdc->st[0] = 0x40 | drv_num | (head << 2);
                fdc->st[1] = 0x04;                      /* ND: no data */
            }
            fdc->st[2] = 0x00;
        }

        fdc->result_buf[0] = fdc->st[0];
        fdc->result_buf[1] = fdc->st[1];
        fdc->result_buf[2] = fdc->st[2];
        fdc->result_buf[3] = last_c;
        fdc->result_buf[4] = last_h;
        fdc->result_buf[5] = last_r;
        fdc->result_buf[6] = last_n;
        fdc->result_len = 7;
        fdc->result_pos = 0;
        fdc->phase = FDC_PHASE_RESULT;
        fdc->msr = 0xD0;
        fdc->irq_pending = true;
        pic_raise_irq(&pc->pic, 6);
        break;
    }

    case FDC_CMD_READ_ID:
    {
        /*
         * Return the address mark of a sector on the current track. POST uses
         * this to confirm the media is present and readable before it reads
         * the boot sector; an invalid-command reply here reads as a not-ready
         * drive. Report the first sector of the current cylinder and head.
         */
        int drv_num = fdc->cmd_buf[1] & 0x03;
        int head = (fdc->cmd_buf[1] >> 2) & 1;
        fdc_drive_t *drv = &fdc->drive[drv_num];
        int cyl = fdc->cur_cyl[drv_num];

        if (!drv->inserted) {
            fdc->st[0] = 0x48 | drv_num | (head << 2); /* abnormal, not ready */
            fdc->st[1] = 0x01; /* missing address mark */
            fdc->st[2] = 0x00;
        } else {
            fdc->st[0] = drv_num | (head << 2);
            fdc->st[1] = 0x00;
            fdc->st[2] = 0x00;
        }
        fdc->result_buf[0] = fdc->st[0];
        fdc->result_buf[1] = fdc->st[1];
        fdc->result_buf[2] = fdc->st[2];
        fdc->result_buf[3] = cyl;
        fdc->result_buf[4] = head;
        fdc->result_buf[5] = 1;    /* sector number */
        fdc->result_buf[6] = 2;    /* sector size code: 512 bytes */
        fdc->result_len = 7;
        fdc->result_pos = 0;
        fdc->phase = FDC_PHASE_RESULT;
        fdc->msr = 0xD0;
        fdc->irq_pending = true;
        pic_raise_irq(&pc->pic, 6);
        break;
    }

    default:
        /* invalid command: ST0 with the invalid-command flag */
        fdc->result_buf[0] = 0x80;
        fdc->result_len = 1;
        fdc->result_pos = 0;
        fdc->phase = FDC_PHASE_RESULT;
        fdc->msr = 0xD0;
        break;
    }
}

void fdc_init(fdc_t *fdc, idealpc_t *pc)
{
    memset(fdc, 0, sizeof(*fdc));
    fdc->msr = 0x80; /* RQM: ready for a command */
    fdc->dor = 0x0C; /* motors off, DMA enabled, not in reset */
    fdc->dma_mode = true;

    /* 3F0h-3F5h and 3F7h belong to the floppy controller. 3F6h is the hard
     * disk control block, registered separately by the HDC, so it is left out
     * of this range. */
    bus_register_io(&pc->bus, 0x3F0, 6, fdc_read, fdc_write);
    bus_register_io(&pc->bus, 0x3F7, 1, fdc_read, fdc_write);
}

int fdc_load_image(fdc_t *fdc, int drive, const char *path)
{
    if (drive < 0 || drive >= FDC_MAX_DRIVES)
        return -1;

    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "idealpc: cannot open disk image: %s\n", path);
        return -1;
    }

    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0) {
        fclose(f);
        return -1;
    }

    free(fdc->drive[drive].data);
    fdc->drive[drive].data = malloc(sz);
    if (!fdc->drive[drive].data) {
        fclose(f);
        return -1;
    }

    if (fread(fdc->drive[drive].data, 1, sz, f) != (size_t)sz) {
        fclose(f);
        free(fdc->drive[drive].data);
        fdc->drive[drive].data = NULL;
        return -1;
    }
    fclose(f);

    fdc->drive[drive].size = sz;
    fdc->drive[drive].inserted = true;
    /*
     * A read-only image file is a write-protected floppy: the guest's writes
     * fail with the write-protect status the same way the physical tab would
     * stop them. This is the usual convention (mtools, PCem, DOSBox treat a
     * read-only image the same), and it needs no extra option. Floppy writes are
     * held in memory and not written back to the file, so this only governs the
     * guest-visible write-protect behaviour.
     */
    fdc->drive[drive].write_protect = (access(path, W_OK) != 0);
    detect_geometry(&fdc->drive[drive]);

    fprintf(stderr, "idealpc: loaded disk image %s (%ld bytes, %d/%d/%d%s)\n",
        path, sz, fdc->drive[drive].cylinders,
        fdc->drive[drive].heads, fdc->drive[drive].sectors,
        fdc->drive[drive].write_protect ? ", write protected" : "");

    return 0;
}

int fdc_format_geometry(const char *name, int *cyl, int *heads, int *sectors)
{
    if (!name)
        return -1;
    /* "dmf" is the common name for the 1.68M (80/2/21) layout */
    const char *want = (strcasecmp(name, "dmf") == 0) ? "1.68m" : name;
    for (size_t i = 0; i < sizeof(floppy_geom) / sizeof(floppy_geom[0]); i++) {
        if (strcasecmp(want, floppy_geom[i].name) == 0) {
            if (cyl)
                *cyl = floppy_geom[i].cyl;
            if (heads)
                *heads = floppy_geom[i].heads;
            if (sectors)
                *sectors = floppy_geom[i].sectors;
            return 0;
        }
    }
    return -1;
}

int fdc_set_geometry(fdc_t *fdc, int drive, int cyl, int heads, int sectors)
{
    if (drive < 0 || drive >= FDC_MAX_DRIVES)
        return -1;
    if (cyl < 1 || heads < 1 || heads > 2 || sectors < 1)
        return -1;

    fdc_drive_t *drv = &fdc->drive[drive];
    drv->cylinders = cyl;
    drv->heads = heads;
    drv->sectors = sectors;

    long need = (long)cyl * heads * sectors * FDC_SECTOR_SIZE;
    if ((long)drv->size != need)
        fprintf(stderr, "idealpc: floppy %c geometry %d/%d/%d spans %ld bytes "
            "but the image is %ld bytes\n", 'A' + drive, cyl, heads, sectors,
            need, (long)drv->size);

    return 0;
}

int fdc_load_image_mem(fdc_t *fdc, int drive, uint8_t *data, size_t size)
{
    if (drive < 0 || drive >= FDC_MAX_DRIVES)
        return -1;

    free(fdc->drive[drive].data);
    fdc->drive[drive].data = malloc(size);
    if (!fdc->drive[drive].data)
        return -1;

    memcpy(fdc->drive[drive].data, data, size);
    fdc->drive[drive].size = size;
    fdc->drive[drive].inserted = true;
    fdc->drive[drive].write_protect = false;
    detect_geometry(&fdc->drive[drive]);

    return 0;
}

void fdc_tick(fdc_t *fdc, idealpc_t *pc)
{
    (void)fdc;
    (void)pc;
    /* transfers complete within the command, so there is nothing to pump */
}
