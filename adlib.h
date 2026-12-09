/* adlib.h - AdLib card: the OPL2 chip wired to ports 388h/389h and SDL audio */
#ifndef ADLIB_H
#define ADLIB_H

#include <stdint.h>
#include <stdbool.h>

#include "opl2.h"

struct idealpc;

/*
 * The host side of the OPL2. It owns the chip, an SDL audio stream fed the
 * chip's 49716 Hz output (SDL resamples to the device), and the bookkeeping
 * that maps emulated CPU cycles to that fixed sample rate. Register writes and
 * status reads first catch the audio and the detection timers up to the
 * current cycle, so note timing stays sample-accurate and the AdLib presence
 * test (which times a timer overflow) sees the flags at the right moment.
 */
typedef struct adlib {
    opl2_t opl;
    struct idealpc *pc;
    uint16_t base;          /* 388h */
    bool present;           /* the card is installed this run */
    void *stream;           /* SDL_AudioStream, or NULL when audio is off */
    uint64_t last_cycle;    /* emulated cycle rendered and timed up to */
    double sample_rem;      /* fractional OPL samples carried between runs */
} adlib_t;

/* Install the card: reset the chip and claim ports base and base+1. */
void adlib_init(adlib_t *a, struct idealpc *pc, uint16_t base);

/* Open the audio device. Optional: with none, the chip still runs (silent) so
 * detection works. Returns 0 on success, -1 on failure. */
int adlib_open(adlib_t *a);

/* Release the audio device. Safe on a zeroed or unopened card. */
void adlib_close(adlib_t *a);

/* Render audio and advance the timers up to the given emulated CPU cycle. */
void adlib_run(adlib_t *a, uint64_t cycle);

/* Hand this frame's samples to the device, bounding output latency. */
void adlib_flush(adlib_t *a);

#endif /* ADLIB_H */
