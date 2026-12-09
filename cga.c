/* cga.c - IBM Color Graphics Adapter emulation and SDL3 rendering */
#include "cga.h"
#include "font8x8.h"
#include <string.h>

/*
 * CGA RGBI palette, 16 colours, as SDL_PIXELFORMAT_RGBA32 (bytes R,G,B,A).
 * Entry 6 is the dark-yellow "brown" the CGA produces instead of plain
 * dark yellow.
 */
static const uint32_t cga_palette[16] = {
    0xFF000000, /*  0 black        */
    0xFFAA0000, /*  1 blue         */
    0xFF00AA00, /*  2 green        */
    0xFFAAAA00, /*  3 cyan         */
    0xFF0000AA, /*  4 red          */
    0xFFAA00AA, /*  5 magenta      */
    0xFF0055AA, /*  6 brown        */
    0xFFAAAAAA, /*  7 light gray   */
    0xFF555555, /*  8 dark gray    */
    0xFFFF5555, /*  9 light blue   */
    0xFF55FF55, /* 10 light green  */
    0xFFFFFF55, /* 11 light cyan   */
    0xFF5555FF, /* 12 light red    */
    0xFFFF55FF, /* 13 light magenta*/
    0xFF55FFFF, /* 14 yellow       */
    0xFFFFFFFF, /* 15 white        */
};

/* The 320x200 four-colour palettes. Entry 0 is the programmable background;
 * entries 1-3 come from the selected palette (and the intensity bit shifts them
 * to the bright half). The colour-select palette bit picks palette 0 or 1; the
 * mode-control monochrome (BW) bit overrides both with the third palette, which
 * is BIOS mode 5 (cyan/red/white) and is what distinguishes mode 4 from mode 5. */
static const int cga_gfx_pal[3][4] = {
    { 0, 2, 4, 6 },     /* palette 0: bg, green, red, brown */
    { 0, 3, 5, 7 },     /* palette 1: bg, cyan, magenta, light gray/white */
    { 0, 3, 4, 7 },     /* BW (mode 5): bg, cyan, red, light gray/white */
};

void cga_reset(struct cga *c)
{
    memset(c->crtc_reg, 0, sizeof(c->crtc_reg));
    c->crtc_index = 0;
    c->mode = 0;
    c->color = 0;
    c->status_tick = 0;
    c->blink_phase = 0;
}

/* ------------------------------------------------------------------ */
/* I/O ports                                                           */
/* ------------------------------------------------------------------ */

void cga_crtc_select(struct cga *c, uint8_t val)
{
    c->crtc_index = val & 0x1F;
}

uint8_t cga_crtc_read(struct cga *c)
{
    if (c->crtc_index < 18)
        return c->crtc_reg[c->crtc_index];
    return 0;
}

void cga_crtc_write(struct cga *c, uint8_t val)
{
    if (c->crtc_index < 18)
        c->crtc_reg[c->crtc_index] = val;
}

void cga_mode_write(struct cga *c, uint8_t val)
{
    c->mode = val;
}

void cga_color_write(struct cga *c, uint8_t val)
{
    c->color = val;
}

uint8_t cga_status_read(struct cga *c)
{
    /*
     * Software polls this register to find the retrace windows, both to time
     * writes that avoid snow and to wait for vertical retrace. Without a
     * cycle-accurate CRTC we synthesize a plausible signal: bit 0 (display
     * enable / horizontal blank) toggles quickly and bit 3 (vertical retrace)
     * toggles slowly, so any poll loop makes progress. On the CGA bit 0 is set
     * when the display is NOT in the active region, which is the window during
     * which software may safely touch video RAM.
     */
    c->status_tick++;
    uint8_t status = 0x00;
    if (c->status_tick & 1)
        status |= 0x01;             /* display enable / horizontal blank */
    if ((c->status_tick & 0x0F) == 0)
        status |= 0x08;             /* vertical retrace */
    return status;
}

