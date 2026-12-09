/* ega.h - IBM EGA planar memory engine and register core (host-independent) */
#ifndef EGA_H
#define EGA_H

#include <stdint.h>
#include <stdbool.h>

/*
 * The core of an IBM EGA: four 64 KB bit planes plus the four latch registers,
 * and the Graphics Controller and Sequencer logic that every CPU access to the
 * video aperture passes through. This is the part that makes EGA unlike the
 * flat-window CGA/MDA/HGC cards: the CPU never touches a plane directly. A write
 * is transformed by the set/reset, data-rotate, ALU, bit-mask, and map-mask
 * machinery before it lands in the planes; a read loads all four latches and
 * returns either one selected plane or a color-compare result.
 *
 * This module is pure: no SDL, no bus, no rendering. The caller routes the
 * aperture to ega_mem_read / ega_mem_write (through the bus memory-handler
 * table) and forwards the Graphics Controller and Sequencer I/O ports to
 * ega_io_read / ega_io_write. Rendering, the Attribute Controller, the CRTC,
 * and the ATI Wonder 800 extensions are layered on top separately.
 */

#define EGA_PLANES      4
#define EGA_PLANE_SIZE  0x10000     /* 64 KB per plane, 256 KB total */
#define EGA_PLANE_MASK  0xFFFF

/* Graphics Controller registers (index at 3CEh, data at 3CFh). */
#define GC_SET_RESET    0x00    /* per-plane set/reset value (bits 0-3) */
#define GC_ENABLE_SR    0x01    /* per-plane enable set/reset (bits 0-3) */
#define GC_COLOR_CMP    0x02    /* color compare value (bits 0-3) */
#define GC_DATA_ROTATE  0x03    /* bits 0-2 rotate count, bits 3-4 ALU function */
#define GC_READ_MAP     0x04    /* read map select (bits 0-1) */
#define GC_MODE         0x05    /* write mode (0-1), read mode (3), odd/even (4) */
#define GC_MISC         0x06    /* alpha disable (0), chain o/e (1), map sel (2-3) */
#define GC_COLOR_DC     0x07    /* color don't care (bits 0-3) */
#define GC_BITMASK      0x08    /* bit mask (bits 0-7) */
#define GC_NUM_REGS     9

/* Sequencer registers (index at 3C4h, data at 3C5h). */
#define SEQ_RESET       0x00
#define SEQ_CLOCK       0x01
#define SEQ_MAP_MASK    0x02    /* per-plane write enable (bits 0-3) */
#define SEQ_CHARMAP     0x03
#define SEQ_MEM_MODE    0x04
#define SEQ_NUM_REGS    5

/* CRTC registers (index at 3D4h/3B4h, data at 3D5h/3B5h). The subset the
 * renderer needs; the array holds the whole 6845-superset index space. */
#define CRTC_CURSOR_START   0x0A    /* bits 0-4 start scanline, bit 5 disable */
#define CRTC_CURSOR_END     0x0B    /* bits 0-4 end scanline */
#define CRTC_START_HI       0x0C
#define CRTC_START_LO       0x0D
#define CRTC_CURSOR_HI      0x0E    /* cursor location, high byte */
#define CRTC_CURSOR_LO      0x0F    /* cursor location, low byte */
#define CRTC_OFFSET         0x13    /* words per scanline (byte stride = x2) */
#define CRTC_NUM_REGS       0x19

/* Attribute Controller registers (index and data share port 3C0h). */
#define AC_PALETTE0         0x00    /* 0x00-0x0F: 16 palette entries (6-bit) */
#define AC_MODE             0x10
#define AC_OVERSCAN         0x11
#define AC_PLANE_ENABLE     0x12
#define AC_PEL_PAN          0x13
#define AC_COLOR_SELECT     0x14
#define AC_NUM_REGS         0x15

/* I/O ports handled by this core. */
#define EGA_PORT_SEQ_INDEX  0x3C4
#define EGA_PORT_SEQ_DATA   0x3C5
#define EGA_PORT_GC_INDEX   0x3CE
#define EGA_PORT_GC_DATA    0x3CF
#define EGA_PORT_AC         0x3C0   /* index and data behind the flip-flop */
#define EGA_PORT_AC_READ    0x3C1   /* AC data read */
#define EGA_PORT_MISC_WRITE 0x3C2   /* Miscellaneous Output write */
#define EGA_PORT_STATUS0    0x3C2   /* Input Status 0 (read side of 3C2) */
#define EGA_PORT_MISC_READ  0x3CC   /* Miscellaneous Output read */
#define EGA_PORT_CRTC_INDEX 0x3D4   /* color; 3B4h mono */
#define EGA_PORT_CRTC_DATA  0x3D5   /* color; 3B5h mono */
#define EGA_PORT_CRTC_INDEX_MONO 0x3B4
#define EGA_PORT_CRTC_DATA_MONO  0x3B5
#define EGA_PORT_STATUS1    0x3DA   /* Input Status 1 (color); 3BA mono */
#define EGA_PORT_STATUS1_MONO 0x3BA

