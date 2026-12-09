/* egashot.c - render EGA scenes to PNG and assert the pixels
 *
 * The EGA renderer is a pure function from the planes and a per-line state
 * table to an RGBA framebuffer, so a "screenshot" needs no SDL: render into a
 * buffer and write a PNG. Two scenes are produced. "bars" draws the 16 EGA
 * palette colors as vertical bars, checking the planar pixel assembly and the
 * palette. "copper" fills the screen with one colour index and rewrites that
 * palette entry at several scanlines through the register-write journal, so the
 * replay produces horizontal colour bands: the live raster-effect path, drawn.
 *
 * Both scenes assert key pixels, so this runs as a test. Given an output
 * directory argument, it also writes ega_bars.png and ega_copper.png there for
 * visual inspection.
 */
#include "ega.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

static int failures;

static void check(int cond, const char *msg)
{
    printf("%s: %s\n", cond ? "ok" : "FAIL", msg);
    if (!cond)
        failures++;
}

/****************************************************************
 * minimal PNG writer (8-bit RGB, one IDAT), using zlib deflate
 ****************************************************************/

static void put_be32(uint8_t *p, uint32_t v)
{
    p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = (uint8_t)v;
}

static void png_chunk(FILE *f, const char *type, const uint8_t *data,
    uint32_t len)
{
    uint8_t hdr[4];
    put_be32(hdr, len);
    fwrite(hdr, 1, 4, f);
    fwrite(type, 1, 4, f);
    if (len)
        fwrite(data, 1, len, f);
    uLong crc = crc32(0, (const Bytef *)type, 4);
    if (len)
        crc = crc32(crc, data, len);
    uint8_t cb[4];
    put_be32(cb, (uint32_t)crc);
    fwrite(cb, 1, 4, f);
}

static int write_png(const char *path, const uint32_t *rgba, int w, int h)
{
    size_t raw_len = (size_t)h * (1 + (size_t)w * 3);
    uint8_t *raw = malloc(raw_len);
    if (!raw)
        return -1;
    size_t o = 0;
    for (int y = 0; y < h; y++) {
        raw[o++] = 0;                   /* filter: none */
        for (int x = 0; x < w; x++) {
            uint32_t px = rgba[(size_t)y * w + x];
            raw[o++] = (px >> 16) & 0xFF;
            raw[o++] = (px >> 8) & 0xFF;
            raw[o++] = px & 0xFF;
        }
    }

    uLongf clen = compressBound(raw_len);
    uint8_t *comp = malloc(clen);
    if (!comp || compress2(comp, &clen, raw, raw_len, 6) != Z_OK) {
        free(raw);
        free(comp);
        return -1;
    }

    FILE *f = fopen(path, "wb");
    if (!f) {
        free(raw);
        free(comp);
        return -1;
    }
    static const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    fwrite(sig, 1, 8, f);
    uint8_t ihdr[13];
    put_be32(ihdr, (uint32_t)w);
    put_be32(ihdr + 4, (uint32_t)h);
    ihdr[8] = 8;                        /* bit depth */
    ihdr[9] = 2;                        /* color type: RGB */
    ihdr[10] = ihdr[11] = ihdr[12] = 0;
    png_chunk(f, "IHDR", ihdr, 13);
    png_chunk(f, "IDAT", comp, (uint32_t)clen);
    png_chunk(f, "IEND", NULL, 0);
    fclose(f);
    free(raw);
    free(comp);
    return 0;
}

static void maybe_save(const char *dir, const char *name, const uint32_t *fb,
    int w, int h)
{
    if (!dir)
        return;
    char path[4096];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    if (write_png(path, fb, w, h) == 0)
        printf("wrote %s\n", path);
}

/****************************************************************
 * scenes
 ****************************************************************/

#define W 640
#define H 350
#define STRIDE 80                       /* bytes per line (640 / 8) */

