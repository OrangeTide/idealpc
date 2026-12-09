/* fdc.h - NEC 765 floppy disk controller for idealpc
 *
 * Models the NEC 765 / Intel 8272A controller the PC/AT uses for its floppy
 * drives at ports 3F0h-3F7h. Transfers move through DMA channel 2. The disk
 * image is a flat sector dump; geometry is inferred from its size, covering the
 * IBM standard formats plus the extended FDFORMAT and DMF layouts (up to 21
 * sectors per track and 82 cylinders). fdc_set_geometry overrides the inferred
 * value for an image whose size does not identify it.
 */
#ifndef FDC_H
#define FDC_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

struct idealpc;

#define FDC_SECTOR_SIZE     512
#define FDC_MAX_DRIVES      2

typedef struct {
    uint8_t *data;          /* disk image data */
    size_t size;            /* image size in bytes */
    int cylinders;
    int heads;
    int sectors;            /* sectors per track */
    bool write_protect;
    bool inserted;
} fdc_drive_t;

/* command phases of the 765 handshake */
enum {
    FDC_PHASE_IDLE,
    FDC_PHASE_COMMAND,
    FDC_PHASE_EXEC,
    FDC_PHASE_RESULT,
};

typedef struct fdc {
    fdc_drive_t drive[FDC_MAX_DRIVES];

    uint8_t msr;            /* main status register (3F4h) */
    uint8_t dor;            /* digital output register (3F2h) */
    uint8_t st[4];          /* status registers ST0-ST3 */
    int phase;
    int selected_drive;

    uint8_t cmd_buf[16];    /* command bytes */
    int cmd_len;
    int cmd_pos;

    uint8_t result_buf[16]; /* result bytes */
    int result_len;
    int result_pos;

    uint8_t dma_buf[FDC_SECTOR_SIZE * 36];  /* one track at most */
    int dma_pos;
    int dma_len;

    uint8_t cur_cyl[FDC_MAX_DRIVES];        /* head position per drive */

    bool irq_pending;
    bool dma_mode;          /* true = DMA, false = PIO */
} fdc_t;

void fdc_init(fdc_t *fdc, struct idealpc *pc);
int fdc_load_image(fdc_t *fdc, int drive, const char *path);
int fdc_load_image_mem(fdc_t *fdc, int drive, uint8_t *data, size_t size);

/* Override the inferred geometry for a loaded image (cylinders, heads 1 or 2,
 * sectors per track). Returns 0, or -1 for a bad drive or parameter. */
int fdc_set_geometry(fdc_t *fdc, int drive, int cyl, int heads, int sectors);

/* Resolve a named format ("dmf", "360k", "1.44m", ...) to a geometry. Returns
 * 0 and fills the non-NULL outputs on a match, or -1 for an unknown name. */
int fdc_format_geometry(const char *name, int *cyl, int *heads, int *sectors);
void fdc_tick(fdc_t *fdc, struct idealpc *pc);

#endif /* FDC_H */
