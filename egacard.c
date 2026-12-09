/* egacard.c - EGA card: planar core on the bus, rendered to an SDL window */
#include "egacard.h"
#include "idealpc.h"

#include <stdlib.h>

/* I/O: forward the EGA register ports to the core, and the ATI ports (the
 * 1CEh/1CFh extension index/data and the 3CDh monitor sense) to the Wonder 800
 * extension layer. */
static uint8_t egacard_io_read(idealpc_t *pc, uint16_t port)
{
    egacard_t *ec = pc->ega;
    if (atiega_owns_port(port))
        return atiega_io_read(&ec->ati, port);
    return ega_io_read(&ec->ega, port);
}

/* Which output scanline the beam is on, from the CPU cycle within the frame.
 * Linear across the visible height; good enough to place a raster effect on the
 * line that produced it until true CRTC timing lands. */
static int egacard_scanline(egacard_t *ec)
{
    int clk = ec->pc->turbo ? IDEALPC_CLOCK_HZ_TURBO : IDEALPC_CLOCK_HZ;
    uint64_t cpf = (uint64_t)clk / 60;
    uint64_t cyc = ec->pc->cpu.cycles;
    if (cpf == 0 || cyc <= ec->frame_start_cycle)
        return 0;
    uint64_t line = (cyc - ec->frame_start_cycle) * (uint64_t)ec->fb_h / cpf;
    if (line >= (uint64_t)ec->fb_h)
        line = (uint64_t)ec->fb_h - 1;
    return (int)line;
}

static void egacard_io_write(idealpc_t *pc, uint16_t port, uint8_t val)
{
    egacard_t *ec = pc->ega;
    if (atiega_owns_port(port)) {
        atiega_io_write(&ec->ati, port, val);
        return;
    }
    if (port == 0x3B8) {
        /* Hercules mode-control register: the EGA core does not use it, but the
         * ATI Wonder in Hercules emulation drives it to pick text vs 720x348
         * graphics. Latch it here so the renderer can see the graphics bit. */
        ec->herc_mode = val;
        return;
    }
    if (port == 0x3D8) {
        /* CGA mode-control register: likewise unused by the EGA core, but the
         * ATI Wonder in CGA emulation drives it to pick text vs graphics and the
         * 320/640 resolution. Latch it for the renderer. */
        ec->cga_mode = val;
        return;
    }
    ega_io_write(&ec->ega, port, val);
    /* record the write for the live raster journal, tagged with the scanline it
     * happened on, so a mid-frame register change is captured per line */
    if (ec->frame_primed)
        ega_journal_record(&ec->journal, egacard_scanline(ec), port, val);
}

/* Memory: the video aperture routes through the Graphics Controller. ctx is the
 * card, so the handler reaches the core without going through the machine. */
static uint8_t egacard_mem_read(void *ctx, uint32_t addr)
{
    return ega_mem_read(&((egacard_t *)ctx)->ega, addr);
}

static void egacard_mem_write(void *ctx, uint32_t addr, uint8_t val)
{
    ega_mem_write(&((egacard_t *)ctx)->ega, addr, val);
}

void egacard_init(egacard_t *ec, idealpc_t *pc)
{
    ega_reset(&ec->ega);
    atiega_reset(&ec->ati);
    /* Strap the card for a colour display: the four sense switches read as a
     * colour (not monochrome) display through Input Status 0, so the ATI ROM
     * accepts the colour mode numbers and enters a graphics mode rather than
     * the monochrome text fallback. The monitor-type sense at 3CDh is set from
     * the configured EGA monitor (EGA by default; a multisync-class monitor
     * unlocks the enhanced 132-column modes). */
    ega_set_switches(&ec->ega, 0x0F);
    atiega_set_monitor(&ec->ati, pc->ega_monitor ? pc->ega_monitor
                                                  : ATI_MON_EGA);
    /* Strap configuration switch 8 (enhanced-features enable). On by default;
     * --ega-enhanced off makes the board read as a plain IBM EGA. */
    atiega_set_enhanced(&ec->ati, pc->ega_enhanced);
    ec->pc = pc;
    ec->fb_w = 0;
    ec->fb_h = 0;
    ec->fb = NULL;
    ec->present = false;
    ega_journal_reset(&ec->journal);
    ec->frame_start_cycle = 0;
    ec->frame_primed = false;

    /*
     * The EGA port set, in three ranges: the mono CRTC and status block
     * (3B4-3BA, not touching LPT3 at 3BC), the Sequencer/GC/Attribute/Misc
     * block (3C0-3CF), and the color CRTC and status block (3D4-3DA).
     */
    bus_register_io(&pc->bus, 0x3B4, 7, egacard_io_read, egacard_io_write);
    bus_register_io(&pc->bus, 0x3C0, 16, egacard_io_read, egacard_io_write);
    bus_register_io(&pc->bus, 0x3D4, 7, egacard_io_read, egacard_io_write);

    /* the ATI Wonder 800 extension index/data ports */
    bus_register_io(&pc->bus, ATI_PORT_EXT_INDEX, 2,
        egacard_io_read, egacard_io_write);

    /* the card owns the whole A0000-BFFFF video memory aperture */
    bus_register_mem(&pc->bus, 0xA0000, 0xC0000, ec,
        egacard_mem_read, egacard_mem_write);
}

