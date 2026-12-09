/* ega.c - IBM EGA planar memory engine and register core */
#include "ega.h"

#include <string.h>

/* The 16 default Attribute Controller palette values: the EGA 6-bit colors
 * that reproduce the CGA 16-color set. */
static const uint8_t ega_default_palette[16] = {
    0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x14, 0x07,
    0x38, 0x39, 0x3A, 0x3B, 0x3C, 0x3D, 0x3E, 0x3F,
};

void ega_reset(ega_t *e)
{
    uint8_t sw = e->sense_sw;       /* the switch block is a strap, not cleared */
    memset(e, 0, sizeof(*e));
    for (int i = 0; i < 16; i++)
        e->ac[i] = ega_default_palette[i];
    e->sense_sw = sw;
}

void ega_set_switches(ega_t *e, uint8_t sw)
{
    e->sense_sw = sw & 0x0F;
}

/****************************************************************
 * Graphics Controller and Sequencer I/O
 ****************************************************************/

void ega_io_write(ega_t *e, uint16_t port, uint8_t val)
{
    switch (port) {
    case EGA_PORT_SEQ_INDEX:
        e->seq_index = val & 0x1F;
        break;
    case EGA_PORT_SEQ_DATA:
        if (e->seq_index < SEQ_NUM_REGS)
            e->seq[e->seq_index] = val;
        break;
    case EGA_PORT_GC_INDEX:
        e->gc_index = val & 0x0F;
        break;
    case EGA_PORT_GC_DATA:
        if (e->gc_index < GC_NUM_REGS)
            e->gc[e->gc_index] = val;
        break;
    case EGA_PORT_AC:
        /*
         * One port carries both the index and the data, selected by a flip-flop
         * that a read of Input Status 1 resets to the index phase. The index
         * write also carries bit 5 (palette address source); only the low five
         * bits select a register.
         */
        if (!e->ac_flipflop)
            e->ac_index = val & 0x1F;
        else if (e->ac_index < AC_NUM_REGS)
            e->ac[e->ac_index] = val;
        e->ac_flipflop = !e->ac_flipflop;
        break;
    case EGA_PORT_MISC_WRITE:
        e->misc_output = val;
        break;
    case EGA_PORT_CRTC_INDEX:
    case EGA_PORT_CRTC_INDEX_MONO:
        e->crtc_index = val & 0x1F;
        break;
    case EGA_PORT_CRTC_DATA:
    case EGA_PORT_CRTC_DATA_MONO:
        if (e->crtc_index < CRTC_NUM_REGS) {
            /* CRTC register 0x11 bit 7 write-protects registers 0-7, exactly as
             * on the IBM EGA: with it set, a guest's writes to the horizontal
             * and vertical timing registers are dropped so the programmed mode
             * is not disturbed. The write to 0x11 itself is never protected. */
            if (e->crtc_index <= 0x07 && (e->crtc[0x11] & 0x80))
                break;
            e->crtc[e->crtc_index] = val;
        }
        break;
    default:
        break;
    }
}

uint8_t ega_io_read(ega_t *e, uint16_t port)
{
    switch (port) {
    case EGA_PORT_SEQ_INDEX:
        return e->seq_index;
    case EGA_PORT_SEQ_DATA:
        return e->seq_index < SEQ_NUM_REGS ? e->seq[e->seq_index] : 0xFF;
    case EGA_PORT_GC_INDEX:
        return e->gc_index;
    case EGA_PORT_GC_DATA:
        return e->gc_index < GC_NUM_REGS ? e->gc[e->gc_index] : 0xFF;
    case EGA_PORT_AC:
        return e->ac_index;
    case EGA_PORT_AC_READ:
        return e->ac_index < AC_NUM_REGS ? e->ac[e->ac_index] : 0xFF;
    case EGA_PORT_MISC_READ:
        return e->misc_output;
    case EGA_PORT_STATUS0: {
        /*
         * Input Status 0. Bit 4 is the switch sense: the level of the one
         * configuration switch selected by the Miscellaneous Output clock-select
         * field (bits 3-2). The BIOS cycles that field through 3,2,1,0 and reads
         * this bit each time to assemble the four-switch monitor code. Bit 7 is
         * the CRT (vertical-retrace) interrupt, tracked off the retrace toggler.
         */
        int cs = (e->misc_output >> 2) & 3;
        /* Only bit 4 (switch sense) and bit 7 (CRT interrupt) are driven; the
         * other lines read high, as the card leaves them. */
        uint8_t v = 0x6F;
        if ((e->sense_sw >> cs) & 1)
            v |= 0x10;
        else
            v &= ~0x10;
        if (e->status1 & 0x08)
            v |= 0x80;
        return v;
    }
    case EGA_PORT_CRTC_INDEX:
    case EGA_PORT_CRTC_INDEX_MONO:
        return e->crtc_index;
    case EGA_PORT_CRTC_DATA:
    case EGA_PORT_CRTC_DATA_MONO:
        return e->crtc_index < CRTC_NUM_REGS ? e->crtc[e->crtc_index] : 0xFF;
    case EGA_PORT_STATUS1:
    case EGA_PORT_STATUS1_MONO:
        /*
         * A status read resets the Attribute Controller flip-flop to the index
         * phase. Real retrace timing comes with the display clock; until then,
         * toggle the display-enable (bit 0) and vertical-retrace (bit 3) bits on
         * each read so BIOS and driver loops that poll for a retrace edge make
         * progress instead of spinning forever.
         */
        e->ac_flipflop = false;
        e->status1 ^= 0x09;
        return e->status1;
    default:
        return 0xFF;
    }
}