typedef struct ega {
    uint8_t plane[EGA_PLANES][EGA_PLANE_SIZE];
    uint8_t latch[EGA_PLANES];

    uint8_t gc[GC_NUM_REGS];    /* Graphics Controller registers */
    uint8_t gc_index;
    uint8_t seq[SEQ_NUM_REGS];  /* Sequencer registers */
    uint8_t seq_index;
    uint8_t crtc[CRTC_NUM_REGS];/* CRTC registers */
    uint8_t crtc_index;
    uint8_t ac[AC_NUM_REGS];    /* Attribute Controller registers */
    uint8_t ac_index;
    bool    ac_flipflop;        /* false: next 3C0 write is the index */
    uint8_t misc_output;        /* Miscellaneous Output register */
    uint8_t status1;            /* Input Status 1 toggler (retrace polling) */
    uint8_t sense_sw;           /* 4 config switches sensed via Input Status 0 */
    uint32_t blink;             /* frame counter the host advances; drives the
                                 * text-cursor blink in ega_render_text */
} ega_t;

/*
 * One scanline's worth of effective display state: where its pixels start in
 * the planes, the row stride, and the 16-entry palette into the 64-color EGA
 * space. A frame is an array of these, one per output line. Raster effects
 * (split screen, copper bars, hardware scroll) are just lines whose state
 * differs; the renderer never reads the live registers.
 */
typedef struct ega_line_state {
    uint32_t start_addr;        /* byte offset into each plane for this line */
    uint16_t offset;            /* byte stride to the next line */
    uint8_t  palette[16];       /* 4-bit pixel -> 6-bit EGA color */
    uint8_t  pel_pan;           /* horizontal pel pan: shift left 0-7 pixels */
} ega_line_state_t;

/* The widest and tallest extents the renderer supports. 1056 covers the ATI
 * enhanced 132-column modes (132 cells * 8); 600 covers 800x600. The IBM core
 * modes top out at 640x350, so this headroom is for the Wonder 800 cut. */
#define EGA_MAX_W 1056
#define EGA_MAX_H 600

typedef struct ega_frame {
    int width;
    int height;
    ega_line_state_t line[EGA_MAX_H];
} ega_frame_t;

/*
 * A frame's register-write journal. The host records each write to an EGA
 * register against the scanline the beam was on when it happened, in time
 * order. Replaying the journal reconstructs the per-line state table, so a
 * raster effect a program produces (a per-line palette gradient, say) is
 * captured instead of collapsing to one state. This is how the live display
 * turns mid-frame register changes into the display list.
 */
#define EGA_JOURNAL_MAX 2048

typedef struct ega_journal_entry {
    int16_t  scanline;
    uint16_t port;
    uint8_t  val;
} ega_journal_entry_t;

typedef struct ega_journal {
    ega_journal_entry_t e[EGA_JOURNAL_MAX];
    int count;
} ega_journal_t;

/* Power-on reset: clear the planes, latches, and registers. */
void ega_reset(ega_t *e);

/*
 * Set the four configuration switches the BIOS senses through Input Status 0.
 * The low four bits are SW1-SW4: bit n is the level the BIOS reads for switch
 * n+1 when the Miscellaneous Output clock-select field selects it. These tell
 * the card BIOS which monitor is attached, which gates the modes it offers.
 */
void ega_set_switches(ega_t *e, uint8_t sw);

/* Graphics Controller and Sequencer I/O (ports 3C4/3C5 and 3CE/3CF). */
void ega_io_write(ega_t *e, uint16_t port, uint8_t val);
uint8_t ega_io_read(ega_t *e, uint16_t port);

/*
 * The physical aperture the card currently decodes, from the Graphics
 * Controller Miscellaneous register's memory-map-select field. Returns the base
 * address and, through size, its length. The caller uses this to register the
 * range with the bus.
 */
uint32_t ega_aperture(const ega_t *e, uint32_t *size);

/*
 * A CPU read from the aperture. Loads all four latches from the addressed
 * location and returns the Graphics Controller read result: read mode 0 returns
 * the selected plane, read mode 1 the color compare.
 */
