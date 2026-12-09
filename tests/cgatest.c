/* cgatest.c - unit checks for the CGA graphics renderer */

/*
 * The CGA core renders from its mode/colour registers and a video-memory window
 * into its own RGBA framebuffer, with no live SDL. These checks drive the
 * 320x200 four-colour path and read the framebuffer back. The focus is the
 * monochrome (BW) mode bit, which selects BIOS mode 5's palette (cyan/red/white)
 * in place of the colour-select palette, so mode 4 and mode 5 differ: index 1
 * stays cyan but index 2 becomes red instead of magenta.
 */
#include "cga.h"

#include <stdio.h>
#include <string.h>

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

int main(void)
{
    static struct cga c;
    static uint8_t vram[CGA_VRAM_SIZE];

    cga_reset(&c);
    /* byte 0, row 0: pixel 0 = index 1 (01b), pixel 1 = index 2 (10b) */
    memset(vram, 0, sizeof(vram));
    vram[0] = 0x60;                 /* 01 10 00 00 */

    /* in 320x200 a logical pixel is doubled, so logical pixel 1 is fb[2] */
    const int px_i1 = 0, px_i2 = 2;

    /* palette 1 (colour-select): index 1 cyan, index 2 magenta */
    cga_mode_write(&c, CGA_MODE_ENABLE | CGA_MODE_GRAPHICS);
    cga_color_write(&c, CGA_COLOR_PALETTE);
    cga_render(&c, vram);
    uint32_t p1_i1 = c.fb[px_i1];
    uint32_t p1_i2 = c.fb[px_i2];

    /* monochrome (BW) bit: mode 5 palette, index 1 cyan, index 2 red */
    cga_mode_write(&c, CGA_MODE_ENABLE | CGA_MODE_GRAPHICS | CGA_MODE_BW);
    cga_render(&c, vram);
    uint32_t bw_i1 = c.fb[px_i1];
    uint32_t bw_i2 = c.fb[px_i2];

    check(bw_i1 == p1_i1,
        "BW mode keeps cyan at index 1 (shared with palette 1)");
    check(bw_i2 != p1_i2,
        "BW mode uses red at index 2, not palette 1's magenta");

    /* palette 0 differs from palette 1 at index 1 (green vs cyan): a baseline
     * that the colour-select palette bit is honoured at all */
    cga_mode_write(&c, CGA_MODE_ENABLE | CGA_MODE_GRAPHICS);
    cga_color_write(&c, 0);         /* palette 0 */
    cga_render(&c, vram);
    check(c.fb[px_i1] != p1_i1,
        "palette 0 shows green at index 1, not palette 1's cyan");

    if (failures) {
        printf("\n%d check(s) FAILED\n", failures);
        return 1;
    }
    printf("\nall CGA checks passed\n");
    return 0;
}