/****************************************************************
 * Aperture and memory access
 ****************************************************************/

uint32_t ega_aperture(const ega_t *e, uint32_t *size)
{
    /* Graphics Controller Miscellaneous register bits 3-2 select the window. */
    switch ((e->gc[GC_MISC] >> 2) & 3) {
    case 0: if (size) *size = 0x20000; return 0xA0000;  /* A0000-BFFFF 128K */
    case 1: if (size) *size = 0x10000; return 0xA0000;  /* A0000-AFFFF  64K */
    case 2: if (size) *size = 0x08000; return 0xB0000;  /* B0000-B7FFF  32K */
    default: if (size) *size = 0x08000; return 0xB8000; /* B8000-BFFFF  32K */
    }
}

/* Whether an address falls inside the window the card currently decodes. The
 * Graphics Controller memory-map-select field narrows the aperture; the card
 * does not drive the bus outside its window, so an access there must not reach
 * the planes (otherwise it wraps and aliases onto in-window memory). */
static bool in_aperture(const ega_t *e, uint32_t addr)
{
    uint32_t size;
    uint32_t base = ega_aperture(e, &size);
    return addr >= base && addr < base + size;
}

/* Offset into each plane for a physical aperture address. */
static uint32_t plane_offset(const ega_t *e, uint32_t addr)
{
    uint32_t base = ega_aperture(e, NULL);
    return (addr - base) & EGA_PLANE_MASK;
}

static uint8_t rotate_right(uint8_t v, int count)
{
    count &= 7;
    if (count == 0)
        return v;
    return (uint8_t)((v >> count) | (v << (8 - count)));
}

/* Combine an input byte with the latch using the ALU function (GC reg 3). */
static uint8_t alu(uint8_t in, uint8_t latch, int func)
{
    switch (func & 3) {
    case 1:  return in & latch;
    case 2:  return in | latch;
    case 3:  return in ^ latch;
    default: return in;
    }
}

/* Odd/even addressing (text): the Graphics Controller Misc "chain odd/even" bit
 * routes even host addresses to the even planes and odd addresses to the odd
 * planes, with the plane offset halved. This is how character codes (plane 0)
 * and attributes (plane 1) interleave in the text aperture. The Sequencer
 * Memory Mode register's odd/even bit (04h bit 2) gates it as well: setting that
 * bit selects sequential addressing, which turns odd/even off even while the
 * Graphics Controller still requests it. The standard BIOS mode-set programs
 * the two consistently (text clears it, graphics sets it); honouring it lets a
 * program switch addressing through the Sequencer the way real hardware does. */
static bool odd_even(const ega_t *e)
{
    return (e->gc[GC_MISC] & 0x02) && !(e->seq[SEQ_MEM_MODE] & 0x04);
}

