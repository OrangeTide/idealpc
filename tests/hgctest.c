/* hgctest.c - unit checks for the HGC/MDA text renderer */

/*
 * The adapter core renders from its CRTC registers and a video-memory window
 * into its own RGBA framebuffer, with no live SDL. These checks drive the text
 * path directly and read the framebuffer back: that scanout honours the CRTC
 * start address (so the window can scroll through memory) and that the hardware
 * cursor sits at the absolute character address the cursor-location registers
 * name, which must track the start address. The ninth pixel column of a cell is
 * always background for an ordinary character, so a reverse-video or cursor cell
 * paints it on, which the checks use as a font-independent probe.
 */
#include "hgc.h"

#include <stdio.h>
#include <string.h>

/* the renderer presents through vout; stub it so the test needs no SDL */
int vout_open(struct vout *v, const char *title, int fb_w, int fb_h,
    int win_w, int win_h)
{
    (void)v; (void)title; (void)fb_w; (void)fb_h; (void)win_w; (void)win_h;
    return 0;
}
void vout_close(struct vout *v) { (void)v; }
void vout_present(struct vout *v, const uint32_t *fb) { (void)v; (void)fb; }

static int failures;

static void check(int cond, const char *msg)
{
    printf("%s: %s\n", cond ? "ok" : "FAIL", msg);
    if (!cond)
        failures++;
}

/* the ninth column of cell (0,0), always background for an ordinary glyph */
#define NINTH 8

int main(void)
{
    static struct hgc h;
    static uint8_t vram[HGC_VRAM_SIZE];

    h.phosphor = HGC_PHOSPHOR_GREEN;
    hgc_reset(&h);
    hgc_mode_write(&h, HGC_MODE_ENABLE);        /* text, output enabled */
    h.crtc_reg[10] = 0x20;                      /* cursor off (bit 5) for now */

    /*
     * Start-address scrolling. Character address 0 holds a reverse-video space,
     * so its ninth column is foreground. With start 0 that cell is at the top
     * left; bumping the start by one text row scrolls it off, so the top-left
     * cell then reads the blank character address 80 and its ninth column is
     * background.
     */
    memset(vram, 0, sizeof(vram));
    vram[0] = ' '; vram[1] = 0x70;              /* addr 0: reverse-video space */

    h.crtc_reg[12] = 0; h.crtc_reg[13] = 0;     /* start address 0 */
    hgc_render(&h, vram);
    check(h.fb[NINTH] == h.on_color,
        "start 0: the reverse cell at address 0 is at the top left");

    h.crtc_reg[13] = 80;                        /* start address one row on */
    hgc_render(&h, vram);
    check(h.fb[NINTH] == h.off_color,
        "start 80: the window scrolled, so the top-left cell is blank");

    /*
     * The cursor is an absolute character address, so it must follow the start
     * address. Place a normal space at address 80 and the cursor there. With
     * start 80 that cell is the top left and the cursor paints it; with start 0
     * the top-left cell is address 0, which is not the cursor, so it stays dark.
     */
    memset(vram, 0, sizeof(vram));
    vram[80 * 2] = ' '; vram[80 * 2 + 1] = 0x0F;   /* addr 80: intense space */
    h.crtc_reg[14] = 0; h.crtc_reg[15] = 80;       /* cursor at address 80 */
    h.crtc_reg[10] = 0;                            /* cursor on, start scan 0 */
    h.crtc_reg[11] = HGC_CELL_H - 1;               /* end scan: full cell */

    h.crtc_reg[12] = 0; h.crtc_reg[13] = 80;       /* start address 80 */
    hgc_render(&h, vram);
    check(h.fb[NINTH] == h.on_color,
        "cursor tracks the start: at start 80 it lands on the top-left cell");

    h.crtc_reg[13] = 0;                            /* start address 0 */
    hgc_render(&h, vram);
    check(h.fb[NINTH] == h.off_color,
        "cursor tracks the start: at start 0 the top-left cell is not the cursor");

    /*
     * Intensity and blink, probed on the underline row of cell (0,0): the
     * underline attribute (foreground field 001) forces that whole row to the
     * foreground colour, so it is a font-independent window on the foreground.
     */
    const int bottom = (HGC_CELL_H - 1) * HGC_FB_W;     /* cell 0, last scan row */
    memset(vram, 0, sizeof(vram));
    h.crtc_reg[10] = 0x20;                              /* cursor off */
    h.crtc_reg[12] = 0; h.crtc_reg[13] = 0;             /* start address 0 */

    vram[0] = ' '; vram[1] = 0x01;                      /* normal underline */
    hgc_render(&h, vram);
    check(h.fb[bottom] == h.dim_color,
        "intensity: a normal cell draws the dim foreground");

    vram[1] = 0x09;                                     /* intense underline */
    hgc_render(&h, vram);
    check(h.fb[bottom] == h.on_color,
        "intensity: the intensity bit draws the bright foreground");

    /* blink: with blink enabled in the mode register, attribute bit 7 blinks
     * the foreground. Drive the phase so the next render lands on each half. */
    hgc_mode_write(&h, HGC_MODE_ENABLE | HGC_MODE_BLINK);
    vram[1] = 0x81;                                     /* blink + underline */

    h.blink_phase = 0x0F;                               /* -> 0x10: on phase */
    hgc_render(&h, vram);
    check(h.fb[bottom] == h.dim_color,
        "blink: the foreground shows on the on half of the cycle");

    h.blink_phase = 0x1F;                               /* -> 0x20: off phase */
    hgc_render(&h, vram);
    check(h.fb[bottom] == h.off_color,
        "blink: the foreground is hidden on the off half of the cycle");

    if (failures) {
        printf("\n%d check(s) FAILED\n", failures);
        return 1;
    }
    printf("\nall HGC checks passed\n");
    return 0;
}
