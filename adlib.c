/* adlib.c - AdLib card: the OPL2 chip wired to ports 388h/389h and SDL audio */
#include "adlib.h"
#include "idealpc.h"

#include <SDL3/SDL.h>
#include <stdio.h>

/* ~250 ms of 16-bit mono samples: the queue depth we let build before trimming. */
#define MAX_QUEUED (OPL2_RATE / 4 * (int)sizeof(int16_t))

static int adlib_clock(idealpc_t *pc)
{
    return pc->turbo ? IDEALPC_CLOCK_HZ_TURBO : IDEALPC_CLOCK_HZ;
}

void adlib_run(adlib_t *a, uint64_t cycle)
{
    if (!a->present)
        return;
    if (cycle <= a->last_cycle) {
        /* no progress, or a warm reset wound the cycle count back */
        a->last_cycle = cycle;
        return;
    }

    uint64_t elapsed = cycle - a->last_cycle;
    a->last_cycle = cycle;
    int clk = adlib_clock(a->pc);

    /* the detection timers run in real time regardless of audio output */
    opl2_tick_us(&a->opl, (double)elapsed * 1e6 / clk);

    if (!a->stream)
        return;

    a->sample_rem += (double)elapsed * OPL2_RATE / clk;
    int n = (int)a->sample_rem;
    a->sample_rem -= n;

    while (n > 0) {
        int16_t tmp[1024];
        int chunk = n > (int)(sizeof(tmp) / sizeof(tmp[0])) ?
            (int)(sizeof(tmp) / sizeof(tmp[0])) : n;
        opl2_generate(&a->opl, tmp, chunk);
        SDL_PutAudioStreamData(a->stream, tmp, chunk * (int)sizeof(int16_t));
        n -= chunk;
    }
}

void adlib_flush(adlib_t *a)
{
    if (a->stream && SDL_GetAudioStreamQueued(a->stream) > MAX_QUEUED)
        SDL_ClearAudioStream(a->stream);
}

static uint8_t adlib_io_read(idealpc_t *pc, uint16_t port)
{
    adlib_t *a = &pc->adlib;
    if ((port & 1) == 0) {
        adlib_run(a, pc->cpu.cycles);   /* bring the timer flags current */
        return opl2_status(&a->opl);
    }
    return 0xFF;                        /* the data port is not driven on read */
}

static void adlib_io_write(idealpc_t *pc, uint16_t port, uint8_t val)
{
    adlib_t *a = &pc->adlib;
    if ((port & 1) == 0) {
        opl2_address(&a->opl, val);     /* latch the register address */
    } else {
        adlib_run(a, pc->cpu.cycles);   /* render up to now at the old state */
        opl2_write(&a->opl, val);
    }
}

void adlib_init(adlib_t *a, idealpc_t *pc, uint16_t base)
{
    a->pc = pc;
    a->base = base;
    a->present = true;
    a->stream = NULL;
    a->last_cycle = pc->cpu.cycles;
    a->sample_rem = 0.0;
    opl2_reset(&a->opl);
    bus_register_io(&pc->bus, base, 2, adlib_io_read, adlib_io_write);
}

int adlib_open(adlib_t *a)
{
    a->last_cycle = a->pc->cpu.cycles;

    SDL_AudioSpec spec = {
        .format = SDL_AUDIO_S16,
        .channels = 1,
        .freq = OPL2_RATE,
    };
    SDL_AudioStream *s = SDL_OpenAudioDeviceStream(
        SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
    if (!s) {
        fprintf(stderr, "idealpc: no AdLib audio output: %s\n", SDL_GetError());
        return -1;
    }
    a->stream = s;
    SDL_ResumeAudioStreamDevice(s);
    return 0;
}

void adlib_close(adlib_t *a)
{
    if (a->stream) {
        SDL_DestroyAudioStream(a->stream);
        a->stream = NULL;
    }
}
