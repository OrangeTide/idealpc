/* hdc.c - AT task-file (WD1003 / ATA) hard disk controller for idealpc */
#include "hdc.h"
#include "idealpc.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <unistd.h>
#include <fcntl.h>

/*
 * Register map. The command block is the task file at 1F0h-1F7h; the control
 * block at 3F6h carries device control (write) and alternate status (read).
 *
 *   1F0h  Data            PIO data register (16-bit)
 *   1F1h  Error / Features
 *   1F2h  Sector Count
 *   1F3h  Sector Number   LBA bits 0-7
 *   1F4h  Cylinder Low    LBA bits 8-15
 *   1F5h  Cylinder High   LBA bits 16-23
 *   1F6h  Drive/Head      drive select, head / LBA bits 24-27, LBA-mode bit
 *   1F7h  Status / Command
 *   3F6h  Alt Status / Device Control
 */

/* status register bits (1F7h) */
#define ATA_SR_BSY  0x80    /* busy */
#define ATA_SR_DRDY 0x40    /* drive ready */
#define ATA_SR_DF   0x20    /* drive fault */
#define ATA_SR_DSC  0x10    /* drive seek complete */
#define ATA_SR_DRQ  0x08    /* data request */
#define ATA_SR_ERR  0x01    /* error */

/* error register bits (1F1h read) */
#define ATA_ER_ABRT 0x04    /* command aborted */
#define ATA_ER_IDNF 0x10    /* sector ID not found */

/* device control bits (3F6h) */
#define ATA_CTL_NIEN 0x02   /* interrupt disable */
#define ATA_CTL_SRST 0x04   /* software reset */

/* commands */
#define ATA_CMD_RECAL_LO    0x10    /* RECALIBRATE 10h-1Fh */
#define ATA_CMD_READ        0x20
#define ATA_CMD_READ_NR     0x21
#define ATA_CMD_WRITE       0x30
#define ATA_CMD_WRITE_NR    0x31
#define ATA_CMD_VERIFY      0x40
#define ATA_CMD_VERIFY_NR   0x41
#define ATA_CMD_SEEK_LO     0x70    /* SEEK 70h-7Fh */
#define ATA_CMD_DIAGNOSTIC  0x90
#define ATA_CMD_INIT_PARAMS 0x91
#define ATA_CMD_IDENTIFY    0xEC
#define ATA_CMD_SET_FEATURES 0xEF

#define ATA_STATUS_IDLE     (ATA_SR_DRDY | ATA_SR_DSC)

/* ------------------------------------------------------------------ */
/* Geometry and backing store                                          */
/* ------------------------------------------------------------------ */

/*
 * Derive a C/H/S geometry from the image size. A standard AT fixed-disk
 * geometry is preferred when the sector count matches one exactly, so the
 * CMOS drive type can name it. Otherwise fall back to the common BIOS
 * translation of 16 heads and 63 sectors per track.
 */
static void hdc_detect_geometry(hdc_drive_t *d)
{
    static const struct { int c, h, s; } table[] = {
        { 306, 4, 17 },     /* type 1:  ~10 MB */
        { 615, 4, 17 },     /* type 2:  ~20 MB */
        { 615, 6, 17 },     /* type 3:  ~31 MB */
        { 940, 8, 17 },     /* type 4:  ~62 MB */
        { 940, 6, 17 },     /* type 5:  ~47 MB */
        { 615, 8, 17 },     /* type 16: ~41 MB */
        { 1024, 16, 63 },   /* LBA translation, ~504 MB */
    };
    uint32_t total = d->total_sectors;

    for (size_t i = 0; i < sizeof(table) / sizeof(table[0]); i++) {
        if ((uint32_t)table[i].c * table[i].h * table[i].s == total) {
            d->cylinders = table[i].c;
            d->heads = table[i].h;
            d->sectors = table[i].s;
            d->cur_heads = d->heads;
            d->cur_sectors = d->sectors;
            return;
        }
    }

    d->heads = 16;
    d->sectors = 63;
    d->cylinders = total / (16 * 63);
    if (d->cylinders < 1)
        d->cylinders = 1;
    d->cur_heads = d->heads;
    d->cur_sectors = d->sectors;
}