/* ------------------------------------------------------------------ */
/* Rendering                                                           */
/* ------------------------------------------------------------------ */

static void fb_clear(struct cga *c)
{
    for (int i = 0; i < CGA_FB_W * CGA_FB_H; i++)
        c->fb[i] = cga_palette[0];
}

/* Write one logical CGA pixel. In the 40-column text and 320x200 graphics
 * modes a logical pixel is two framebuffer pixels wide. */
static inline void put_px(struct cga *c, int lx, int y, int dbl, uint32_t rgba)
{
    int px = dbl ? lx * 2 : lx;
    uint32_t *row = &c->fb[y * CGA_FB_W + px];
    row[0] = rgba;
    if (dbl)
        row[1] = rgba;
}

/*
 * Text mode: 80x25 or 40x25 colour cells in the standard 8x8 font. Each cell
 * is a character byte and an attribute byte (fg in the low nibble, bg in the
 * high nibble). With blink enabled, attribute bit 7 blinks the cell and the
 * background drops to the low three bits.
 */
static void render_text(struct cga *c, const uint8_t *vram)
{
    int cols = (c->mode & CGA_MODE_80COL) ? 80 : 40;
    int dbl = (cols == 40);
    uint16_t start_addr = ((uint16_t)c->crtc_reg[12] << 8) | c->crtc_reg[13];

    uint16_t cursor_pos = ((uint16_t)c->crtc_reg[14] << 8) | c->crtc_reg[15];
    uint8_t cursor_start = c->crtc_reg[10] & 0x1F;
    uint8_t cursor_end = c->crtc_reg[11] & 0x1F;
    bool cursor_on = !(c->crtc_reg[10] & 0x20);
    bool blink_off = (c->mode & CGA_MODE_BLINK) && !(c->blink_phase & 0x10);

    for (int row = 0; row < CGA_TEXT_ROWS; row++) {
        for (int col = 0; col < cols; col++) {
            uint16_t off = ((start_addr + row * cols + col) * 2) & CGA_VRAM_MASK;
            uint8_t ch = vram[off];
            uint8_t attr = vram[off + 1];

            uint8_t fg = attr & 0x0F;
            uint8_t bg = (attr >> 4) & 0x0F;
            if (c->mode & CGA_MODE_BLINK) {
                bg = (attr >> 4) & 0x07;        /* bit 7 is blink, not bg */
                if ((attr & 0x80) && blink_off)
                    fg = bg;                    /* hide the glyph this phase */
            }

            const uint8_t *glyph = &font8x8[ch * 8];
            for (int y = 0; y < CGA_CELL_H; y++) {
                uint8_t bits = glyph[y];
                int py = row * CGA_CELL_H + y;
                for (int x = 0; x < 8; x++)
                    put_px(c, col * 8 + x, py, dbl,
                           cga_palette[(bits & (0x80 >> x)) ? fg : bg]);
            }

            if (cursor_on &&
                (start_addr + row * cols + col) == cursor_pos) {
                for (int y = cursor_start;
                     y <= cursor_end && y < CGA_CELL_H; y++) {
                    int py = row * CGA_CELL_H + y;
                    for (int x = 0; x < 8; x++)
                        put_px(c, col * 8 + x, py, dbl, cga_palette[fg]);
                }
            }
        }
    }
}

/*
 * 320x200 four-colour graphics. Even scanlines live in the first 8 KB bank,
 * odd in the second; each row is 80 bytes of four 2-bit pixels. The four
 * palette entries are the programmable background and three colours chosen by
 * the colour-select register.
 */