/* Set the 8 pixels of one plane byte so a byte-aligned run shows palette index
 * idx. Each plane bit is all-ones or all-zeros for that index bit. */
static void put_index_byte(ega_t *e, uint32_t off, int idx)
{
    for (int p = 0; p < EGA_PLANES; p++)
        e->plane[p][off] = ((idx >> p) & 1) ? 0xFF : 0x00;
}

static uint32_t *g_fb;

int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : NULL;
    static ega_t e;
    /* big enough for the widest/tallest enhanced mode, reused by every scene */
    g_fb = malloc((size_t)EGA_MAX_W * EGA_MAX_H * sizeof(uint32_t));
    if (!g_fb) {
        fprintf(stderr, "egashot: out of memory\n");
        return 1;
    }

    /* ---- scene 1: 16 vertical palette bars ---- */
    ega_reset(&e);
    e.crtc[CRTC_OFFSET] = STRIDE / 2;   /* offset is in words */
    /* a non-split mode programs the line compare to its maximum, as a BIOS mode
     * table does; these full-screen scenes do the same so the split is off */
    e.crtc[0x18] = 0xFF; e.crtc[0x07] |= 0x10;
    for (int y = 0; y < H; y++) {
        for (int bx = 0; bx < STRIDE; bx++) {
            int x = bx * 8;
            int idx = x / 40;           /* 40px per bar -> 16 bars across 640 */
            if (idx > 15)
                idx = 15;
            put_index_byte(&e, (uint32_t)y * STRIDE + bx, idx);
        }
    }
    ega_frame_t f;
    ega_build_frame(&e, &f, W, H);
    ega_render(&e, &f, g_fb);
    maybe_save(dir, "ega_bars.png", g_fb, W, H);

    check(g_fb[20] == ega_color_to_rgba(0x00), "bars: first bar is black");
    check(g_fb[180] == ega_color_to_rgba(0x04), "bars: bar 4 is red");
    check(g_fb[W - 20] == ega_color_to_rgba(0x3F), "bars: last bar is white");

    /* ---- scene 2: copper bars via the journal ---- */
    ega_reset(&e);
    e.crtc[CRTC_OFFSET] = STRIDE / 2;
    e.crtc[0x18] = 0xFF; e.crtc[0x07] |= 0x10;  /* split off (full-screen) */
    for (uint32_t off = 0; off < (uint32_t)STRIDE * H; off++)
        e.plane[0][off] = 0xFF;         /* every pixel is palette index 1 */

    /* at six scanlines, remap palette index 1 to a new colour: for each, the
     * Attribute Controller index write then the data write */
    static const uint8_t band_color[6] = {0x02, 0x03, 0x04, 0x05, 0x06, 0x3F};
    static ega_journal_t j;
    ega_journal_reset(&j);
    for (int b = 0; b < 6; b++) {
        int line = 50 * (b + 1);
        ega_journal_record(&j, line, EGA_PORT_AC, 0x01);        /* index 1 */
        ega_journal_record(&j, line, EGA_PORT_AC, band_color[b]); /* colour */
    }

    static ega_t scratch;
    scratch = e;
    ega_build_frame_journal(&scratch, &j, &f, W, H);
    ega_render(&e, &f, g_fb);
    maybe_save(dir, "ega_copper.png", g_fb, W, H);

    /* top band keeps the default palette index 1 (blue, 0x01); each band below
     * a change shows its new colour */
    check(g_fb[10 * W + 0] == ega_color_to_rgba(0x01), "copper: top band is blue");
    check(g_fb[60 * W + 0] == ega_color_to_rgba(0x02), "copper: band 1 is green");
    check(g_fb[160 * W + 0] == ega_color_to_rgba(0x04), "copper: band 3 is red");
    check(g_fb[340 * W + 0] == ega_color_to_rgba(0x3F),
        "copper: bottom band is white");

    /* ---- scene 3: a text mode, planar odd/even alphanumeric ---- */
    ega_reset(&e);
    /* 80x25 cells, 8-scanline character box -> 640x200 */
    e.gc[GC_MISC] &= ~0x01;             /* alphanumeric (text), not graphics */
    e.crtc[0x01] = 79;                  /* horizontal display end: 80 columns */
    e.crtc[0x09] = 7;                   /* max scan line: 8-pixel character box */
    e.crtc[0x12] = 199;                 /* vertical display end: 25 rows of 8 */
    e.crtc[CRTC_OFFSET] = 40;           /* 40 words = 80 bytes per row */

    /* a solid glyph for code 1 (every pixel foreground) and a blank code 0 */
    for (int row = 0; row < 8; row++) {
        e.plane[2][1 * 32 + row] = 0xFF;
        e.plane[2][0 * 32 + row] = 0x00;
    }
    /* cell (0,0): white on black; cell (1,0): red on black */
    e.plane[0][0] = 1; e.plane[1][0] = 0x0F;
    e.plane[0][1] = 1; e.plane[1][1] = 0x04;

    {
        int tcols, trows, tw, th;
        ega_text_geometry(&e, &tcols, &trows, &tw, &th);
        check(tcols == 80 && trows == 25, "text: geometry is 80x25");
        check(tw == 640 && th == 200, "text: pixel size is 640x200");
        ega_render_text(&e, g_fb);
        maybe_save(dir, "ega_text.png", g_fb, tw, th);

        check(g_fb[0] == ega_color_to_rgba(0x3F), "text: cell 0 glyph is white");
        check(g_fb[8] == ega_color_to_rgba(0x04), "text: cell 1 glyph is red");
        check(g_fb[(size_t)8 * tw] == ega_color_to_rgba(0x00),
            "text: row 1 is blank background");

        /* hardware text cursor: a blank white-on-black cell 2 with an underline
         * cursor (scan lines 6-7). It shows only while blinked on and enabled. */
        e.plane[0][2] = 0; e.plane[1][2] = 0x0F;   /* blank glyph, white attr */
        e.crtc[CRTC_CURSOR_HI] = 0;
        e.crtc[CRTC_CURSOR_LO] = 2;                /* cursor at cell 2 */
        e.crtc[CRTC_CURSOR_START] = 6;             /* start scan line 6 */
        e.crtc[CRTC_CURSOR_END] = 7;               /* end scan line 7 */
        size_t c2 = 2 * 8;                         /* cell 2 left pixel column */

        e.blink = 0x10;                            /* blink phase: cursor shown */
        ega_render_text(&e, g_fb);
        check(g_fb[(size_t)6 * tw + c2] == ega_color_to_rgba(0x3F),
            "cursor: an underline scan line is drawn in the foreground colour");
        check(g_fb[0 * tw + c2] == ega_color_to_rgba(0x00),
            "cursor: a non-cursor scan line of the blank cell stays background");

        e.blink = 0x00;                            /* blink phase: cursor hidden */
        ega_render_text(&e, g_fb);
        check(g_fb[(size_t)6 * tw + c2] == ega_color_to_rgba(0x00),
            "cursor: hidden on the off half of the blink cycle");

        e.blink = 0x10;
        e.crtc[CRTC_CURSOR_START] = 0x20 | 6;      /* bit 5: cursor disabled */
        ega_render_text(&e, g_fb);
        check(g_fb[(size_t)6 * tw + c2] == ega_color_to_rgba(0x00),
            "cursor: the disable bit hides it even while blinked on");

        /* character blink: with blink enabled (AC Mode Control bit 3), a cell
         * whose attribute bit 7 is set alternates its glyph with its background.
         * Cell 3 is a solid white-on-black glyph (code 1) marked blinking. */
        e.ac[AC_MODE] = 0x08;                      /* blink enable */
        e.plane[0][3] = 1; e.plane[1][3] = 0x8F;   /* blinking, white on black */
        size_t c3 = 3 * 8;
        e.blink = 0x20;                            /* character-blink on phase */
        ega_render_text(&e, g_fb);
        check(g_fb[0 * tw + c3] == ega_color_to_rgba(0x3F),
            "blink: a blinking glyph shows on the on phase");
        e.blink = 0x00;                            /* character-blink off phase */
        ega_render_text(&e, g_fb);
        check(g_fb[0 * tw + c3] == ega_color_to_rgba(0x00),
            "blink: a blinking glyph vanishes on the off phase");

        /* with blink disabled, attribute bit 7 is instead a high-intensity
         * background: the background index is four bits, not three. Cell 4 is a
         * blank cell with background index 15, which must not fold down to 7. */
        e.ac[AC_MODE] = 0x00;                      /* blink disabled */
        e.ac[0x07] = 0x01; e.ac[0x0F] = 0x3F;      /* distinct 7 and 15 entries */
        e.plane[0][4] = 0; e.plane[1][4] = 0xF0;   /* blank glyph, bg index 15 */
        size_t c4 = 4 * 8;
        ega_render_text(&e, g_fb);
        check(g_fb[0 * tw + c4] == ega_color_to_rgba(0x3F),
            "blink disabled: attribute bit 7 selects a 16-colour background");

        /* character-map select: code 1 is a solid glyph in font bank 0 but blank
         * in bank 1. With Sequencer 03h mapping attribute bit 3 = 1 to bank 1 and
         * bit 3 = 0 to bank 0, two cells with the same code draw different fonts.
         * (Bank 1 at plane-2 offset 0x4000 is blank by default.) */
        e.ac[0x00] = 0x00;                         /* background is black */
        e.seq[SEQ_CHARMAP] = 0x04;                 /* map A (bit3=1)=bank1, B=bank0 */
        e.plane[0][5] = 1; e.plane[1][5] = 0x0F;   /* code 1, attr bit 3 set */
        e.plane[0][6] = 1; e.plane[1][6] = 0x07;   /* code 1, attr bit 3 clear */
        size_t c5 = 5 * 8, c6 = 6 * 8;
        ega_render_text(&e, g_fb);
        check(g_fb[0 * tw + c5] == ega_color_to_rgba(0x00),
            "charmap: attribute bit 3 set draws the blank bank-1 glyph");
        check(g_fb[0 * tw + c6] == ega_color_to_rgba(0x01),
            "charmap: attribute bit 3 clear draws the solid bank-0 glyph");
    }

    /* ---- scene 3b: text-mode split screen ---- */
    ega_reset(&e);
    e.gc[GC_MISC] &= ~0x01;             /* alphanumeric (text) mode */
    e.crtc[0x01] = 79;                  /* 80 columns */
    e.crtc[0x09] = 7;                   /* 8-scanline character box */
    e.crtc[0x12] = 199;                 /* 25 rows */
    e.crtc[CRTC_OFFSET] = 40;           /* 80 bytes per row */
    for (int row = 0; row < 8; row++)
        e.plane[2][1 * 32 + row] = 0xFF;    /* solid glyph for code 1 */
    /* top panel starts at character address 2 (scrolled); the split after the
     * first row's last scan line (line compare 7) drops the bottom panel to
     * address 0. Distinct cells mark each source. */
    e.crtc[CRTC_START_LO] = 2;
    e.crtc[0x18] = 7;                   /* line compare: split after row 0 */
    e.plane[0][2] = 1; e.plane[1][2] = 0x0F;    /* addr 2: white solid (top) */
    e.plane[0][0] = 1; e.plane[1][0] = 0x04;    /* addr 0: red solid (bottom) */
    {
        int tcols, trows, tw2, th2;
        ega_text_geometry(&e, &tcols, &trows, &tw2, &th2);
        int ch2 = th2 / trows;
        ega_render_text(&e, g_fb);
        maybe_save(dir, "ega_textsplit.png", g_fb, tw2, th2);
        check(g_fb[0] == ega_color_to_rgba(e.ac[0x0F] & 0x3F),
            "text split: the top panel reads the scrolled start address");
        check(g_fb[(size_t)ch2 * tw2] == ega_color_to_rgba(e.ac[0x04] & 0x3F),
            "text split: the bottom panel reads from address 0");
    }

    /* ---- scene 4: an ATI enhanced 800x600 16-color graphics mode ---- */
    ega_reset(&e);
    e.gc[GC_MISC] |= 0x01;              /* graphics (not alphanumeric) */
    e.crtc[0x01] = 99;                  /* 100 character clocks -> 800 pixels */
    e.crtc[0x12] = 0x57;                /* vertical display end low byte */
    e.crtc[0x07] |= 0x40;              /* vde bit 9 set: 0x257 + 1 = 600 lines */
    e.crtc[0x18] = 0xFF; e.crtc[0x07] |= 0x10;  /* split off (full-screen) */
    e.crtc[CRTC_OFFSET] = 50;           /* 50 words = 100 bytes per line */
    {
        int gw = 0, gh = 0;
        ega_geometry(&e, &gw, &gh);
        check(gw == 800 && gh == 600, "enhanced: geometry derives 800x600");

        const int estride = 100;        /* 800 / 8 */
        for (int y = 0; y < gh; y++)
            for (int bx = 0; bx < estride; bx++) {
                int idx = (bx * 8) / 50;        /* 50px per bar -> 16 bars */
                if (idx > 15)
                    idx = 15;
                put_index_byte(&e, (uint32_t)y * estride + bx, idx);
            }

        ega_build_frame(&e, &f, gw, gh);
        ega_render(&e, &f, g_fb);
        maybe_save(dir, "ega_800x600.png", g_fb, gw, gh);

        check(g_fb[10] == ega_color_to_rgba(0x00), "800x600: first bar is black");
        check(g_fb[410] == ega_color_to_rgba(0x38), "800x600: bar 8 is dark gray");
        check(g_fb[790] == ega_color_to_rgba(0x3F), "800x600: last bar is white");
        /* the last line renders too, proving the full 600-line extent */
        check(g_fb[(size_t)599 * gw + 790] == ega_color_to_rgba(0x3F),
            "800x600: bottom-right pixel is white");
    }

    /* ---- scene 5: an ATI enhanced 132x44 text mode ---- */
    ega_reset(&e);
    e.gc[GC_MISC] &= ~0x01;             /* alphanumeric (text) */
    e.crtc[0x01] = 131;                 /* 132 columns */
    e.crtc[0x09] = 7;                   /* 8-scanline character box */
    e.crtc[0x12] = 0x5F;                /* vertical display end low byte */
    e.crtc[0x07] |= 0x02;              /* vde bit 8: 0x15F + 1 = 352 lines */
    e.crtc[CRTC_OFFSET] = 66;           /* 66 words = 132 bytes per row */
    for (int row = 0; row < 8; row++)
        e.plane[2][1 * 32 + row] = 0xFF;        /* solid glyph for code 1 */
    {
        int tc = 0, tr = 0, tw = 0, th = 0;
        ega_text_geometry(&e, &tc, &tr, &tw, &th);
        check(tc == 132 && tr == 44, "132x44: geometry is 132 columns, 44 rows");
        check(tw == 1056 && th == 352, "132x44: pixel size is 1056x352");

        /* a white glyph in the last column of the top row */
        e.plane[0][131] = 1; e.plane[1][131] = 0x0F;
        ega_render_text(&e, g_fb);
        maybe_save(dir, "ega_132x44.png", g_fb, tw, th);
        check(g_fb[131 * 8] == ega_color_to_rgba(0x3F),
            "132x44: last-column glyph renders at the right edge");
    }

    free(g_fb);
    if (failures) {
        printf("\n%d check(s) FAILED\n", failures);
        return 1;
    }
    printf("\nall EGA screenshot checks passed\n");
    return 0;
}