/* Resolve the current task-file address to a linear block number. */
static uint32_t hdc_current_lba(hdc_t *hdc, hdc_drive_t *d)
{
    if (hdc->drive_head & 0x40) {
        /* LBA mode: 28-bit block number spread across the registers */
        return ((uint32_t)(hdc->drive_head & 0x0F) << 24) |
            ((uint32_t)hdc->cyl_hi << 16) |
            ((uint32_t)hdc->cyl_lo << 8) |
            hdc->sector_num;
    }
    /* CHS mode: translate with the current head and sector-per-track counts */
    uint32_t cyl = ((uint32_t)hdc->cyl_hi << 8) | hdc->cyl_lo;
    uint32_t head = hdc->drive_head & 0x0F;
    uint32_t sec = hdc->sector_num;
    int spt = d->cur_sectors > 0 ? d->cur_sectors : 1;
    int nh = d->cur_heads > 0 ? d->cur_heads : 1;
    if (sec < 1)
        sec = 1;
    return (cyl * nh + head) * spt + (sec - 1);
}

/* True when the sector at lba lies within the backing image. */
static bool hdc_lba_in_range(hdc_drive_t *d, uint32_t lba)
{
    long off = (long)lba * HDC_SECTOR_SIZE;
    return d->data && off >= 0 && off + HDC_SECTOR_SIZE <= (long)d->size;
}

static void hdc_load_sector(hdc_t *hdc, hdc_drive_t *d, uint32_t lba)
{
    long off = (long)lba * HDC_SECTOR_SIZE;
    if (d->data && off >= 0 && off + HDC_SECTOR_SIZE <= (long)d->size)
        memcpy(hdc->buf, d->data + off, HDC_SECTOR_SIZE);
    else
        memset(hdc->buf, 0, HDC_SECTOR_SIZE);
}

static void hdc_store_sector(hdc_t *hdc, hdc_drive_t *d, uint32_t lba)
{
    long off = (long)lba * HDC_SECTOR_SIZE;
    if (!d->data || off < 0 || off + HDC_SECTOR_SIZE > (long)d->size)
        return;
    memcpy(d->data + off, hdc->buf, HDC_SECTOR_SIZE);
    if (d->fd >= 0) {
        /* write through to the file so the change survives the session */
        if (pwrite(d->fd, hdc->buf, HDC_SECTOR_SIZE, off) != HDC_SECTOR_SIZE)
            fprintf(stderr, "idealpc: hdd write-through failed at LBA %u\n",
                lba);
    }
}

/* ------------------------------------------------------------------ */
/* IDENTIFY DEVICE data                                                */
/* ------------------------------------------------------------------ */

static void ata_put_word(uint8_t *buf, int w, uint16_t v)
{
    buf[2 * w] = v & 0xFF;
    buf[2 * w + 1] = v >> 8;
}

/* ATA strings are space padded and byte-swapped within each 16-bit word. */
static void ata_put_string(uint8_t *buf, int w, const char *s, int words)
{
    int len = words * 2;
    int slen = (int)strlen(s);
    for (int i = 0; i < len; i++) {
        char c = (i < slen) ? s[i] : ' ';
        buf[2 * w + (i ^ 1)] = (uint8_t)c;
    }
}

