/* hgc.c - Hercules Graphics Card emulation and SDL3 rendering */
#include "hgc.h"
#include "font8x8.h"
#include <string.h>

/* Default amber phosphor. RGBA bytes R,G,B,A (SDL_PIXELFORMAT_RGBA32). */
#define RGBA(r, g, b) (((uint32_t)(r)) | ((uint32_t)(g) << 8) | \
    ((uint32_t)(b) << 16) | ((uint32_t)0xFF << 24))

void hgc_reset(struct hgc *h)
{
    memset(h->crtc_reg, 0, sizeof(h->crtc_reg));
    h->crtc_index = 0;
    h->mode = 0;
    h->config = 0;
    h->status_tick = 0;
    /* The phosphor is the monitor's, independent of MDA vs Hercules. */
    switch (h->phosphor) {
    case HGC_PHOSPHOR_GREEN:
        h->on_color = RGBA(0x33, 0xFF, 0x33);
        break;
    case HGC_PHOSPHOR_WHITE:
        h->on_color = RGBA(0xE8, 0xE8, 0xE0);   /* warm paperwhite */
        break;
    default:
        h->on_color = RGBA(0xFF, 0xB0, 0x00);   /* amber */
        break;
    }
    h->off_color = RGBA(0x00, 0x00, 0x00);
    /* normal (non-intense) text is a dimmer shade of the same phosphor */
    {
        uint8_t r = h->on_color & 0xFF;
        uint8_t g = (h->on_color >> 8) & 0xFF;
        uint8_t b = (h->on_color >> 16) & 0xFF;
        h->dim_color = RGBA(r * 2 / 3, g * 2 / 3, b * 2 / 3);
    }
    h->blink_phase = 0;
}

/* ------------------------------------------------------------------ */
/* I/O ports                                                           */
/* ------------------------------------------------------------------ */

void hgc_crtc_select(struct hgc *h, uint8_t val)
{
    h->crtc_index = val & 0x1F;
}

uint8_t hgc_crtc_read(struct hgc *h)
{
    if (h->crtc_index < 18)
        return h->crtc_reg[h->crtc_index];
    return 0;
}

void hgc_crtc_write(struct hgc *h, uint8_t val)
{
    if (h->crtc_index < 18)
        h->crtc_reg[h->crtc_index] = val;
}

void hgc_mode_write(struct hgc *h, uint8_t val)
{
    /* The config register gates graphics mode and page 1. */
    if (!(h->config & HGC_CONFIG_GRAPHICS))
        val &= ~HGC_MODE_GRAPHICS;
    if (!(h->config & HGC_CONFIG_PAGE1))
        val &= ~HGC_MODE_PAGE1;
    h->mode = val;
}

void hgc_config_write(struct hgc *h, uint8_t val)
{
    /* An MDA has no configuration register, so graphics can never be unlocked. */
    if (h->mda)
        return;
    h->config = val;
}

uint8_t hgc_status_read(struct hgc *h)
{
    /*
     * Software polls this register to find retrace, both to avoid snow and
     * to time delays. Without a cycle-accurate CRTC we synthesize a plausible
     * signal: bit 0 (horizontal dot clock / retrace) toggles quickly and
     * bit 7 (vertical retrace) toggles slowly, so a poll loop always makes
     * progress. Bit 3 mirrors the current video dot for the same reason.
     */
    h->status_tick++;
    uint8_t status = 0x00;
    if (h->status_tick & 1)
        status |= 0x01;             /* horizontal retrace */
    if (h->status_tick & 0x08)
        status |= 0x08;             /* video dot */
    /* Only Hercules drives bit 7 (vertical retrace); on an MDA it stays 0, and
     * software uses that difference to detect which card is present. */
    if (!h->mda && (h->status_tick & 0xFF) >= 0xF0)
        status |= 0x80;             /* vertical retrace */
    return status;
}

/* ------------------------------------------------------------------ */
/* Rendering                                                           */
/* ------------------------------------------------------------------ */

/* Fill the whole framebuffer with the off color. */
static void fb_clear(struct hgc *h)
{
    for (int i = 0; i < HGC_FB_W * HGC_FB_H; i++)
        h->fb[i] = h->off_color;
}

/*
 * 720x348 graphics. The Hercules frame buffer interleaves four scanline
 * banks of 8 KB within a 32 KB page. For scanline y the bytes start at
 * (y & 3) * 0x2000 + (y >> 2) * 90, 90 bytes giving the 720 pixels of a row.
 */
static void render_gfx(struct hgc *h, const uint8_t *vram)
{
    uint32_t page = (h->mode & HGC_MODE_PAGE1) ? 0x8000 : 0x0000;

    for (int y = 0; y < HGC_GFX_H; y++) {
        uint32_t row = page + (uint32_t)(y & 3) * 0x2000 + (uint32_t)(y >> 2) * 90;
        uint32_t *out = &h->fb[y * HGC_FB_W];
        for (int x = 0; x < HGC_GFX_W; x += 8) {
            uint8_t byte = vram[row + (x >> 3)];
            for (int bit = 0; bit < 8; bit++)
                out[x + bit] = (byte & (0x80 >> bit)) ? h->on_color
                                                      : h->off_color;
        }
    }
}

/*
 * 80x25 text in 9x14 cells. The 8x8 font is scaled vertically to 14 rows.
 * The ninth pixel column repeats column eight for the line-drawing glyphs
 * (C0h-DFh) and is background elsewhere, as on the real MDA/Hercules.
 */