uint8_t ega_mem_read(ega_t *e, uint32_t addr)
{
    if (!in_aperture(e, addr))
        return 0xFF;                    /* outside the decoded window: open bus */

    uint32_t off = plane_offset(e, addr);

    if (odd_even(e)) {
        /* even address -> plane 0, odd -> plane 1, offset halved */
        uint32_t poff = (off >> 1) & EGA_PLANE_MASK;
        int parity = off & 1;
        for (int p = 0; p < EGA_PLANES; p++)
            e->latch[p] = e->plane[p][poff];
        return e->plane[parity][poff];
    }

    /* every read loads all four latches */
    for (int p = 0; p < EGA_PLANES; p++)
        e->latch[p] = e->plane[p][off];

    if (e->gc[GC_MODE] & 0x08) {
        /* read mode 1: per-bit color compare against the latched planes */
        uint8_t dc = e->gc[GC_COLOR_DC] & 0x0F;
        uint8_t cmp = e->gc[GC_COLOR_CMP] & 0x0F;
        uint8_t result = 0;
        for (int b = 0; b < 8; b++) {
            bool match = true;
            for (int p = 0; p < EGA_PLANES; p++) {
                if (!((dc >> p) & 1))
                    continue;           /* this plane is a don't-care */
                int actual = (e->latch[p] >> b) & 1;
                int expect = (cmp >> p) & 1;
                if (actual != expect) {
                    match = false;
                    break;
                }
            }
            if (match)
                result |= (uint8_t)(1 << b);
        }
        return result;
    }

    /* read mode 0: the selected plane */
    return e->latch[e->gc[GC_READ_MAP] & 3];
}

void ega_mem_write(ega_t *e, uint32_t addr, uint8_t val)
{
    if (!in_aperture(e, addr))
        return;                         /* outside the decoded window: ignored */

    uint32_t off = plane_offset(e, addr);
    uint8_t map_mask = e->seq[SEQ_MAP_MASK] & 0x0F;

    if (odd_even(e)) {
        /*
         * Even addresses land in the even planes (0, 2), odd in the odd planes
         * (1, 3), gated by the map mask, at the halved offset. A text write runs
         * with a straight data path (write mode 0, full bit mask), so the byte
         * is stored directly rather than through the ALU.
         */
        uint32_t poff = (off >> 1) & EGA_PLANE_MASK;
        int parity = off & 1;
        for (int p = 0; p < EGA_PLANES; p++) {
            if ((p & 1) == parity && ((map_mask >> p) & 1))
                e->plane[p][poff] = val;
        }
        return;
    }

    int mode = e->gc[GC_MODE] & 3;

    uint8_t out[EGA_PLANES];

    if (mode == 1) {
        /* write mode 1: copy the latches straight to the planes */
        for (int p = 0; p < EGA_PLANES; p++)
            out[p] = e->latch[p];
    } else {
        int func = (e->gc[GC_DATA_ROTATE] >> 3) & 3;
        uint8_t bitmask = e->gc[GC_BITMASK];
        uint8_t set_reset = e->gc[GC_SET_RESET] & 0x0F;
        uint8_t enable_sr = e->gc[GC_ENABLE_SR] & 0x0F;

        /* per-plane input byte before the ALU */
        uint8_t in[EGA_PLANES];
        if (mode == 2) {
            /* write mode 2: each plane's input is a bit of the color value */
            for (int p = 0; p < EGA_PLANES; p++)
                in[p] = ((val >> p) & 1) ? 0xFF : 0x00;
        } else {
            /* write mode 0: the rotated data, or a set/reset expansion */
            uint8_t data = rotate_right(val, e->gc[GC_DATA_ROTATE] & 7);
            for (int p = 0; p < EGA_PLANES; p++) {
                if ((enable_sr >> p) & 1)
                    in[p] = ((set_reset >> p) & 1) ? 0xFF : 0x00;
                else
                    in[p] = data;
            }
        }

        for (int p = 0; p < EGA_PLANES; p++) {
            uint8_t r = alu(in[p], e->latch[p], func);
            out[p] = (uint8_t)((r & bitmask) | (e->latch[p] & ~bitmask));
        }
    }

    /* the Sequencer map mask gates which planes actually take the write */
    for (int p = 0; p < EGA_PLANES; p++) {
        if ((map_mask >> p) & 1)
            e->plane[p][off] = out[p];
    }
}

/****************************************************************
 * Rendering: a pure function of the planes and a per-line state table
 ****************************************************************/