static void hdc_build_identify(hdc_t *hdc, hdc_drive_t *d)
{
    uint8_t *b = hdc->buf;
    memset(b, 0, HDC_SECTOR_SIZE);

    ata_put_word(b, 0, 0x0040);             /* non-removable fixed drive */
    ata_put_word(b, 1, d->cylinders);
    ata_put_word(b, 3, d->heads);
    ata_put_word(b, 6, d->sectors);
    ata_put_string(b, 10, "IDEALPC0000000001", 10);     /* serial, 20 bytes */
    ata_put_string(b, 23, "1.0", 4);                    /* firmware, 8 bytes */
    ata_put_string(b, 27, "idealpc virtual hard disk", 20); /* model, 40 */
    ata_put_word(b, 47, 0);                 /* no READ/WRITE MULTIPLE */
    ata_put_word(b, 49, 0x0200);            /* capabilities: LBA supported */
    ata_put_word(b, 53, 0x0001);            /* words 54-58 are valid */
    ata_put_word(b, 54, d->cylinders);
    ata_put_word(b, 55, d->cur_heads);
    ata_put_word(b, 56, d->cur_sectors);

    uint32_t cur_cap = (uint32_t)d->cylinders * d->cur_heads * d->cur_sectors;
    ata_put_word(b, 57, cur_cap & 0xFFFF);
    ata_put_word(b, 58, cur_cap >> 16);
    ata_put_word(b, 60, d->total_sectors & 0xFFFF);
    ata_put_word(b, 61, d->total_sectors >> 16);
}

/* ------------------------------------------------------------------ */
/* Interrupt and transfer helpers                                      */
/* ------------------------------------------------------------------ */

static void hdc_irq(hdc_t *hdc, idealpc_t *pc)
{
    if (!(hdc->control & ATA_CTL_NIEN))
        pic_raise(pc, 14);
}

static void hdc_abort(hdc_t *hdc, idealpc_t *pc)
{
    hdc->error = ATA_ER_ABRT;
    hdc->status = ATA_SR_DRDY | ATA_SR_ERR;
    hdc->buf_pos = 0;
    hdc->sectors_left = 0;
    hdc->writing = false;
    hdc_irq(hdc, pc);
}

/* Fail the command with ID-not-found, the status an out-of-range access gets
 * instead of a silent zero-filled read or dropped write. */
static void hdc_idnf(hdc_t *hdc, idealpc_t *pc)
{
    hdc->error = ATA_ER_IDNF;
    hdc->status = ATA_SR_DRDY | ATA_SR_ERR;
    hdc->buf_pos = 0;
    hdc->sectors_left = 0;
    hdc->writing = false;
    hdc_irq(hdc, pc);
}

/* Begin (or continue) handing a read sector to the host: fill buf, assert DRQ. */
static void hdc_start_read_sector(hdc_t *hdc, idealpc_t *pc, hdc_drive_t *d)
{
    if (!hdc_lba_in_range(d, hdc->cur_lba)) {
        hdc_idnf(hdc, pc);
        return;
    }
    hdc_load_sector(hdc, d, hdc->cur_lba);
    hdc->buf_pos = 0;
    hdc->status = ATA_SR_DRDY | ATA_SR_DSC | ATA_SR_DRQ;
    hdc_irq(hdc, pc);
}

/* ------------------------------------------------------------------ */
/* PIO data register (byte granular, shared by 8- and 16-bit access)   */
/* ------------------------------------------------------------------ */

static uint8_t hdc_pio_read_byte(idealpc_t *pc)
{
    hdc_t *hdc = &pc->hdc;
    hdc_drive_t *d = &hdc->drive[hdc->sel];

    if (!(hdc->status & ATA_SR_DRQ))
        return 0xFF;

    uint8_t val = hdc->buf[hdc->buf_pos++];
    if (hdc->buf_pos >= HDC_SECTOR_SIZE) {
        hdc->sectors_left--;
        if (hdc->sectors_left > 0) {
            hdc->cur_lba++;
            hdc_start_read_sector(hdc, pc, d);
        } else {
            hdc->status = ATA_STATUS_IDLE;  /* transfer done, clear DRQ */
        }
    }
    return val;
}