static void render_text(struct hgc *h, const uint8_t *vram)
{
    uint16_t cursor_pos = ((uint16_t)h->crtc_reg[14] << 8) | h->crtc_reg[15];
    uint8_t cursor_start = h->crtc_reg[10] & 0x1F;
    uint8_t cursor_end = h->crtc_reg[11] & 0x1F;
    bool cursor_on = !(h->crtc_reg[10] & 0x20);
    /* CRTC start address (regs 12/13), a character offset: scanout begins here,
     * so a program can scroll or page the text window through video memory. The
     * cursor-location registers are an absolute character address, matched
     * against each cell's address below. */
    uint16_t start = ((uint16_t)h->crtc_reg[12] << 8) | h->crtc_reg[13];

    for (int cy = 0; cy < HGC_TEXT_ROWS; cy++) {
        for (int cx = 0; cx < HGC_TEXT_COLS; cx++) {
            uint16_t cell = (uint16_t)(start + cy * HGC_TEXT_COLS + cx);
            uint32_t addr = ((uint32_t)cell * 2) & (HGC_VRAM_SIZE - 1);
            uint8_t ch = vram[addr];
            uint8_t attr = vram[addr + 1];

            /*
             * MDA attribute decode. The foreground field (bits 0-2) is dark
             * (000), underlined (001) or lit (111); the background field (bits
             * 4-6) is dark or lit (111 = reverse video). Bit 3 is the intensity
             * bit (a brighter foreground), and bit 7, when blink is enabled in
             * the mode register, blinks the foreground. A dark foreground on a
             * dark background is a blank cell, which this decode produces on its
             * own without a special case.
             */
            uint8_t fgfield = attr & 0x07;
            uint8_t bgfield = (attr >> 4) & 0x07;
            bool intense = (attr & 0x08) != 0;
            bool blink = (h->mode & HGC_MODE_BLINK) && (attr & 0x80);
            uint32_t lit = intense ? h->on_color : h->dim_color;

            uint32_t fg, bg;
            if (bgfield == 0x07) {          /* reverse video */
                fg = h->off_color;
                bg = h->on_color;
            } else {
                bg = h->off_color;
                fg = (fgfield == 0x00) ? h->off_color : lit;
            }
            /* a blinking cell drops its foreground to the background on the off
             * half of the blink cycle */
            if (blink && !(h->blink_phase & 0x10))
                fg = bg;

            const uint8_t *glyph = &font8x8[ch * 8];
            for (int y = 0; y < HGC_CELL_H; y++) {
                uint8_t bits = glyph[y * 8 / HGC_CELL_H];
                if ((attr & 0x07) == 0x01 && y == HGC_CELL_H - 1)
                    bits = 0xFF;    /* underline on the bottom row */

                int py = cy * HGC_CELL_H + y;
                uint32_t *out = &h->fb[py * HGC_FB_W + cx * HGC_CELL_W];
                for (int x = 0; x < 8; x++)
                    out[x] = (bits & (0x80 >> x)) ? fg : bg;

                /* ninth column */
                uint32_t c9 = bg;
                if (ch >= 0xC0 && ch <= 0xDF)
                    c9 = (bits & 0x01) ? fg : bg;
                out[8] = c9;
            }

            if (cursor_on && cell == cursor_pos) {
                for (int y = cursor_start; y <= cursor_end && y < HGC_CELL_H; y++) {
                    int py = cy * HGC_CELL_H + y;
                    uint32_t *out = &h->fb[py * HGC_FB_W + cx * HGC_CELL_W];
                    for (int x = 0; x < HGC_CELL_W; x++)
                        out[x] = fg;
                }
            }
        }
    }
}

/*
 * Draw a small floppy drive activity light in the lower-right corner. A real
 * PC lights the drive LED while the motor spins, so this comes on during disk
 * access and goes dark when idle. It overlays the image only while active, so
 * an idle display stays clean.
 */
static void draw_disk_led(struct hgc *h)
{
    const int cx = HGC_FB_W - 12, cy = HGC_FB_H - 11, r = 6;
    uint32_t lit = RGBA(0xFF, 0x30, 0x10);  /* red LED */
    for (int dy = -r; dy <= r; dy++) {
        int py = cy + dy;
        if (py < 0 || py >= HGC_FB_H)
            continue;
        for (int dx = -r; dx <= r; dx++) {
            int px = cx + dx;
            if (px < 0 || px >= HGC_FB_W)
                continue;
            if (dx * dx + dy * dy <= r * r)
                h->fb[py * HGC_FB_W + px] = lit;
        }
    }
}

void hgc_render(struct hgc *h, const uint8_t *vram)
{
    h->blink_phase++;

    if (!(h->mode & HGC_MODE_ENABLE)) {
        fb_clear(h);
    } else if (h->mode & HGC_MODE_GRAPHICS) {
        /* graphics leaves rows 348-349 of the text-sized buffer unused */
        fb_clear(h);
        render_gfx(h, vram);
    } else {
        render_text(h, vram);
    }

    if (h->disk_active)
        draw_disk_led(h);

    vout_present(&h->out, h->fb);
}

/* ------------------------------------------------------------------ */
/* SDL3 lifecycle                                                      */
/* ------------------------------------------------------------------ */

int hgc_open(struct hgc *h, const char *title)
{
    /* Open at 2x so the 720x350 image is comfortable on a modern display. */
    return vout_open(&h->out, title, HGC_FB_W, HGC_FB_H,
        HGC_FB_W * 2, HGC_FB_H * 2);
}

void hgc_close(struct hgc *h)
{
    vout_close(&h->out);
}