uint8_t ega_mem_read(ega_t *e, uint32_t addr);

/*
 * A CPU write to the aperture. Runs the Graphics Controller write path (write
 * modes 0, 1, and 2) through the latches, set/reset, data rotate, ALU function,
 * bit mask, and the Sequencer map mask, and deposits the result into the
 * enabled planes.
 */
void ega_mem_write(ega_t *e, uint32_t addr, uint8_t val);

/* Convert a 6-bit EGA color to a 0xAARRGGBB pixel (alpha forced opaque). */
uint32_t ega_color_to_rgba(uint8_t ega6);

/*
 * Fill a frame for the no-raster-effect case: every output line gets the start
 * address and offset from the current CRTC registers (line y starts offset
 * bytes after line y-1) and a copy of the current Attribute Controller palette.
 * width and height are the visible geometry, decided by the caller from the
 * mode. The caller may then vary individual lines to model a raster effect.
 */
void ega_build_frame(const ega_t *e, ega_frame_t *f, int width, int height);

/* Clear a journal at the start of a frame. */
void ega_journal_reset(ega_journal_t *j);

/* Record one register write at the current scanline (dropped if the journal is
 * full). The host calls this from the EGA I/O write path. */
void ega_journal_record(ega_journal_t *j, int scanline, uint16_t port,
    uint8_t val);

/*
 * Build a frame by replaying a journal. scratch holds the register state as of
 * the start of the frame; it is mutated as the journal replays. For each output
 * line, every journal entry at or before that scanline is applied, then the
 * line's palette and stride are snapshotted. The line start address uses the
 * frame-start CRTC start plus the row stride; mid-frame start-address and
 * line-compare effects (scroll, split screen) are a later refinement.
 */
void ega_build_frame_journal(ega_t *scratch, const ega_journal_t *j,
    ega_frame_t *f, int width, int height);

/*
 * Render a frame to a width*height array of 0xAARRGGBB pixels. Pure: the pixel
 * at (x, y) is assembled from the four planes at line[y]'s start address and
 * mapped through line[y]'s palette. This is the per-pixel function a fragment
 * shader would run.
 */
void ega_render(const ega_t *e, const ega_frame_t *f, uint32_t *rgba);

/* CGA-compatible graphics modes (4/5/6): detection and a direct renderer that
 * reads the odd/even frame buffer out of planes 0 and 1. */
bool ega_is_cga_graphics(const ega_t *e);
void ega_render_cga(const ega_t *e, uint32_t *rgba);

/* Render the odd/even CGA frame buffer at an explicit geometry, for the ATI
 * Wonder CGA-emulation path where the resolution comes from the CGA mode
 * register (3D8h) rather than the EGA Graphics Controller. two_bpp selects the
 * 320-wide four-colour layout; otherwise the 640-wide two-colour layout. */
void ega_render_cga_at(const ega_t *e, uint32_t *rgba, int w, int h,
                       int two_bpp);

/* Hercules-style monochrome graphics (ATI Wonder Hercules emulation): a flat
 * 720x348 one-bit page held linearly in plane 0, with the scan lines split
 * across four interleaved 8 KB banks. Rendered as white on black; the display
 * layer applies the monitor phosphor. */
#define EGA_HERC_W 720
#define EGA_HERC_H 348
void ega_render_herc(const ega_t *e, uint32_t *rgba);

/* True when the card is in an alphanumeric (text) mode rather than graphics,
 * from the Graphics Controller Miscellaneous register. */
bool ega_is_text(const ega_t *e);

/*
 * The visible graphics geometry from the CRTC: the pixel width from the
 * horizontal display-end, the height from the vertical display-end and its two
 * overflow bits. Reaches the ATI enhanced extents (640x480, 800x600) as well as
 * the IBM modes; falls back to 640x350 when the registers are not yet
 * programmed. Either pointer may be NULL.
 */
void ega_geometry(const ega_t *e, int *w, int *h);

/*
 * The visible geometry of the current text mode, derived from the CRTC: the
 * character columns and rows and the pixel width and height (cells are 8 wide).
 * Any pointer may be NULL.
 */
void ega_text_geometry(const ega_t *e, int *cols, int *rows, int *w, int *h);

/*
 * Render the current text mode into a width*height RGBA buffer (geometry from
 * ega_text_geometry). Character codes come from plane 0, attributes from plane
 * 1, and the font glyphs from plane 2; the attribute's low nibble and high bits
 * index the Attribute Controller palette for the foreground and background.
 */
void ega_render_text(const ega_t *e, uint32_t *rgba);

#endif /* EGA_H */