static void hdc_pio_write_byte(idealpc_t *pc, uint8_t val)
{
    hdc_t *hdc = &pc->hdc;
    hdc_drive_t *d = &hdc->drive[hdc->sel];

    if (!(hdc->status & ATA_SR_DRQ) || !hdc->writing)
        return;

    hdc->buf[hdc->buf_pos++] = val;
    if (hdc->buf_pos >= HDC_SECTOR_SIZE) {
        if (!hdc_lba_in_range(d, hdc->cur_lba)) {
            hdc_idnf(hdc, pc);
            return;
        }
        hdc_store_sector(hdc, d, hdc->cur_lba);
        hdc->sectors_left--;
        hdc->buf_pos = 0;
        if (hdc->sectors_left > 0) {
            hdc->cur_lba++;
            hdc->status = ATA_SR_DRDY | ATA_SR_DSC | ATA_SR_DRQ;
            hdc_irq(hdc, pc);       /* ready for the next sector */
        } else {
            hdc->status = ATA_STATUS_IDLE;
            hdc->writing = false;
            hdc_irq(hdc, pc);       /* completion */
        }
    }
}

static uint16_t hdc_data_read16(idealpc_t *pc, uint16_t port)
{
    (void)port;
    uint8_t lo = hdc_pio_read_byte(pc);
    uint8_t hi = hdc_pio_read_byte(pc);
    return lo | ((uint16_t)hi << 8);
}

static void hdc_data_write16(idealpc_t *pc, uint16_t port, uint16_t val)
{
    (void)port;
    hdc_pio_write_byte(pc, val & 0xFF);
    hdc_pio_write_byte(pc, val >> 8);
}

/* ------------------------------------------------------------------ */
/* Command execution                                                   */
/* ------------------------------------------------------------------ */

static void hdc_command(idealpc_t *pc, uint8_t cmd)
{
    hdc_t *hdc = &pc->hdc;
    hdc->sel = (hdc->drive_head >> 4) & 1;
    hdc_drive_t *d = &hdc->drive[hdc->sel];

    hdc->error = 0;
    hdc->writing = false;

    if (pc->debug & DBG_HDC)
        fprintf(stderr, "HDC: cmd %02X drv=%d DH=%02X SC=%d SN=%d CYL=%d\n",
            cmd, hdc->sel, hdc->drive_head, hdc->sector_count, hdc->sector_num,
            (hdc->cyl_hi << 8) | hdc->cyl_lo);

    /* EXECUTE DIAGNOSTIC answers for the channel even with no drive 1 */
    if (!d->present && cmd != ATA_CMD_DIAGNOSTIC) {
        hdc->status = 0x00;             /* no drive responds */
        return;
    }

    /* RECALIBRATE (10h-1Fh) and SEEK (70h-7Fh) are ranges */
    if ((cmd & 0xF0) == ATA_CMD_RECAL_LO) {
        hdc->cyl_lo = hdc->cyl_hi = 0;
        hdc->status = ATA_STATUS_IDLE;
        hdc_irq(hdc, pc);
        return;
    }
    if ((cmd & 0xF0) == ATA_CMD_SEEK_LO) {
        hdc->status = ATA_STATUS_IDLE;
        hdc_irq(hdc, pc);
        return;
    }

    switch (cmd) {
    case ATA_CMD_READ:
    case ATA_CMD_READ_NR:
        hdc->cur_lba = hdc_current_lba(hdc, d);
        hdc->sectors_left = hdc->sector_count ? hdc->sector_count : 256;
        hdc_start_read_sector(hdc, pc, d);
        break;

    case ATA_CMD_WRITE:
    case ATA_CMD_WRITE_NR:
        hdc->cur_lba = hdc_current_lba(hdc, d);
        hdc->sectors_left = hdc->sector_count ? hdc->sector_count : 256;
        hdc->buf_pos = 0;
        hdc->writing = true;
        /* assert DRQ and wait for the host to supply the first sector; no
         * interrupt until a sector has been taken */
        hdc->status = ATA_SR_DRDY | ATA_SR_DSC | ATA_SR_DRQ;
        break;

    case ATA_CMD_VERIFY:
    case ATA_CMD_VERIFY_NR:
        hdc->status = ATA_STATUS_IDLE;
        hdc_irq(hdc, pc);
        break;

    case ATA_CMD_IDENTIFY:
        hdc_build_identify(hdc, d);
        hdc->buf_pos = 0;
        hdc->sectors_left = 1;
        hdc->status = ATA_SR_DRDY | ATA_SR_DSC | ATA_SR_DRQ;
        hdc_irq(hdc, pc);
        break;

    case ATA_CMD_INIT_PARAMS:
        /* host declares the translation geometry it will address with */
        d->cur_sectors = hdc->sector_count;
        d->cur_heads = (hdc->drive_head & 0x0F) + 1;
        hdc->status = ATA_STATUS_IDLE;
        hdc_irq(hdc, pc);
        break;

    case ATA_CMD_DIAGNOSTIC:
        hdc->error = 0x01;              /* no fault detected */
        hdc->status = ATA_STATUS_IDLE;
        hdc_irq(hdc, pc);
        break;

    case ATA_CMD_SET_FEATURES:
        hdc->status = ATA_STATUS_IDLE;
        hdc_irq(hdc, pc);
        break;

    default:
        hdc_abort(hdc, pc);
        break;
    }
}