static void render_320(struct cga *c, const uint8_t *vram)
{
    /* the monochrome (BW) bit selects mode 5's palette over the colour-select
     * palette bit, which is why mode 4 and mode 5 differ */
    int pal_idx = (c->mode & CGA_MODE_BW) ? 2
                : (c->color & CGA_COLOR_PALETTE) ? 1 : 0;
    bool intense = (c->color & CGA_COLOR_INTENSE) != 0;
    uint8_t pal[4];
    pal[0] = c->color & CGA_COLOR_BG;
    for (int i = 1; i < 4; i++)
        pal[i] = cga_gfx_pal[pal_idx][i] + (intense ? 8 : 0);

    uint16_t start_addr = ((uint16_t)c->crtc_reg[12] << 8) | c->crtc_reg[13];

    for (int y = 0; y < CGA_FB_H; y++) {
        uint32_t bank = (y & 1) ? 0x2000 : 0;
        uint32_t line = (uint32_t)start_addr * 2 + (uint32_t)(y >> 1) * 80;
        for (int x = 0; x < 320; x += 4) {
            uint16_t o = (line + (x >> 2)) & 0x1FFF;
            uint8_t byte = vram[bank + o];
            for (int px = 0; px < 4; px++) {
                int idx = (byte >> (6 - px * 2)) & 3;
                put_px(c, x + px, y, 1, cga_palette[pal[idx]]);
            }
        }
    }
}

/*
 * 640x200 two-colour graphics. Same even/odd bank interleave as the 320x200
 * mode, eight 1-bit pixels per byte. The foreground colour comes from the
 * colour-select register; the background is black.
 */
static void render_640(struct cga *c, const uint8_t *vram)
{
    uint32_t fg = cga_palette[c->color & 0x0F];
    uint32_t bg = cga_palette[0];
    uint16_t start_addr = ((uint16_t)c->crtc_reg[12] << 8) | c->crtc_reg[13];

    for (int y = 0; y < CGA_FB_H; y++) {
        uint32_t bank = (y & 1) ? 0x2000 : 0;
        uint32_t line = (uint32_t)start_addr * 2 + (uint32_t)(y >> 1) * 80;
        for (int x = 0; x < 640; x += 8) {
            uint16_t o = (line + (x >> 3)) & 0x1FFF;
            uint8_t byte = vram[bank + o];
            for (int px = 0; px < 8; px++)
                c->fb[y * CGA_FB_W + x + px] =
                    (byte & (0x80 >> px)) ? fg : bg;
        }
    }
}

/* A small red floppy drive activity light in the lower-right corner, lit while
 * a drive motor spins. It overlays the image only while active. */
static void draw_disk_led(struct cga *c)
{
    const int cx = CGA_FB_W - 10, cy = CGA_FB_H - 9, r = 5;
    uint32_t lit = 0xFF1030FF;  /* R,G,B,A = FF,30,10,FF -> red */
    for (int dy = -r; dy <= r; dy++) {
        int py = cy + dy;
        if (py < 0 || py >= CGA_FB_H)
            continue;
        for (int dx = -r; dx <= r; dx++) {
            int px = cx + dx;
            if (px < 0 || px >= CGA_FB_W)
                continue;
            if (dx * dx + dy * dy <= r * r)
                c->fb[py * CGA_FB_W + px] = lit;
        }
    }
}

void cga_render(struct cga *c, const uint8_t *vram)
{
    c->blink_phase++;

    if (!(c->mode & CGA_MODE_ENABLE)) {
        fb_clear(c);
    } else if (c->mode & CGA_MODE_GRAPHICS) {
        if (c->mode & CGA_MODE_HIRES)
            render_640(c, vram);
        else
            render_320(c, vram);
    } else {
        render_text(c, vram);
    }

    if (c->disk_active)
        draw_disk_led(c);

    vout_present(&c->out, c->fb);
}

/* ------------------------------------------------------------------ */
/* SDL3 lifecycle                                                      */
/* ------------------------------------------------------------------ */

int cga_open(struct cga *c, const char *title)
{
    /* Open at 2x height so the 640x200 image (2:1 pixels) is a comfortable
     * ~4:3 window on a modern display. */
    return vout_open(&c->out, title, CGA_FB_W, CGA_FB_H,
        CGA_FB_W, CGA_FB_H * 2);
}

void cga_close(struct cga *c)
{
    vout_close(&c->out);
}
