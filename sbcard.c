/* sbcard.c - Sound Blaster card: the DSP and an OPL2 wired to the bus and audio */
#include "sbcard.h"
#include "idealpc.h"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <string.h>

/* ~250 ms of 16-bit mono samples: the queue depth we let build before trimming. */
#define MAX_QUEUED (OPL2_RATE / 4 * (int)sizeof(int16_t))

static int sb_clock(idealpc_t *pc)
{
    return pc->turbo ? IDEALPC_CLOCK_HZ_TURBO : IDEALPC_CLOCK_HZ;
}

static int16_t clamp16(int v)
{
    if (v > 32767)
        return 32767;
    if (v < -32768)
        return -32768;
    return (int16_t)v;
}

/* Assert the PIC line once when the DSP first signals a pending interrupt. */
static void sb_sync_irq(sbcard_t *c)
{
    if (c->dsp.irq_pending && !c->irq_active) {
        pic_raise(c->pc, c->irq);
        c->irq_active = true;
    }
}

/* Pull one byte from the DMA channel and feed it to the DSP, if a block is
 * running. Updates the held PCM sample and may raise the interrupt. */
static void sb_pump_dma(sbcard_t *c)
{
    if (!sb_dsp_dma_active(&c->dsp))
        return;
    uint8_t byte = 0x80;        /* centred silence if the channel stalls */
    if (dma_transfer(&c->pc->dma, c->pc, c->dma, &byte, 1, false, NULL) == 1) {
        c->pcm_sample = sb_dsp_dma_byte(&c->dsp, byte);
        sb_sync_irq(c);
    }
}

/* Hand the buffered samples to the device and empty the buffer. */
static void sb_emit(sbcard_t *c)
{
    if (c->stream && c->out_n > 0)
        SDL_PutAudioStreamData(c->stream, c->out,
            c->out_n * (int)sizeof(int16_t));
    c->out_n = 0;
}

void sbcard_run(sbcard_t *c, uint64_t cycle)
{
    if (!c->present)
        return;
    if (cycle <= c->last_cycle) {
        /* no progress, or a warm reset wound the cycle count back */
        c->last_cycle = cycle;
        return;
    }

    uint64_t elapsed = cycle - c->last_cycle;
    c->last_cycle = cycle;
    int clk = sb_clock(c->pc);

    /* the OPL detection timers run in real time regardless of audio output */
    opl2_tick_us(&c->opl, (double)elapsed * 1e6 / clk);

    /*
     * Advance the output clock across the elapsed cycles. The loop runs whether
     * or not the device opened: the PCM pump (and so the DMA walk and the
     * interrupt) is driven from it, and must keep time on a silent host too.
     */
    c->sample_rem += (double)elapsed * OPL2_RATE / clk;
    int n = (int)c->sample_rem;
    c->sample_rem -= n;

    double step = c->dsp.rate ? (double)c->dsp.rate / OPL2_RATE : 0.0;

    while (n > 0) {
        if (c->out_n >= SBCARD_BUFSZ)
            sb_emit(c);                 /* keep a long catch-up from overflowing */

        int room = SBCARD_BUFSZ - c->out_n;
        int chunk = n < room ? n : room;
        int16_t *dst = c->out + c->out_n;

        if (c->stream)
            opl2_generate(&c->opl, dst, chunk);
        else
            memset(dst, 0, chunk * sizeof(*dst));

        for (int i = 0; i < chunk; i++) {
            if (step > 0.0) {
                c->pcm_phase += step;
                while (c->pcm_phase >= 1.0) {
                    c->pcm_phase -= 1.0;
                    sb_pump_dma(c);
                }
            }
            dst[i] = clamp16(dst[i] + c->pcm_sample);
        }

        c->out_n += chunk;
        n -= chunk;
    }
}

void sbcard_flush(sbcard_t *c)
{
    sb_emit(c);
    if (c->stream && SDL_GetAudioStreamQueued(c->stream) > MAX_QUEUED)
        SDL_ClearAudioStream(c->stream);
}

