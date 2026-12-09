/* hgc.h - Hercules Graphics Card display, rendered with SDL3
 *
 * This is a mostly standalone module. It owns the HGC register state, the
 * SDL3 window/renderer/texture, and an RGBA framebuffer. It does not depend
 * on the rest of the machine: the caller hands it a pointer to the 64 KB
 * video RAM window (physical B0000h) at render time, and forwards the I/O
 * port accesses to the small set of functions below. All machine glue lives
 * in the caller (idealpc.c).
 */
#ifndef HGC_H
#define HGC_H

#include <stdint.h>
#include <stdbool.h>

#include "vout.h"

/* Video RAM window the card decodes: B0000h, two 32 KB pages. */
#define HGC_VRAM_BASE   0xB0000
#define HGC_VRAM_SIZE   0x10000

/* Display geometry. Graphics is 720x348; MDA-style text is 80x25 in 9x14
 * cells, which comes to 720x350. The framebuffer is sized for the larger. */
#define HGC_GFX_W       720
#define HGC_GFX_H       348
#define HGC_TEXT_COLS   80
#define HGC_TEXT_ROWS   25
#define HGC_CELL_W      9
#define HGC_CELL_H      14
#define HGC_FB_W        720
#define HGC_FB_H        350

/* I/O ports (monochrome 3Bxh block). */
#define HGC_PORT_CRTC_INDEX 0x3B4
#define HGC_PORT_CRTC_DATA  0x3B5
#define HGC_PORT_MODE       0x3B8
#define HGC_PORT_STATUS     0x3BA
#define HGC_PORT_CONFIG     0x3BF

/* Mode control register (3B8h) bits. */
#define HGC_MODE_GRAPHICS   0x02    /* 0 = text, 1 = 720x348 graphics */
#define HGC_MODE_ENABLE     0x08    /* video output enable */
#define HGC_MODE_BLINK      0x20    /* text blink enable */
#define HGC_MODE_PAGE1      0x80    /* display second 32 KB page */

/* Configuration register (3BFh) bits. */
#define HGC_CONFIG_GRAPHICS 0x01    /* permit graphics mode */
#define HGC_CONFIG_PAGE1    0x02    /* permit page-1 display */

/*
 * Monitor phosphor. This is a property of the attached CRT, not the adapter:
 * IBM shipped the PC/XT/AT with green or amber monochrome monitors
 * interchangeably, and later clones used paperwhite. Any of them works with
 * either an MDA or a Hercules card. Set on the struct before hgc_reset.
 */
enum hgc_phosphor {
    HGC_PHOSPHOR_AMBER = 0,     /* default */
    HGC_PHOSPHOR_GREEN,
    HGC_PHOSPHOR_WHITE,         /* paperwhite */
};

struct hgc {
    /*
     * Act as a plain MDA instead of a Hercules card when set. An MDA is a pure
     * subset: 80x25 text only, no graphics, no configuration register, and no
     * vertical-retrace bit in the status register (which is what lets software
     * tell a Hercules card from an MDA). Set before hgc_reset.
     */
    bool mda;

    /* attached monitor's phosphor colour (see enum above) */
    enum hgc_phosphor phosphor;

    /* MC6845 CRTC */
    uint8_t crtc_reg[18];
    uint8_t crtc_index;

    /* card registers */
    uint8_t mode;       /* 3B8h */
    uint8_t config;     /* 3BFh */

    /* status register toggling state (3BAh) */
    uint32_t status_tick;

    /* monochrome palette, RGBA as SDL_PIXELFORMAT_RGBA32 (bytes R,G,B,A).
     * on_color is the intense (bright) level, dim_color the normal level, and
     * off_color is black. MDA renders normal text dim and the intensity bit
     * bright. */
    uint32_t on_color;
    uint32_t dim_color;
    uint32_t off_color;

    /* text blink phase, advanced once per render so blinking cells flash */
    uint32_t blink_phase;

    /* floppy drive activity light: the caller sets this before each render */
    bool disk_active;

    /* SDL3 output (window, renderer, texture, and present path) */
    struct vout out;

    /* RGBA framebuffer, one pixel per element */
    uint32_t fb[HGC_FB_W * HGC_FB_H];
};

/* Reset register state and choose a phosphor color. Does not touch SDL. */
void hgc_reset(struct hgc *h);

/* Create the SDL3 window, renderer, and streaming texture. Returns 0 on
 * success, -1 on failure (SDL_GetError() has the reason). SDL_Init for the
 * video subsystem is the caller's responsibility. */
int hgc_open(struct hgc *h, const char *title);

/* Tear down the SDL3 objects. Safe to call on a zeroed or partly opened hgc. */
void hgc_close(struct hgc *h);

/* I/O port handlers. The caller wires these to the 3Bxh ports. */
void hgc_crtc_select(struct hgc *h, uint8_t val);   /* 3B4h write */
uint8_t hgc_crtc_read(struct hgc *h);               /* 3B5h read */
void hgc_crtc_write(struct hgc *h, uint8_t val);    /* 3B5h write */
void hgc_mode_write(struct hgc *h, uint8_t val);    /* 3B8h write */
void hgc_config_write(struct hgc *h, uint8_t val);  /* 3BFh write */
uint8_t hgc_status_read(struct hgc *h);             /* 3BAh read */

/* Decode the current mode from the given 64 KB VRAM window into the
 * framebuffer and present it. vram points at physical B0000h. */
void hgc_render(struct hgc *h, const uint8_t *vram);

#endif /* HGC_H */
