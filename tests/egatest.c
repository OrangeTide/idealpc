/* egatest.c - unit checks for the EGA planar memory engine */

/*
 * The EGA core transforms every CPU access to the video aperture through the
 * Graphics Controller and Sequencer. These checks drive the registers through
 * the I/O ports and then exercise the memory path: a plain planar write reaches
 * the enabled planes, the Sequencer map mask gates planes, set/reset expands a
 * colour, the bit mask merges new data with the latches, the ALU function
 * combines with the latches, write mode 2 spreads a colour's bits across the
 * planes, write mode 1 copies the latches, read mode 0 returns the selected
 * plane while loading all four latches, read mode 1 does the colour compare,
 * and the Graphics Controller memory-map-select moves the aperture.
 */
#include "ega.h"

#include <stdio.h>
#include <stdlib.h>

static int failures;

static void check(int cond, const char *msg)
{
    printf("%s: %s\n", cond ? "ok" : "FAIL", msg);
    if (!cond)
        failures++;
}

static void gc(ega_t *e, uint8_t idx, uint8_t val)
{
    ega_io_write(e, EGA_PORT_GC_INDEX, idx);
    ega_io_write(e, EGA_PORT_GC_DATA, val);
}

static void seq(ega_t *e, uint8_t idx, uint8_t val)
{
    ega_io_write(e, EGA_PORT_SEQ_INDEX, idx);
    ega_io_write(e, EGA_PORT_SEQ_DATA, val);
}

/* Set the plain write-mode-0 state: all planes, full bit mask, no ALU, no
 * set/reset, read mode 0. */
static void plain(ega_t *e)
{
    gc(e, GC_MODE, 0x00);
    gc(e, GC_BITMASK, 0xFF);
    gc(e, GC_DATA_ROTATE, 0x00);
    gc(e, GC_ENABLE_SR, 0x00);
    seq(e, SEQ_MAP_MASK, 0x0F);
}

#define A(off) (0xA0000u + (off))

