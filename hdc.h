/* hdc.h - AT task-file (WD1003 / ATA) hard disk controller for idealpc
 *
 * Models the fixed-disk controller the PC/AT drives through INT 13h: the
 * task-file registers at 1F0h-1F7h and the control block at 3F6h. The 5170 AT
 * shipped a WD1003 MFM controller whose register interface ATA was defined to
 * match, so the system BIOS already programs 1F0h with no option ROM. The
 * backing store is a flat sector image; writes are flushed through to the file
 * so changes persist across runs. Transfers use the PIO data port with the
 * BSY/DRQ handshake, interrupting on IRQ14.
 */
#ifndef HDC_H
#define HDC_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

struct idealpc;

#define HDC_SECTOR_SIZE     512
#define HDC_MAX_DRIVES      2

typedef struct {
    uint8_t *data;          /* whole image, mirrored in memory for reads */
    int fd;                 /* backing file, kept open for write-through */
    size_t size;            /* image size in bytes */
    uint32_t total_sectors; /* size / 512 */

    /* native geometry, derived from the image size */
    int cylinders;
    int heads;
    int sectors;            /* sectors per track */

    /* current translation geometry, set by INITIALIZE DEVICE PARAMETERS */
    int cur_heads;
    int cur_sectors;

    bool present;
} hdc_drive_t;

typedef struct hdc {
    hdc_drive_t drive[HDC_MAX_DRIVES];

    /* task-file registers (1F1h-1F7h) */
    uint8_t features;       /* 1F1h write */
    uint8_t error;          /* 1F1h read */
    uint8_t sector_count;   /* 1F2h */
    uint8_t sector_num;     /* 1F3h: LBA bits 0-7 / sector number */
    uint8_t cyl_lo;         /* 1F4h: LBA bits 8-15 / cylinder low */
    uint8_t cyl_hi;         /* 1F5h: LBA bits 16-23 / cylinder high */
    uint8_t drive_head;     /* 1F6h: drive select, head / LBA 24-27, LBA bit */
    uint8_t status;         /* 1F7h read */
    uint8_t control;        /* 3F6h write: device control (nIEN, SRST) */

    int sel;                /* selected drive, from drive_head bit 4 */

    /* PIO data transfer buffer (one sector, refilled per sector) */
    uint8_t buf[HDC_SECTOR_SIZE];
    int buf_pos;            /* byte offset into buf */
    int sectors_left;       /* sectors remaining in the transfer */
    uint32_t cur_lba;       /* LBA of the sector in buf */
    bool writing;           /* true: host is filling buf for a WRITE */
} hdc_t;

void hdc_init(hdc_t *hdc, struct idealpc *pc);
void hdc_cleanup(hdc_t *hdc);

/* Attach a flat image to drive 0 (C:) or 1 (D:), opened read-write so writes
 * persist. Returns 0 on success, -1 on failure. */
int hdc_attach(hdc_t *hdc, int drive, const char *path);

#endif /* HDC_H */