/* ------------------------------------------------------------------ */
/* I/O ports                                                           */
/* ------------------------------------------------------------------ */

static uint8_t hdc_read(idealpc_t *pc, uint16_t port)
{
    hdc_t *hdc = &pc->hdc;
    hdc_drive_t *d = &hdc->drive[hdc->sel];

    switch (port) {
    case 0x1F0:
        return hdc_pio_read_byte(pc);
    case 0x1F1:
        return hdc->error;
    case 0x1F2:
        return hdc->sector_count;
    case 0x1F3:
        return hdc->sector_num;
    case 0x1F4:
        return hdc->cyl_lo;
    case 0x1F5:
        return hdc->cyl_hi;
    case 0x1F6:
        return hdc->drive_head;
    case 0x1F7: {
        /* reading the status register acknowledges a pending interrupt */
        pic_lower(pc, 14);
        uint8_t st = d->present ? hdc->status : 0x00;
        if (pc->debug & DBG_HDC) {
            static uint8_t last = 0xAA;
            if (st != last) {
                fprintf(stderr, "HDC: status 1F7=%02X (drv %d present=%d)\n",
                    st, hdc->sel, d->present);
                last = st;
            }
        }
        return st;
    }
    }
    return 0xFF;
}

static void hdc_write(idealpc_t *pc, uint16_t port, uint8_t val)
{
    hdc_t *hdc = &pc->hdc;

    switch (port) {
    case 0x1F0:
        hdc_pio_write_byte(pc, val);
        break;
    case 0x1F1:
        hdc->features = val;
        break;
    case 0x1F2:
        hdc->sector_count = val;
        break;
    case 0x1F3:
        hdc->sector_num = val;
        break;
    case 0x1F4:
        hdc->cyl_lo = val;
        break;
    case 0x1F5:
        hdc->cyl_hi = val;
        break;
    case 0x1F6:
        hdc->drive_head = val;
        hdc->sel = (val >> 4) & 1;
        break;
    case 0x1F7:
        hdc_command(pc, val);
        break;
    }
}

/* Control block at 3F6h: alternate status (read), device control (write). */
static uint8_t hdc_ctrl_read(idealpc_t *pc, uint16_t port)
{
    hdc_t *hdc = &pc->hdc;
    hdc_drive_t *d = &hdc->drive[hdc->sel];
    if (port == 0x3F6)
        return d->present ? hdc->status : 0x00;  /* no IRQ acknowledge here */
    return 0xFF;
}