static uint8_t sb_io_read(idealpc_t *pc, uint16_t port)
{
    sbcard_t *c = &pc->sb;
    switch (port - c->base) {
    case 0x8:                           /* OPL2 status (AdLib compatible) */
        sbcard_run(c, pc->cpu.cycles);
        return opl2_status(&c->opl);
    case 0xA:                           /* DSP read data */
        return sb_dsp_read_data(&c->dsp);
    case 0xC:                           /* DSP write-buffer status */
        return sb_dsp_write_status(&c->dsp);
    case 0xE: {                         /* DSP read-buffer status; IRQ ack */
        uint8_t s = sb_dsp_read_status(&c->dsp);
        if (c->irq_active && !c->dsp.irq_pending) {
            pic_lower(pc, c->irq);
            c->irq_active = false;
        }
        return s;
    }
    default:
        return 0xFF;
    }
}

static void sb_io_write(idealpc_t *pc, uint16_t port, uint8_t val)
{
    sbcard_t *c = &pc->sb;
    switch (port - c->base) {
    case 0x6:                           /* DSP reset */
        sb_dsp_write_reset(&c->dsp, val);
        break;
    case 0x8:                           /* OPL2 address latch */
        opl2_address(&c->opl, val);
        break;
    case 0x9:                           /* OPL2 data */
        sbcard_run(c, pc->cpu.cycles);  /* render up to now at the old state */
        opl2_write(&c->opl, val);
        break;
    case 0xC:                           /* DSP command / data */
        sbcard_run(c, pc->cpu.cycles);  /* pump up to now before the state change */
        sb_dsp_write_cmd(&c->dsp, val);
        if (c->dsp.direct_out) {
            c->pcm_sample = c->dsp.last_sample;
            c->dsp.direct_out = false;
        }
        sb_sync_irq(c);                 /* 0xF2 can raise an interrupt directly */
        break;
    default:
        break;
    }
}

/* The AdLib-compatible OPL2 mirror at 388h/389h. Registered second, so when a
 * separate --adlib card has already claimed those ports it keeps them (the bus
 * resolves a port to the first handler registered for it). */
static uint8_t sb_opl_read(idealpc_t *pc, uint16_t port)
{
    sbcard_t *c = &pc->sb;
    if ((port & 1) == 0) {
        sbcard_run(c, pc->cpu.cycles);
        return opl2_status(&c->opl);
    }
    return 0xFF;
}

static void sb_opl_write(idealpc_t *pc, uint16_t port, uint8_t val)
{
    sbcard_t *c = &pc->sb;
    if ((port & 1) == 0) {
        opl2_address(&c->opl, val);
    } else {
        sbcard_run(c, pc->cpu.cycles);
        opl2_write(&c->opl, val);
    }
}

void sbcard_init(sbcard_t *c, idealpc_t *pc, uint16_t base, int irq, int dma)
{
    c->pc = pc;
    c->base = base;
    c->irq = irq;
    c->dma = dma;
    c->present = true;
    c->irq_active = false;
    c->stream = NULL;
    c->last_cycle = pc->cpu.cycles;
    c->sample_rem = 0.0;
    c->pcm_phase = 0.0;
    c->pcm_sample = 0;
    c->out_n = 0;
    sb_dsp_reset(&c->dsp);
    opl2_reset(&c->opl);
    bus_register_io(&pc->bus, base, 16, sb_io_read, sb_io_write);
    bus_register_io(&pc->bus, 0x388, 2, sb_opl_read, sb_opl_write);
}

int sbcard_open(sbcard_t *c)
{
    c->last_cycle = c->pc->cpu.cycles;

    SDL_AudioSpec spec = {
        .format = SDL_AUDIO_S16,
        .channels = 1,
        .freq = OPL2_RATE,
    };
    SDL_AudioStream *s = SDL_OpenAudioDeviceStream(
        SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
    if (!s) {
        fprintf(stderr, "idealpc: no Sound Blaster audio output: %s\n",
            SDL_GetError());
        return -1;
    }
    c->stream = s;
    SDL_ResumeAudioStreamDevice(s);
    return 0;
}

void sbcard_close(sbcard_t *c)
{
    if (c->stream) {
        SDL_DestroyAudioStream(c->stream);
        c->stream = NULL;
    }
}