int egacard_open(egacard_t *ec, const char *title)
{
    ec->fb = malloc((size_t)EGA_MAX_W * EGA_MAX_H * sizeof(uint32_t));
    if (!ec->fb)
        return -1;
    ec->fb_w = 640;
    ec->fb_h = 350;
    if (vout_open(&ec->out, title, ec->fb_w, ec->fb_h,
            ec->fb_w, ec->fb_h * 2) != 0) {
        free(ec->fb);
        ec->fb = NULL;
        return -1;
    }
    ec->present = true;
    return 0;
}

void egacard_run(egacard_t *ec)
{
    if (!ec->present)
        return;

    ec->ega.blink++;            /* one frame of the text-cursor blink clock */

    /* Hercules emulation: when the ATI Wonder emulates a Hercules card and its
     * mode-control register selects graphics, the display is a flat 720x348
     * monochrome page, not an EGA mode. Render it from the EGA core and present
     * it, skipping the planar/text pipeline entirely. */
    bool herc = atiega_herc_emulation(&ec->ati) && (ec->herc_mode & 0x02);
    if (herc) {
        if (ec->fb_w != EGA_HERC_W || ec->fb_h != EGA_HERC_H) {
            vout_close(&ec->out);
            if (vout_open(&ec->out, "idealpc", EGA_HERC_W, EGA_HERC_H,
                          EGA_HERC_W, EGA_HERC_H * 2) != 0) {
                ec->present = false;
                return;
            }
            ec->fb_w = EGA_HERC_W;
            ec->fb_h = EGA_HERC_H;
        }
        ega_render_herc(&ec->ega, ec->fb);
        vout_present(&ec->out, ec->fb);
        ec->scratch = ec->ega;
        ega_journal_reset(&ec->journal);
        ec->frame_start_cycle = ec->pc->cpu.cycles;
        ec->frame_primed = true;
        return;
    }

    /* CGA emulation: when the ATI Wonder emulates a CGA card and its mode-control
     * register (3D8h) selects graphics, render the odd/even B8000 frame buffer at
     * the CGA resolution the register names (640x200 two-colour with the hi-res
     * bit, else 320x200 four-colour). The text case falls through to the normal
     * pipeline, which already renders an 80x25 text screen. */
    bool cga_gfx = atiega_cga_emulation(&ec->ati) && (ec->cga_mode & 0x02);
    if (cga_gfx) {
        int hires = (ec->cga_mode & 0x10) != 0;
        int cw = hires ? 640 : 320;
        int ch = 200;
        if (ec->fb_w != cw || ec->fb_h != ch) {
            vout_close(&ec->out);
            if (vout_open(&ec->out, "idealpc", cw, ch, cw, ch * 2) != 0) {
                ec->present = false;
                return;
            }
            ec->fb_w = cw;
            ec->fb_h = ch;
        }
        ega_render_cga_at(&ec->ega, ec->fb, cw, ch, !hires);
        vout_present(&ec->out, ec->fb);
        ec->scratch = ec->ega;
        ega_journal_reset(&ec->journal);
        ec->frame_start_cycle = ec->pc->cpu.cycles;
        ec->frame_primed = true;
        return;
    }

    bool text = ega_is_text(&ec->ega);
    int w, h;
    if (text)
        ega_text_geometry(&ec->ega, NULL, NULL, &w, &h);
    else
        ega_geometry(&ec->ega, &w, &h);
    if (w != ec->fb_w || h != ec->fb_h) {
        /* a mode change resized the display: rebuild the window */
        vout_close(&ec->out);
        if (vout_open(&ec->out, "idealpc", w, h, w, h * 2) != 0) {
            ec->present = false;
            return;
        }
        ec->fb_w = w;
        ec->fb_h = h;
    }

    if (text) {
        /* text mode: render straight from the live planes and palette; the
         * per-line raster journal is a graphics-mode path */
        ega_render_text(&ec->ega, ec->fb);
    } else if (ega_is_cga_graphics(&ec->ega)) {
        /* the CGA-compatible graphics modes read an odd/even frame buffer out
         * of planes 0 and 1 directly from the live state */
        ega_render_cga(&ec->ega, ec->fb);
    } else if (ec->frame_primed) {
        /* replay the frame's journal from the frame-start registers, so a
         * raster effect produced during the frame shows per line */
        ega_build_frame_journal(&ec->scratch, &ec->journal, &ec->frame, w, h);
        ega_render(&ec->ega, &ec->frame, ec->fb);
    } else {
        /* the first frame has no journal yet: one state from the live state */
        ega_build_frame(&ec->ega, &ec->frame, w, h);
        ega_render(&ec->ega, &ec->frame, ec->fb);
    }
    vout_present(&ec->out, ec->fb);

    /* prime for the next frame: this frame's end state is its start state, and
     * the journal starts empty and counts cycles from here */
    ec->scratch = ec->ega;
    ega_journal_reset(&ec->journal);
    ec->frame_start_cycle = ec->pc->cpu.cycles;
    ec->frame_primed = true;
}

void egacard_close(egacard_t *ec)
{
    if (ec->present) {
        vout_close(&ec->out);
        ec->present = false;
    }
    free(ec->fb);
    ec->fb = NULL;
}