static void hdc_ctrl_write(idealpc_t *pc, uint16_t port, uint8_t val)
{
    hdc_t *hdc = &pc->hdc;
    if (port != 0x3F6)
        return;

    bool was_reset = (hdc->control & ATA_CTL_SRST) != 0;
    if (pc->debug & DBG_HDC)
        fprintf(stderr, "HDC: ctrl 3F6=%02X (nIEN=%d SRST=%d)\n", val,
            (val & ATA_CTL_NIEN) != 0, (val & ATA_CTL_SRST) != 0);
    hdc->control = val;

    if ((val & ATA_CTL_SRST) && !was_reset) {
        /* entering software reset: assert busy while it runs */
        hdc->buf_pos = 0;
        hdc->sectors_left = 0;
        hdc->writing = false;
        hdc->status = ATA_SR_BSY;
    } else if (!(val & ATA_CTL_SRST) && was_reset) {
        /* leaving reset: present the ATA signature and come ready */
        hdc->error = 0x01;
        hdc->sector_count = 0x01;
        hdc->sector_num = 0x01;
        hdc->cyl_lo = 0x00;
        hdc->cyl_hi = 0x00;
        hdc->status = ATA_STATUS_IDLE;
    }
}

/* ------------------------------------------------------------------ */
/* Lifecycle                                                           */
/* ------------------------------------------------------------------ */

void hdc_init(hdc_t *hdc, idealpc_t *pc)
{
    memset(hdc, 0, sizeof(*hdc));
    for (int i = 0; i < HDC_MAX_DRIVES; i++)
        hdc->drive[i].fd = -1;
    hdc->status = ATA_STATUS_IDLE;

    /* data port takes word access as a unit; the rest of the task file is
     * byte wide. The control block sits at 3F6h. */
    bus_register_io16(&pc->bus, 0x1F0, 1, hdc_read, hdc_write,
        hdc_data_read16, hdc_data_write16);
    bus_register_io(&pc->bus, 0x1F1, 7, hdc_read, hdc_write);
    bus_register_io(&pc->bus, 0x3F6, 1, hdc_ctrl_read, hdc_ctrl_write);
}

void hdc_cleanup(hdc_t *hdc)
{
    for (int i = 0; i < HDC_MAX_DRIVES; i++) {
        free(hdc->drive[i].data);
        hdc->drive[i].data = NULL;
        if (hdc->drive[i].fd >= 0) {
            close(hdc->drive[i].fd);
            hdc->drive[i].fd = -1;
        }
    }
}

int hdc_attach(hdc_t *hdc, int drive, const char *path)
{
    if (drive < 0 || drive >= HDC_MAX_DRIVES)
        return -1;

    int fd = open(path, O_RDWR);
    if (fd < 0) {
        fprintf(stderr, "idealpc: cannot open hard disk image: %s\n", path);
        return -1;
    }

    off_t sz = lseek(fd, 0, SEEK_END);
    if (sz <= 0 || (sz % HDC_SECTOR_SIZE) != 0) {
        fprintf(stderr, "idealpc: hard disk image size must be a nonzero "
            "multiple of %d bytes: %s\n", HDC_SECTOR_SIZE, path);
        close(fd);
        return -1;
    }

    uint8_t *data = malloc(sz);
    if (!data) {
        close(fd);
        return -1;
    }
    if (pread(fd, data, sz, 0) != sz) {
        fprintf(stderr, "idealpc: short read on hard disk image: %s\n", path);
        free(data);
        close(fd);
        return -1;
    }

    hdc_drive_t *d = &hdc->drive[drive];
    free(d->data);
    if (d->fd >= 0)
        close(d->fd);
    d->data = data;
    d->fd = fd;
    d->size = sz;
    d->total_sectors = (uint32_t)(sz / HDC_SECTOR_SIZE);
    d->present = true;
    hdc_detect_geometry(d);

    fprintf(stderr, "idealpc: attached hard disk %s (%lld bytes, %d/%d/%d)\n",
        path, (long long)sz, d->cylinders, d->heads, d->sectors);
    return 0;
}
