/* cga.h - IBM Color Graphics Adapter display, rendered with SDL3
 *
 * A standalone module in the same shape as hgc.c: it owns the CGA register
 * state, the SDL3 window/renderer/texture, and an RGBA framebuffer. It does
 * not depend on the rest of the machine. The caller hands it a pointer to the
 * 16 KB video RAM window (physical B8000h) at render time and forwards the
 * 3Dxh I/O port accesses. All machine glue lives in the caller (idealpc.c).
 *
 * Modes rendered: 40x25 and 80x25 colour text, 320x200 four-colour graphics,
 * and 640x200 two-colour graphics. Every mode is drawn into a fixed 640x200
 * RGBA framebuffer; the 40-column text and 320x200 modes double horizontally.
 */
#ifndef CGA_H
#define CGA_H

#include <stdint.h>
#include <stdbool.h>

#include "vout.h"

/* Video RAM window the card decodes: B8000h, 16 KB. */
#define CGA_VRAM_BASE   0xB8000
#define CGA_VRAM_SIZE   0x4000
#define CGA_VRAM_MASK   0x3FFF

/* Fixed framebuffer geometry. 80x25 text at 8x8 cells and 640x200 graphics
 * both fill this; 40-column text and 320x200 graphics double in width. */
#define CGA_FB_W        640
#define CGA_FB_H        200
#define CGA_TEXT_ROWS   25
#define CGA_CELL_H      8

/* I/O ports (colour 3Dxh block). */
#define CGA_PORT_CRTC_INDEX 0x3D4
#define CGA_PORT_CRTC_DATA  0x3D5
#define CGA_PORT_MODE       0x3D8
#define CGA_PORT_COLOR      0x3D9
#define CGA_PORT_STATUS     0x3DA

/* Mode control register (3D8h) bits. */
#define CGA_MODE_80COL      0x01    /* 1 = 80-col text, 0 = 40-col text */
#define CGA_MODE_GRAPHICS   0x02    /* 1 = graphics, 0 = text */
#define CGA_MODE_BW         0x04    /* 1 = monochrome (no colour burst) */
#define CGA_MODE_ENABLE     0x08    /* video output enable */
#define CGA_MODE_HIRES      0x10    /* 1 = 640x200 2-colour graphics */
#define CGA_MODE_BLINK      0x20    /* text: attribute bit 7 = blink */

/* Colour select register (3D9h) bits (graphics modes). */
#define CGA_COLOR_BG        0x0F    /* 320x200 background / 640x200 foreground */
#define CGA_COLOR_INTENSE   0x10    /* 320x200: bright palette */
#define CGA_COLOR_PALETTE   0x20    /* 320x200: palette 1 (cyan/magenta/white) */

struct cga {
    /* MC6845 CRTC */
    uint8_t crtc_reg[18];
    uint8_t crtc_index;

    /* card registers */
    uint8_t mode;       /* 3D8h */
    uint8_t color;      /* 3D9h */

    /* status register toggling state (3DAh) */
    uint32_t status_tick;

    /* text blink phase: advanced once per render so blinking cells flash */
    uint32_t blink_phase;

    /* floppy drive activity light: the caller sets this before each render */
    bool disk_active;

    /* SDL3 output (window, renderer, texture, and present path) */
    struct vout out;

    /* RGBA framebuffer, one pixel per element (SDL_PIXELFORMAT_RGBA32) */
    uint32_t fb[CGA_FB_W * CGA_FB_H];
};

/* Reset register state. Does not touch SDL. */
void cga_reset(struct cga *c);

/* Create the SDL3 window, renderer, and streaming texture. Returns 0 on
 * success, -1 on failure (SDL_GetError() has the reason). SDL_Init for the
 * video subsystem is the caller's responsibility. */
int cga_open(struct cga *c, const char *title);

/* Tear down the SDL3 objects. Safe to call on a zeroed or partly opened cga. */
void cga_close(struct cga *c);

/* I/O port handlers. The caller wires these to the 3Dxh ports. */
void cga_crtc_select(struct cga *c, uint8_t val);   /* 3D4h write */
uint8_t cga_crtc_read(struct cga *c);               /* 3D5h read */
void cga_crtc_write(struct cga *c, uint8_t val);    /* 3D5h write */
void cga_mode_write(struct cga *c, uint8_t val);    /* 3D8h write */
void cga_color_write(struct cga *c, uint8_t val);   /* 3D9h write */
uint8_t cga_status_read(struct cga *c);             /* 3DAh read */

/* Decode the current mode from the given 16 KB VRAM window into the
 * framebuffer and present it. vram points at physical B8000h. */
void cga_render(struct cga *c, const uint8_t *vram);

#endif /* CGA_H */