uint32_t ega_color_to_rgba(uint8_t c)
{
    /*
     * The 6-bit EGA color is two bits per channel. The low three bits are the
     * primary (strong) R, G, B and the high three are the secondary (dim) ones,
     * so each channel is a 2-bit level scaled across 0, 85, 170, 255.
     */
    int r = (((c >> 2) & 1) * 2 + ((c >> 5) & 1)) * 85;
    int g = (((c >> 1) & 1) * 2 + ((c >> 4) & 1)) * 85;
    int b = (((c >> 0) & 1) * 2 + ((c >> 3) & 1)) * 85;
    return 0xFF000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

/*
 * The scan line at which the CRTC resets the display address to zero (split
 * screen): the Line Compare register (18h) plus bit 8 from the Overflow register
 * (07h bit 4). A mode with no split programs this to its maximum, 0x1FF on the
 * 9-bit EGA, so that value is the disabled sentinel. Below the split the bottom
 * panel scans from address zero, which is how a scrolling field keeps a static
 * status panel beneath it.
 */
#define EGA_LINE_COMPARE_OFF 0x1FF

static uint32_t ega_line_compare(const ega_t *e)
{
    return e->crtc[0x18] | ((e->crtc[0x07] & 0x10) ? 0x100u : 0u);
}

/* The plane byte offset where output line y begins, honouring the split. */
static uint32_t line_start_addr(const ega_t *e, uint32_t start, uint16_t stride,
    int y)
{
    uint32_t lc = ega_line_compare(e);
    if (lc != EGA_LINE_COMPARE_OFF && (uint32_t)y > lc)
        return ((uint32_t)(y - (int)lc - 1) * stride) & EGA_PLANE_MASK;
    return (start + (uint32_t)y * stride) & EGA_PLANE_MASK;
}

/*
 * The horizontal pel panning for output line y: the Attribute Controller's
 * Horizontal Pel Panning register (13h) shifts the image left by 0-7 pixels.
 * The Attribute Mode Control "Pixel Panning Mode" bit (10h bit 5) forces the
 * pan to zero below a split, so the static bottom panel is not also shifted.
 */
static uint8_t line_pel_pan(const ega_t *e, int y)
{
    uint8_t pan = e->ac[AC_PEL_PAN] & 0x0F;
    uint32_t lc = ega_line_compare(e);
    if ((e->ac[AC_MODE] & 0x20) && lc != EGA_LINE_COMPARE_OFF &&
        (uint32_t)y > lc)
        pan = 0;
    return pan;
}

void ega_build_frame(const ega_t *e, ega_frame_t *f, int width, int height)
{
    if (width > EGA_MAX_W)
        width = EGA_MAX_W;
    if (height > EGA_MAX_H)
        height = EGA_MAX_H;
    f->width = width;
    f->height = height;

    uint32_t start = ((uint32_t)e->crtc[CRTC_START_HI] << 8) |
                     e->crtc[CRTC_START_LO];
    /* the CRTC Offset is in words; the byte stride is twice that. A zero offset
     * (registers not programmed yet) falls back to one byte per 8 pixels. */
    uint16_t stride = (uint16_t)(e->crtc[CRTC_OFFSET] * 2);
    if (stride == 0)
        stride = (uint16_t)((width + 7) / 8);

    for (int y = 0; y < height; y++) {
        ega_line_state_t *ls = &f->line[y];
        ls->start_addr = line_start_addr(e, start, stride, y);
        ls->offset = stride;
        ls->pel_pan = line_pel_pan(e, y);
        for (int i = 0; i < 16; i++)
            ls->palette[i] = e->ac[i] & 0x3F;
    }
}

void ega_journal_reset(ega_journal_t *j)
{
    j->count = 0;
}

void ega_journal_record(ega_journal_t *j, int scanline, uint16_t port,
    uint8_t val)
{
    if (j->count >= EGA_JOURNAL_MAX)
        return;
    ega_journal_entry_t *e = &j->e[j->count++];
    e->scanline = (int16_t)scanline;
    e->port = port;
    e->val = val;
}

/* Snapshot the render state for one line from the current registers. */
static void snapshot_line(const ega_t *e, ega_line_state_t *ls,
    uint32_t start, int y)
{
    uint16_t stride = (uint16_t)(e->crtc[CRTC_OFFSET] * 2);
    if (stride == 0)
        stride = 1;
    ls->start_addr = line_start_addr(e, start, stride, y);
    ls->offset = stride;
    ls->pel_pan = line_pel_pan(e, y);
    for (int i = 0; i < 16; i++)
        ls->palette[i] = e->ac[i] & 0x3F;
}

void ega_build_frame_journal(ega_t *scratch, const ega_journal_t *j,
    ega_frame_t *f, int width, int height)
{
    if (width > EGA_MAX_W)
        width = EGA_MAX_W;
    if (height > EGA_MAX_H)
        height = EGA_MAX_H;
    f->width = width;
    f->height = height;

    /* line positions come from the frame-start CRTC start address */
    uint32_t start = ((uint32_t)scratch->crtc[CRTC_START_HI] << 8) |
                     scratch->crtc[CRTC_START_LO];

    int ji = 0;
    for (int y = 0; y < height; y++) {
        /* apply every write that happened at or before this scanline */
        while (ji < j->count && j->e[ji].scanline <= y) {
            ega_io_write(scratch, j->e[ji].port, j->e[ji].val);
            ji++;
        }
        snapshot_line(scratch, &f->line[y], start, y);
    }
}

bool ega_is_text(const ega_t *e)
{
    /* Graphics Controller Misc bit 0: 1 = graphics, 0 = alphanumeric (text) */
    return (e->gc[GC_MISC] & 0x01) == 0;
}

void ega_geometry(const ega_t *e, int *w, int *h)
{
    /* horizontal display end is in character clocks of 8 dots */
    int ww = (e->crtc[0x01] + 1) * 8;
    /* vertical display end is 8 bits plus two overflow bits in CRTC Overflow
     * (reg 07h): bit 1 is vde bit 8, bit 6 is vde bit 9. This reaches the
     * enhanced 480- and 600-line extents as well as the IBM 350-line modes. */
    int vde = e->crtc[0x12]
            + ((e->crtc[0x07] & 0x02) ? 0x100 : 0)
            + ((e->crtc[0x07] & 0x40) ? 0x200 : 0);
    int hh = vde + 1;
    /* fall back to the 640x350 flagship when the registers are not programmed */
    if (ww < 160 || ww > EGA_MAX_W)
        ww = 640;
    if (hh < 100 || hh > EGA_MAX_H)
        hh = 350;
    if (w) *w = ww;
    if (h) *h = hh;
}

void ega_text_geometry(const ega_t *e, int *cols, int *rows, int *w, int *h)
{
    int c = e->crtc[0x01] + 1;              /* horizontal display end + 1 */
    int ch = (e->crtc[0x09] & 0x1F) + 1;    /* max scan line + 1 = cell height */
    int vde = e->crtc[0x12]
            + ((e->crtc[0x07] & 0x02) ? 0x100 : 0)
            + ((e->crtc[0x07] & 0x40) ? 0x200 : 0);
    int r = ch > 0 ? (vde + 1) / ch : 25;

    /* 132 columns is the widest ATI enhanced text mode; keep the pixel width
     * within EGA_MAX_W. 44 rows is the tallest (132x44). */
    if (c < 20 || c > 132) c = 80;
    if (ch < 1 || ch > 32) ch = 14;
    if (r < 1 || r > 50) r = 25;

    if (cols) *cols = c;
    if (rows) *rows = r;
    if (w) *w = c * 8;
    if (h) *h = r * ch;
}

void ega_render_text(const ega_t *e, uint32_t *rgba)
{
    int cols, rows, w, h;
    ega_text_geometry(e, &cols, &rows, &w, &h);
    int ch = h / rows;

    uint32_t start = ((uint32_t)e->crtc[CRTC_START_HI] << 8) |
                     e->crtc[CRTC_START_LO];
    int stride = e->crtc[CRTC_OFFSET] ? e->crtc[CRTC_OFFSET] * 2 : cols;

    /*
     * Hardware text cursor from the CRTC. The cursor sits at one character cell
     * (the cursor-location register pair) and is drawn as foreground-colour scan
     * lines from the cursor-start to the cursor-end row within that cell. Bit 5
     * of the cursor-start register disables it. It blinks: the host advances the
     * blink counter once per frame, and the cursor shows for half of a 32-frame
     * cycle (about 2 Hz at 60 fps), as the CRTC blink logic does.
     */
    bool cursor_en = !(e->crtc[CRTC_CURSOR_START] & 0x20);
    bool cursor_on = cursor_en && (e->blink & 0x10);
    uint32_t cursor_loc = (((uint32_t)e->crtc[CRTC_CURSOR_HI] << 8) |
                           e->crtc[CRTC_CURSOR_LO]) & EGA_PLANE_MASK;
    int cstart = e->crtc[CRTC_CURSOR_START] & 0x1F;
    int cend = e->crtc[CRTC_CURSOR_END] & 0x1F;

    /*
     * Character blink. The Attribute Mode Control register (10h) bit 3 decides
     * what attribute bit 7 means. With blink enabled it marks a blinking cell:
     * its foreground alternates with its background, so the glyph vanishes on
     * the off phase, and the background is one of only eight colours (3-bit
     * index). With blink disabled, bit 7 is instead the high-intensity
     * background bit, giving all sixteen colours as a background. Character
     * blink runs at half the cursor rate, as the CRTC blink chain divides it.
     */
    bool blink_en = (e->ac[AC_MODE] & 0x08) != 0;
    bool char_blink_on = (e->blink & 0x20) != 0;

    /*
     * Character-map select (Sequencer 03h). Plane 2 can hold several font banks;
     * attribute bit 3 chooses between map A and map B, so with two different maps
     * loaded a cell draws from a 512-glyph set (at the cost of the bright-
     * foreground bit). Each 2-bit select indexes a 16 KB bank in plane 2. With
     * both maps equal (the usual case, and the reset state) bit 3 is just the
     * foreground intensity and every cell uses the one font at offset 0.
     */
    uint32_t cmap_a = (uint32_t)((e->seq[SEQ_CHARMAP] >> 2) & 3) * 0x4000;
    uint32_t cmap_b = (uint32_t)(e->seq[SEQ_CHARMAP] & 3) * 0x4000;

    /*
     * Split screen in text mode. The CRTC Line Compare register names a scan
     * line; the character rows at or below it form a bottom panel that scans
     * from address 0, while the rows above keep the scrolled start address. The
     * compare is in scan lines, so it maps to a character row at the cell-height
     * boundary. The maximum compare value (EGA_LINE_COMPARE_OFF) means no split.
     */
    uint32_t lc = ega_line_compare(e);
    int split_row = (lc != EGA_LINE_COMPARE_OFF && ch > 0)
        ? (int)((lc + 1) / (uint32_t)ch) : rows;

    for (int ty = 0; ty < rows; ty++) {
        uint32_t base = start;
        int rty = ty;
        if (ty >= split_row) {          /* bottom panel: scan from address 0 */
            base = 0;
            rty = ty - split_row;
        }
        for (int tx = 0; tx < cols; tx++) {
            uint32_t cell = (base + (uint32_t)rty * stride + tx) & EGA_PLANE_MASK;
            uint8_t code = e->plane[0][cell];      /* character code */
            uint8_t attr = e->plane[1][cell];      /* attribute */
            uint32_t font = (attr & 0x08) ? cmap_a : cmap_b;
            int bg_idx = blink_en ? ((attr >> 4) & 0x07) : ((attr >> 4) & 0x0F);
            uint8_t fg = e->ac[attr & 0x0F] & 0x3F;
            uint8_t bg = e->ac[bg_idx] & 0x3F;
            uint32_t fg_px = ega_color_to_rgba(fg);
            uint32_t bg_px = ega_color_to_rgba(bg);
            /* a blinking character shows only its background on the off phase;
             * the cursor keeps the true foreground regardless */
            uint32_t glyph_px = fg_px;
            if (blink_en && (attr & 0x80) && !char_blink_on)
                glyph_px = bg_px;
            bool cursor_cell = cursor_on && cell == cursor_loc;

            for (int ry = 0; ry < ch; ry++) {
                /* font glyphs live in plane 2, 32 bytes reserved per character,
                 * in the bank attribute bit 3 selected */
                uint8_t glyph = e->plane[2][(font + (uint32_t)code * 32 + ry) &
                    EGA_PLANE_MASK];
                uint32_t *row = rgba + (size_t)(ty * ch + ry) * w + tx * 8;
                /* a cursor scan line overrides the glyph with solid foreground */
                bool cursor_row = cursor_cell && ry >= cstart && ry <= cend;
                for (int rx = 0; rx < 8; rx++) {
                    if (cursor_row)
                        row[rx] = fg_px;
                    else
                        row[rx] = (glyph & (0x80 >> rx)) ? glyph_px : bg_px;
                }
            }
        }
    }
}

void ega_render(const ega_t *e, const ega_frame_t *f, uint32_t *rgba)
{
    for (int y = 0; y < f->height; y++) {
        const ega_line_state_t *ls = &f->line[y];
        uint32_t *row = rgba + (size_t)y * f->width;
        for (int x = 0; x < f->width; x++) {
            /* horizontal pel panning shifts the image left: the displayed pixel
             * x comes from source pixel x + pan */
            int sx = x + ls->pel_pan;
            uint32_t off = (ls->start_addr + (uint32_t)(sx >> 3)) & EGA_PLANE_MASK;
            int bit = 7 - (sx & 7);
            int idx = ((e->plane[0][off] >> bit) & 1)
                    | (((e->plane[1][off] >> bit) & 1) << 1)
                    | (((e->plane[2][off] >> bit) & 1) << 2)
                    | (((e->plane[3][off] >> bit) & 1) << 3);
            row[x] = ega_color_to_rgba(ls->palette[idx]);
        }
    }
}

/*
 * The CGA-compatible graphics modes (4, 5, 6). A graphics mode that chains
 * odd/even addressing is CGA-compatible: the CPU sees the familiar 16 KB CGA
 * frame buffer at B8000 (two interleaved banks, even scan lines at offset 0 and
 * odd scan lines at 0x2000, 80 bytes per line), which the EGA stores across
 * planes 0 and 1 the same way ega_mem_read returns it: frame-buffer byte N is
 * plane[N & 1][N >> 1]. The Graphics Controller shift-interleave bit (Mode
 * register bit 5) selects two bits per pixel (modes 4/5, 320 wide) versus one
 * (mode 6, 640 wide). Each pixel indexes the Attribute Controller palette.
 */
bool ega_is_cga_graphics(const ega_t *e)
{
    return !ega_is_text(e) && (e->gc[GC_MISC] & 0x02);
}

void ega_render_cga_at(const ega_t *e, uint32_t *rgba, int w, int h, int two_bpp)
{
    for (int y = 0; y < h; y++) {
        uint32_t bank = (y & 1) ? 0x2000u : 0u;
        uint32_t rowbase = bank + (uint32_t)(y >> 1) * 80u;
        uint32_t *row = rgba + (size_t)y * w;
        for (int x = 0; x < w; x++) {
            uint32_t n;
            int px;
            if (two_bpp) {
                n = rowbase + (uint32_t)(x >> 2);
                uint8_t b = e->plane[n & 1][(n >> 1) & EGA_PLANE_MASK];
                px = (b >> (6 - 2 * (x & 3))) & 3;
            } else {
                n = rowbase + (uint32_t)(x >> 3);
                uint8_t b = e->plane[n & 1][(n >> 1) & EGA_PLANE_MASK];
                px = (b >> (7 - (x & 7))) & 1;
            }
            row[x] = ega_color_to_rgba(e->ac[px] & 0x3F);
        }
    }
}

void ega_render_cga(const ega_t *e, uint32_t *rgba)
{
    int w, h;
    ega_geometry(e, &w, &h);
    int two_bpp = (e->gc[GC_MODE] & 0x20) != 0;    /* shift-interleave = 4 colour */
    ega_render_cga_at(e, rgba, w, h, two_bpp);
}

/*
 * Render the Hercules-style monochrome graphics page. When the ATI Wonder
 * emulates a Hercules card the B0000 window is a flat 720x348 one-bit frame
 * buffer, which the EGA core holds linearly in plane 0. The Hercules scan
 * lines interleave across four 8 KB banks: scan line y begins at
 * (y & 3) * 0x2000 + (y >> 2) * 90, with 90 bytes (720 pixels) to a line. A
 * set bit is foreground (white here); the monitor phosphor is applied by the
 * display layer.
 */
void ega_render_herc(const ega_t *e, uint32_t *rgba)
{
    uint32_t fg = ega_color_to_rgba(0x3F);
    uint32_t bg = ega_color_to_rgba(0x00);

    for (int y = 0; y < EGA_HERC_H; y++) {
        uint32_t base = (uint32_t)(y & 3) * 0x2000u + (uint32_t)(y >> 2) * 90u;
        uint32_t *row = rgba + (size_t)y * EGA_HERC_W;
        for (int x = 0; x < EGA_HERC_W; x++) {
            uint8_t b = e->plane[0][(base + (uint32_t)(x >> 3)) & EGA_PLANE_MASK];
            row[x] = ((b >> (7 - (x & 7))) & 1) ? fg : bg;
        }
    }
}