int main(void)
{
    static ega_t e;
    ega_reset(&e);

    /* register index/data round-trips */
    gc(&e, GC_BITMASK, 0x5A);
    check(ega_io_read(&e, EGA_PORT_GC_DATA) == 0x5A, "GC register reads back");
    seq(&e, SEQ_MAP_MASK, 0x0B);
    check((ega_io_read(&e, EGA_PORT_SEQ_DATA) & 0x0F) == 0x0B,
        "Sequencer register reads back");

    plain(&e);

    /* a plain write reaches all four planes */
    ega_mem_write(&e, A(0), 0xAA);
    check(e.plane[0][0] == 0xAA && e.plane[1][0] == 0xAA &&
          e.plane[2][0] == 0xAA && e.plane[3][0] == 0xAA,
        "plain write reaches every plane");

    /* the map mask gates which planes take the write */
    seq(&e, SEQ_MAP_MASK, 0x05);        /* planes 0 and 2 only */
    ega_mem_write(&e, A(1), 0x3C);
    check(e.plane[0][1] == 0x3C && e.plane[2][1] == 0x3C &&
          e.plane[1][1] == 0x00 && e.plane[3][1] == 0x00,
        "map mask gates planes 0 and 2");

    /* set/reset expands a per-plane colour regardless of the data byte */
    plain(&e);
    gc(&e, GC_ENABLE_SR, 0x0F);
    gc(&e, GC_SET_RESET, 0x0A);         /* planes 1 and 3 set, 0 and 2 clear */
    ega_mem_write(&e, A(2), 0x00);
    check(e.plane[0][2] == 0x00 && e.plane[1][2] == 0xFF &&
          e.plane[2][2] == 0x00 && e.plane[3][2] == 0xFF,
        "set/reset drives planes to FF/00 by colour");

    /* bit mask merges new data over the latched bytes */
    plain(&e);
    ega_mem_write(&e, A(4), 0xFF);      /* seed all planes with 0xFF */
    (void)ega_mem_read(&e, A(4));       /* load the latches with 0xFF */
    gc(&e, GC_BITMASK, 0xF0);
    ega_mem_write(&e, A(4), 0x00);      /* high nibble from data, low from latch */
    check(e.plane[0][4] == 0x0F, "bit mask merges data over the latch");

    /* ALU XOR combines the input with the latch */
    plain(&e);
    ega_mem_write(&e, A(8), 0xFF);
    (void)ega_mem_read(&e, A(8));       /* latch = 0xFF */
    gc(&e, GC_DATA_ROTATE, 0x18);       /* ALU function = XOR */
    ega_mem_write(&e, A(8), 0x0F);
    check(e.plane[0][8] == 0xF0, "ALU XOR combines data with the latch");

    /* write mode 2 spreads the colour value's bits across the planes */
    plain(&e);
    gc(&e, GC_MODE, 0x02);              /* write mode 2 */
    ega_mem_write(&e, A(6), 0x05);      /* colour 0101: planes 0 and 2 */
    check(e.plane[0][6] == 0xFF && e.plane[1][6] == 0x00 &&
          e.plane[2][6] == 0xFF && e.plane[3][6] == 0x00,
        "write mode 2 spreads a colour across planes");

    /* lay down four distinct plane bytes for the latch and read tests */
    plain(&e);
    seq(&e, SEQ_MAP_MASK, 0x01); ega_mem_write(&e, A(10), 0x11);
    seq(&e, SEQ_MAP_MASK, 0x02); ega_mem_write(&e, A(10), 0x22);
    seq(&e, SEQ_MAP_MASK, 0x04); ega_mem_write(&e, A(10), 0x33);
    seq(&e, SEQ_MAP_MASK, 0x08); ega_mem_write(&e, A(10), 0x44);

    /* read mode 0 returns the selected plane and loads every latch */
    plain(&e);
    gc(&e, GC_READ_MAP, 0x02);
    uint8_t rd = ega_mem_read(&e, A(10));
    check(rd == 0x33, "read mode 0 returns the selected plane");
    check(e.latch[0] == 0x11 && e.latch[1] == 0x22 &&
          e.latch[2] == 0x33 && e.latch[3] == 0x44,
        "a read loads all four latches");

    /* write mode 1 copies the loaded latches straight into the planes */
    gc(&e, GC_MODE, 0x01);              /* write mode 1 */
    seq(&e, SEQ_MAP_MASK, 0x0F);
    ega_mem_write(&e, A(12), 0x00);     /* data ignored; latches copied */
    check(e.plane[0][12] == 0x11 && e.plane[1][12] == 0x22 &&
          e.plane[2][12] == 0x33 && e.plane[3][12] == 0x44,
        "write mode 1 copies the latches to the planes");

    /* read mode 1 colour compare */
    plain(&e);
    seq(&e, SEQ_MAP_MASK, 0x01); ega_mem_write(&e, A(16), 0xAA);  /* plane 0 */
    seq(&e, SEQ_MAP_MASK, 0x02); ega_mem_write(&e, A(16), 0x00);  /* plane 1 */
    seq(&e, SEQ_MAP_MASK, 0x04); ega_mem_write(&e, A(16), 0xFF);  /* plane 2 */
    seq(&e, SEQ_MAP_MASK, 0x08); ega_mem_write(&e, A(16), 0x00);  /* plane 3 */
    gc(&e, GC_MODE, 0x08);              /* read mode 1 */
    gc(&e, GC_COLOR_DC, 0x0F);          /* all planes participate */
    gc(&e, GC_COLOR_CMP, 0x05);         /* want plane0=1, plane2=1, others 0 */
    check(ega_mem_read(&e, A(16)) == 0xAA,
        "read mode 1 reports the matching bits");
    gc(&e, GC_COLOR_CMP, 0x01);         /* now require plane2=0, which it is not */
    check(ega_mem_read(&e, A(16)) == 0x00,
        "read mode 1 clears when a plane never matches");

    /* the memory-map-select field moves the aperture */
    gc(&e, GC_MISC, 0x0C);              /* bits 3-2 = 11 -> B8000, 32K */
    uint32_t size = 0;
    uint32_t base = ega_aperture(&e, &size);
    check(base == 0xB8000 && size == 0x8000, "map select moves the aperture");
    plain(&e);
    ega_mem_write(&e, 0xB8000, 0x7E);   /* now decodes at plane offset 0 */
    check(e.plane[0][0] == 0x7E, "a write to the moved aperture hits offset 0");

    /* aperture enforcement: with the window at B8000-BFFFF, an access to A0000
     * is outside the decoded window. A real card does not respond there, so the
     * write is dropped and the read floats high, rather than wrapping and
     * aliasing onto in-window memory (A0000 would otherwise land at offset
     * 0x8000). */
    e.plane[0][0x8000] = 0x00;
    ega_mem_write(&e, 0xA0000, 0x55);   /* out of window: dropped */
    check(e.plane[0][0x8000] == 0x00,
        "a write outside the decoded window does not alias in");
    check(ega_mem_read(&e, 0xA0000) == 0xFF,
        "a read outside the decoded window floats high");

    /* odd/even addressing: with GC chain-odd/even set, even CPU addresses hit
     * the even planes (0, 2) and odd addresses the odd planes (1, 3), each at
     * half the offset. This is how text modes keep codes in plane 0 and
     * attributes in plane 1 through a single linear address space. */
    ega_reset(&e);
    plain(&e);
    gc(&e, GC_MISC, 0x02);              /* chain odd/even */
    seq(&e, SEQ_MAP_MASK, 0x0F);        /* all planes enabled */
    ega_mem_write(&e, A(0), 0x41);      /* even addr -> even planes, offset 0 */
    ega_mem_write(&e, A(1), 0x07);      /* odd addr  -> odd planes,  offset 0 */
    check(e.plane[0][0] == 0x41 && e.plane[2][0] == 0x41,
        "odd/even: even address writes the even planes");
    check(e.plane[1][0] == 0x07 && e.plane[3][0] == 0x07,
        "odd/even: odd address writes the odd planes");
    gc(&e, GC_READ_MAP, 0x00);
    check(ega_mem_read(&e, A(0)) == 0x41,
        "odd/even: even address reads back from plane 0");
    gc(&e, GC_READ_MAP, 0x01);
    check(ega_mem_read(&e, A(1)) == 0x07,
        "odd/even: odd address reads back from plane 1");

    /* the Sequencer Memory Mode odd/even bit (04h bit 2) overrides the Graphics
     * Controller's chain-odd/even request: setting it selects sequential
     * addressing, so a write lands at the full offset in every enabled plane
     * rather than being parity-split to the halved offset. */
    ega_reset(&e);
    plain(&e);
    gc(&e, GC_MISC, 0x02);              /* GC still requests chain odd/even */
    seq(&e, SEQ_MEM_MODE, 0x04);        /* but Seq 04h selects sequential */
    ega_mem_write(&e, A(1), 0x5B);
    check(e.plane[0][1] == 0x5B && e.plane[1][1] == 0x5B,
        "Seq 04h odd/even bit forces sequential addressing");
    check(e.plane[0][0] == 0x00,
        "sequential write does not parity-split to the halved offset");

    /* text geometry and render: a solid glyph cell comes out in its colour */
    ega_reset(&e);
    e.gc[GC_MISC] &= ~0x01;             /* alphanumeric (text) mode */
    e.crtc[0x01] = 79;                  /* 80 columns */
    e.crtc[0x09] = 7;                   /* 8-scanline character box */
    e.crtc[0x12] = 199;                 /* 25 rows */
    check(ega_is_text(&e), "text: GC Misc bit 0 clear means text mode");
    int tc = 0, tr = 0, tw = 0, th = 0;
    ega_text_geometry(&e, &tc, &tr, &tw, &th);
    check(tc == 80 && tr == 25 && tw == 640 && th == 200,
        "text geometry derives 80x25 at 640x200");

    /* the EGA ROM's enhanced 80x25 text mode (mode 3/7) uses an 8x14 cell on a
     * 350-line raster; these are the exact CRTC values the ROM programs */
    ega_reset(&e);
    e.gc[GC_MISC] &= ~0x01;             /* text mode */
    e.crtc[0x01] = 0x4F;                /* 80 columns */
    e.crtc[0x09] = 0x0D;                /* 14-scanline character box */
    e.crtc[0x12] = 0x5D;                /* vde low: 0x15D = 349 with overflow */
    e.crtc[0x07] = 0x1F;                /* overflow bit 1 -> vde += 0x100 */
    ega_text_geometry(&e, &tc, &tr, &tw, &th);
    check(tc == 80 && tr == 25 && tw == 640 && th == 350,
        "enhanced text geometry derives 80x25 at 640x350 (8x14 cell)");

    /* the enhanced 40-column text mode (mode 0/1): 320x350, 8x14 cell */
    ega_reset(&e);
    e.gc[GC_MISC] &= ~0x01;             /* text mode */
    e.crtc[0x01] = 0x27;                /* 40 columns */
    e.crtc[0x09] = 0x0D;                /* 14-scanline character box */
    e.crtc[0x12] = 0x5D;                /* vde low: 0x15D = 349 */
    e.crtc[0x07] = 0x1F;                /* overflow bit 1 */
    ega_text_geometry(&e, &tc, &tr, &tw, &th);
    check(tc == 40 && tr == 25 && tw == 320 && th == 350,
        "enhanced 40-column text geometry derives 40x25 at 320x350");

    /* the ATI enhanced 132-column text modes the ROM programs: 132x25 (8x14 cell,
     * mode 23h/27h) and 132x44 (8x8 cell, mode 33h/37h), both 1056 pixels wide */
    ega_reset(&e);
    e.gc[GC_MISC] &= ~0x01;             /* text mode */
    e.crtc[0x01] = 0x83;                /* 132 columns */
    e.crtc[0x09] = 0x0D;                /* 14-scanline cell */
    e.crtc[0x12] = 0x5D;                /* vde 349 with overflow */
    e.crtc[0x07] = 0x1F;
    ega_text_geometry(&e, &tc, &tr, &tw, &th);
    check(tc == 132 && tr == 25 && tw == 1056 && th == 350,
        "132-column text geometry derives 132x25 at 1056x350");
    ega_reset(&e);
    e.gc[GC_MISC] &= ~0x01;
    e.crtc[0x01] = 0x83;                /* 132 columns */
    e.crtc[0x09] = 0x07;                /* 8-scanline cell */
    e.crtc[0x12] = 0x5F;                /* vde 351 with overflow */
    e.crtc[0x07] = 0x1F;
    ega_text_geometry(&e, &tc, &tr, &tw, &th);
    check(tc == 132 && tr == 44 && tw == 1056 && th == 352,
        "132-column text geometry derives 132x44 at 1056x352");

    /* Input Status 0 switch sense: bit 4 returns the switch selected by the
     * Misc Output clock-select field (bits 3-2), as the BIOS cycles that field
     * to read all four monitor-configuration switches. */
    ega_reset(&e);
    ega_set_switches(&e, 0x0A);         /* SW: 1010 -> sw0=0 sw1=1 sw2=0 sw3=1 */
    ega_io_write(&e, EGA_PORT_MISC_WRITE, 0x00);        /* clock select 0 */
    check((ega_io_read(&e, EGA_PORT_STATUS0) & 0x10) == 0x00,
        "sense: switch 0 (low) reads 0 on bit 4");
    ega_io_write(&e, EGA_PORT_MISC_WRITE, 0x04);        /* clock select 1 */
    check((ega_io_read(&e, EGA_PORT_STATUS0) & 0x10) == 0x10,
        "sense: switch 1 (high) reads 1 on bit 4");
    ega_io_write(&e, EGA_PORT_MISC_WRITE, 0x08);        /* clock select 2 */
    check((ega_io_read(&e, EGA_PORT_STATUS0) & 0x10) == 0x00,
        "sense: switch 2 (low) reads 0 on bit 4");
    ega_io_write(&e, EGA_PORT_MISC_WRITE, 0x0C);        /* clock select 3 */
    check((ega_io_read(&e, EGA_PORT_STATUS0) & 0x10) == 0x10,
        "sense: switch 3 (high) reads 1 on bit 4");

    /* graphics geometry derives the IBM and the ATI enhanced extents from the
     * CRTC horizontal/vertical display-end and the two vertical overflow bits */
    ega_reset(&e);
    int gw = 0, gh = 0;
    ega_geometry(&e, &gw, &gh);
    check(gw == 640 && gh == 350, "geometry: unprogrammed CRTC falls back to 640x350");
    e.crtc[0x01] = 79; e.crtc[0x12] = 0xDF; e.crtc[0x07] = 0x02; /* vde 0x1DF */
    ega_geometry(&e, &gw, &gh);
    check(gw == 640 && gh == 480, "geometry: 640x480 (vde overflow bit 8)");
    e.crtc[0x01] = 99; e.crtc[0x12] = 0x57; e.crtc[0x07] = 0x40; /* vde 0x257 */
    ega_geometry(&e, &gw, &gh);
    check(gw == 800 && gh == 600, "geometry: 800x600 (vde overflow bit 9)");

    /* the standard EGA graphics modes 0Dh/0Eh/0Fh the ROM programs: these are
     * the exact CRTC extents from mode0D/0E/0F_block in roms/egawonder.asm */
    ega_reset(&e);
    e.crtc[0x01] = 0x27; e.crtc[0x12] = 0xC7; e.crtc[0x07] = 0x00; /* mode 0Dh */
    ega_geometry(&e, &gw, &gh);
    check(gw == 320 && gh == 200, "mode 0Dh geometry is 320x200");
    e.crtc[0x01] = 0x4F; e.crtc[0x12] = 0xC7; e.crtc[0x07] = 0x00; /* mode 0Eh */
    ega_geometry(&e, &gw, &gh);
    check(gw == 640 && gh == 200, "mode 0Eh geometry is 640x200");
    e.crtc[0x01] = 0x4F; e.crtc[0x12] = 0x5D; e.crtc[0x07] = 0x1F; /* mode 0Fh */
    ega_geometry(&e, &gw, &gh);
    check(gw == 640 && gh == 350, "mode 0Fh geometry is 640x350");
    /* the ATI enhanced graphics modes 11h/12h and 54h the ROM programs */
    e.crtc[0x01] = 0x4F; e.crtc[0x12] = 0xDF; e.crtc[0x07] = 0x12; /* 11h/12h */
    ega_geometry(&e, &gw, &gh);
    check(gw == 640 && gh == 480, "mode 11h/12h geometry is 640x480");
    e.crtc[0x01] = 0x63; e.crtc[0x12] = 0x57; e.crtc[0x07] = 0x50; /* mode 54h */
    ega_geometry(&e, &gw, &gh);
    check(gw == 800 && gh == 600, "mode 54h geometry is 800x600");

    /* ---- CGA-compatible graphics modes (4/5/6) ---- */
    uint32_t *cbuf = malloc((size_t)EGA_MAX_W * EGA_MAX_H * sizeof(uint32_t));
    check(cbuf != NULL, "cga buffer allocation");

    /* mode 4: 320x200, four colours, shift-interleave (2 bits per pixel) */
    ega_reset(&e);
    e.gc[GC_MISC] = 0x0F;               /* graphics, chain odd/even, B8000 */
    e.gc[GC_MODE] = 0x30;               /* odd/even read + shift interleave */
    e.seq[SEQ_MEM_MODE] = 0x02;         /* odd/even memory */
    e.crtc[0x01] = 0x27;                /* 40 char clocks -> 320 wide */
    e.crtc[0x12] = 0xC7;                /* 200 lines */
    e.crtc[0x07] = 0x00;
    e.ac[0] = 0x00; e.ac[1] = 0x03; e.ac[2] = 0x05; e.ac[3] = 0x07;
    check(ega_is_cga_graphics(&e), "mode 4 detected as CGA graphics");
    ega_geometry(&e, &gw, &gh);
    check(gw == 320 && gh == 200, "mode 4 geometry is 320x200");
    /* frame-buffer byte N is plane[N & 1][N >> 1]; byte 0 holds the first four
     * pixels (2 bits each), byte 1 the next four */
    e.plane[0][0] = 0x1B;               /* even byte 0: pixels 0,1,2,3 */
    e.plane[1][0] = 0xE4;               /* odd  byte 1: pixels 3,2,1,0 */
    e.plane[0][0x1000] = 0xC0;          /* even byte at 0x2000 (scan line 1) */
    ega_render_cga(&e, cbuf);
    check(cbuf[0] == ega_color_to_rgba(0x00), "mode 4 pixel 0 -> AC[0]");
    check(cbuf[1] == ega_color_to_rgba(0x03), "mode 4 pixel 1 -> AC[1]");
    check(cbuf[2] == ega_color_to_rgba(0x05), "mode 4 pixel 2 -> AC[2]");
    check(cbuf[3] == ega_color_to_rgba(0x07), "mode 4 pixel 3 -> AC[3]");
    check(cbuf[4] == ega_color_to_rgba(0x07), "mode 4 pixel 4 (byte 1) -> AC[3]");
    check(cbuf[7] == ega_color_to_rgba(0x00), "mode 4 pixel 7 (byte 1) -> AC[0]");
    check(cbuf[320] == ega_color_to_rgba(0x07),
        "mode 4 scan line 1 reads the odd bank at 0x2000");

    /* mode 6: 640x200, two colours, one bit per pixel */
    ega_reset(&e);
    e.gc[GC_MISC] = 0x0F;
    e.gc[GC_MODE] = 0x10;               /* odd/even read, no shift interleave */
    e.seq[SEQ_MEM_MODE] = 0x02;
    e.crtc[0x01] = 0x4F;                /* 80 char clocks -> 640 wide */
    e.crtc[0x12] = 0xC7;
    e.crtc[0x07] = 0x00;
    e.ac[0] = 0x00; e.ac[1] = 0x3F;
    ega_geometry(&e, &gw, &gh);
    check(gw == 640 && gh == 200, "mode 6 geometry is 640x200");
    e.plane[0][0] = 0x80;               /* byte 0, high bit = leftmost pixel */
    ega_render_cga(&e, cbuf);
    check(cbuf[0] == ega_color_to_rgba(0x3F), "mode 6 pixel 0 (bit set) -> AC[1]");
    check(cbuf[1] == ega_color_to_rgba(0x00), "mode 6 pixel 1 (bit clear) -> AC[0]");

    /* the ATI CGA-emulation path renders the same odd/even buffer at a geometry
     * named by the CGA mode register (3D8h), independent of the EGA CRTC/GC */
    ega_reset(&e);
    e.ac[0] = 0x00; e.ac[1] = 0x3F;
    e.plane[0][0] = 0x80;                       /* leftmost pixel set */
    ega_render_cga_at(&e, cbuf, 640, 200, 0);   /* forced 640x200 one bit/pixel */
    check(cbuf[0] == ega_color_to_rgba(0x3F), "cga_at 640x200: pixel 0 set");
    check(cbuf[1] == ega_color_to_rgba(0x00), "cga_at 640x200: pixel 1 clear");
    ega_reset(&e);
    e.ac[0] = 0x00; e.ac[1] = 0x03; e.ac[2] = 0x05; e.ac[3] = 0x07;
    e.plane[0][0] = 0x1B;                        /* pixels 0..3 = 0,1,2,3 */
    ega_render_cga_at(&e, cbuf, 320, 200, 1);    /* forced 320x200 two bits/pixel */
    check(cbuf[1] == ega_color_to_rgba(0x03), "cga_at 320x200: pixel 1 -> AC[1]");
    check(cbuf[3] == ega_color_to_rgba(0x07), "cga_at 320x200: pixel 3 -> AC[3]");
    free(cbuf);

    /* ---- Hercules monochrome graphics (ATI Wonder Hercules emulation) ---- */
    uint32_t *hbuf = malloc((size_t)EGA_HERC_W * EGA_HERC_H * sizeof(uint32_t));
    check(hbuf != NULL, "herc buffer allocation");
    ega_reset(&e);
    /* the 720x348 page is linear in plane 0; scan line y lives in bank (y & 3)
     * at 0x2000*(y&3) + 90*(y>>2), the high bit of a byte being the left pixel */
    e.plane[0][0] = 0x80;                    /* scan line 0, pixel 0 */
    e.plane[0][0x2000] = 0x80;               /* scan line 1 is in the next bank */
    e.plane[0][0x4000] = 0xC0;               /* scan line 2, pixels 0 and 1 */
    e.plane[0][90] = 0x80;                    /* scan line 4: bank 0, second row */
    ega_render_herc(&e, hbuf);
    check(hbuf[0] == ega_color_to_rgba(0x3F), "herc: scan 0 pixel 0 is foreground");
    check(hbuf[1] == ega_color_to_rgba(0x00), "herc: scan 0 pixel 1 is background");
    check(hbuf[(size_t)1 * EGA_HERC_W] == ega_color_to_rgba(0x3F),
        "herc: scan line 1 reads the 0x2000 bank");
    check(hbuf[(size_t)2 * EGA_HERC_W + 1] == ega_color_to_rgba(0x3F),
        "herc: scan line 2 reads the 0x4000 bank");
    check(hbuf[(size_t)4 * EGA_HERC_W] == ega_color_to_rgba(0x3F),
        "herc: scan line 4 advances one row within bank 0");
    free(hbuf);

    /* ---- rendering ---- */

    /* the 6-bit EGA color to RGBA conversion on known values */
    check(ega_color_to_rgba(0x00) == 0xFF000000u, "color 0x00 is black");
    check(ega_color_to_rgba(0x3F) == 0xFFFFFFFFu, "color 0x3F is white");
    check(ega_color_to_rgba(0x04) == 0xFFAA0000u, "color 0x04 is red");
    check(ega_color_to_rgba(0x05) == 0xFFAA00AAu, "color 0x05 is magenta");

    /* render one 8-pixel row from a hand-laid planar pattern */
    ega_reset(&e);                      /* default palette, planes cleared */
    e.crtc[0x18] = 0xFF; e.crtc[0x07] |= 0x10;  /* line compare max: split off */
    e.plane[0][0] = 0xB0;               /* bits 7,5,4 */
    e.plane[2][0] = 0xA0;               /* bits 7,5   */
    /* per pixel: x0 -> idx5, x1 -> idx0, x2 -> idx5, x3 -> idx1, rest idx0 */
    ega_frame_t f;
    ega_build_frame(&e, &f, 8, 1);
    check(f.width == 8 && f.height == 1 && f.line[0].start_addr == 0,
        "build_frame sets geometry and the line start");
    uint32_t row[8];
    ega_render(&e, &f, row);
    check(row[0] == ega_color_to_rgba(0x05), "pixel 0 is palette index 5");
    check(row[1] == ega_color_to_rgba(0x00), "pixel 1 is palette index 0");
    check(row[2] == ega_color_to_rgba(0x05), "pixel 2 is palette index 5");
    check(row[3] == ega_color_to_rgba(0x01), "pixel 3 is palette index 1");
    check(row[4] == ega_color_to_rgba(0x00), "pixel 4 is palette index 0");

    /* a per-line palette change renders differently: the display-list model.
     * Two lines with identical pixels but line 1 remapping index 5 to white. */
    ega_reset(&e);
    e.crtc[0x18] = 0xFF; e.crtc[0x07] |= 0x10;  /* split off */
    e.plane[0][0] = 0x80; e.plane[2][0] = 0x80;   /* line 0, pixel 0 -> idx5 */
    e.plane[0][1] = 0x80; e.plane[2][1] = 0x80;   /* line 1, pixel 0 -> idx5 */
    ega_build_frame(&e, &f, 8, 2);
    f.line[1].palette[5] = 0x3F;        /* line 1: index 5 becomes white */
    uint32_t img[16];
    ega_render(&e, &f, img);
    check(img[0] == ega_color_to_rgba(0x05), "line 0 pixel 0 uses the base palette");
    check(img[8] == ega_color_to_rgba(0x3F),
        "line 1 pixel 0 uses the per-line palette (raster effect)");

    /* the journal captures a mid-frame palette change from recorded register
     * writes: the live-display path, replayed instead of constructed by hand. */
    ega_reset(&e);
    e.crtc[0x18] = 0xFF; e.crtc[0x07] |= 0x10;  /* split off */
    e.plane[0][0] = 0x80; e.plane[2][0] = 0x80;   /* line 0, pixel 0 -> idx5 */
    e.plane[0][1] = 0x80; e.plane[2][1] = 0x80;   /* line 1 */
    e.plane[0][2] = 0x80; e.plane[2][2] = 0x80;   /* line 2 */

    static ega_journal_t j;
    ega_journal_reset(&j);
    /* at scanline 1 the guest remaps palette index 5 to white: index then data */
    ega_journal_record(&j, 1, EGA_PORT_AC, 0x05);
    ega_journal_record(&j, 1, EGA_PORT_AC, 0x3F);

    static ega_t scratch;
    scratch = e;                        /* register state at frame start */
    ega_build_frame_journal(&scratch, &j, &f, 8, 3);
    uint32_t img3[24];
    ega_render(&e, &f, img3);
    check(img3[0] == ega_color_to_rgba(0x05),
        "journal: line 0 (before the write) keeps the base palette");
    check(img3[8] == ega_color_to_rgba(0x3F),
        "journal: line 1 (at the write) picks up the new palette");
    check(img3[16] == ega_color_to_rgba(0x3F),
        "journal: line 2 (after the write) keeps the new palette");

    /* split screen: the CRTC Line Compare register resets the display address to
     * zero below the split, so a scrolled top panel sits over a static bottom
     * panel that scans from address 0. Lay four distinct pixel-0 colours at plane
     * offsets 0-3, start the top panel at offset 2, and split after line 1. */
    ega_reset(&e);
    e.ac[1] = 0x01; e.ac[2] = 0x02; e.ac[3] = 0x03; e.ac[4] = 0x04;
    e.plane[0][0] = 0x80;                          /* offset 0: index 1 */
    e.plane[1][1] = 0x80;                          /* offset 1: index 2 */
    e.plane[0][2] = 0x80; e.plane[1][2] = 0x80;    /* offset 2: index 3 */
    e.plane[2][3] = 0x80;                          /* offset 3: index 4 */
    e.crtc[CRTC_START_LO] = 2;                     /* top panel starts at offset 2 */
    e.crtc[0x18] = 1;                              /* line compare: split after line 1 */
    ega_build_frame(&e, &f, 8, 4);
    uint32_t spl[32];
    ega_render(&e, &f, spl);
    check(spl[0]  == ega_color_to_rgba(0x03),
        "split: top line reads from the scrolled start address");
    check(spl[8]  == ega_color_to_rgba(0x04),
        "split: the last line above the split is still scrolled");
    check(spl[16] == ega_color_to_rgba(0x01),
        "split: the first line below the split reads from address 0");
    check(spl[24] == ega_color_to_rgba(0x02),
        "split: the bottom panel scans forward from address 0");

    /* horizontal pel panning: the Attribute Controller Pel Panning register
     * shifts the image left by 0-7 pixels. One bright pixel sits at source
     * position 3; panning by two should move it to displayed position 1. */
    ega_reset(&e);
    e.crtc[0x18] = 0xFF; e.crtc[0x07] |= 0x10;  /* split off */
    e.ac[1] = 0x01;
    e.plane[0][0] = 0x10;                       /* source pixel 3 -> index 1 */
    uint32_t prow[8];

    e.ac[AC_PEL_PAN] = 0;
    ega_build_frame(&e, &f, 8, 1);
    check(f.line[0].pel_pan == 0, "pel pan: the register is captured per line");
    ega_render(&e, &f, prow);
    check(prow[3] == ega_color_to_rgba(0x01),
        "pel pan 0: the bright pixel is at its source position");
    check(prow[1] == ega_color_to_rgba(0x00), "pel pan 0: position 1 is background");

    e.ac[AC_PEL_PAN] = 2;
    ega_build_frame(&e, &f, 8, 1);
    ega_render(&e, &f, prow);
    check(prow[1] == ega_color_to_rgba(0x01),
        "pel pan 2: the image is shifted left by two pixels");
    check(prow[3] == ega_color_to_rgba(0x00),
        "pel pan 2: the original position is now background");

    /* CRTC register 0x11 bit 7 write-protects registers 0-7 (IBM EGA). */
    {
        ega_t cp;
        ega_reset(&cp);
        /* program reg 0 and the protect through the I/O ports */
        ega_io_write(&cp, EGA_PORT_CRTC_INDEX, 0x00);
        ega_io_write(&cp, EGA_PORT_CRTC_DATA, 0x5B);
        check(cp.crtc[0x00] == 0x5B, "CRTC reg 0 writes through when unprotected");

        ega_io_write(&cp, EGA_PORT_CRTC_INDEX, 0x11);
        ega_io_write(&cp, EGA_PORT_CRTC_DATA, 0x80);     /* set protect */
        check((cp.crtc[0x11] & 0x80) != 0, "reg 0x11 itself is never protected");

        ega_io_write(&cp, EGA_PORT_CRTC_INDEX, 0x00);
        ega_io_write(&cp, EGA_PORT_CRTC_DATA, 0x2A);     /* blocked */
        check(cp.crtc[0x00] == 0x5B, "protect drops a write to reg 0");
        ega_io_write(&cp, EGA_PORT_CRTC_INDEX, 0x07);
        ega_io_write(&cp, EGA_PORT_CRTC_DATA, 0x11);     /* blocked */
        check(cp.crtc[0x07] == 0x00, "protect drops a write to reg 7");

        /* reg 8 is above the protected range and still writes through */
        ega_io_write(&cp, EGA_PORT_CRTC_INDEX, 0x08);
        ega_io_write(&cp, EGA_PORT_CRTC_DATA, 0x63);
        check(cp.crtc[0x08] == 0x63, "protect leaves reg 8 and up writable");

        /* clearing the protect lets reg 0-7 write again */
        ega_io_write(&cp, EGA_PORT_CRTC_INDEX, 0x11);
        ega_io_write(&cp, EGA_PORT_CRTC_DATA, 0x00);
        ega_io_write(&cp, EGA_PORT_CRTC_INDEX, 0x00);
        ega_io_write(&cp, EGA_PORT_CRTC_DATA, 0x2A);
        check(cp.crtc[0x00] == 0x2A, "clearing the protect restores reg 0 writes");
    }

    if (failures) {
        printf("\n%d check(s) FAILED\n", failures);
        return 1;
    }
    printf("\nall EGA core checks passed\n");
    return 0;
}
