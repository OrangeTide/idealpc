/* sbcard.h - Sound Blaster card: the DSP and an OPL2 wired to the bus and audio */
#ifndef SBCARD_H
#define SBCARD_H

#include <stdint.h>
#include <stdbool.h>

#include "sb.h"
#include "opl2.h"

struct idealpc;

/*
 * The host side of an 8-bit mono Sound Blaster. It owns the DSP command engine
 * (sb.h), an OPL2 for the card's FM (AdLib-compatible), an SDL audio stream fed
 * at the OPL2 rate, and the bookkeeping that maps emulated CPU cycles to that
 * rate. The two sources are summed into the one stream: the FM at its native
 * 49716 Hz, the DMA PCM resampled up to it by sample-and-hold.
 *
 * DMA playback is paced off the output clock. For each output sample the card
 * advances a fractional phase by rate/49716 and, each time it crosses one,
 * pulls one byte from the DMA channel and feeds it to the DSP. At a block's end
 * the DSP raises its interrupt, which the card reflects onto the PIC line; the
 * guest's read of the read-buffer status port lowers it again. The DMA pump and
 * the interrupt run whether or not the audio device opened, so detection and
 * playback timing hold on a silent host.
 *
 * The pump is driven in small steps from the CPU loop, not once per video
 * frame, so a block's interrupt fires and is acknowledged before the next block
 * completes rather than several collapsing into one. Rendered samples collect
 * in an in-card buffer that the frame flush hands to the device in one call.
 */

/* One video frame at OPL2_RATE is ~829 samples; this holds a frame with room. */
#define SBCARD_BUFSZ 2048
typedef struct sbcard {
    sb_dsp_t dsp;
    opl2_t   opl;
    struct idealpc *pc;

    uint16_t base;          /* 220h: the 16-port block base */
    int      irq;           /* 7 */
    int      dma;           /* 8-bit DMA channel, 1 */
    bool     present;       /* the card is installed this run */
    bool     irq_active;    /* our interrupt line is currently asserted */

    void    *stream;        /* SDL_AudioStream at OPL2_RATE, or NULL */
    uint64_t last_cycle;    /* emulated cycle rendered and pumped up to */
    double   sample_rem;    /* fractional OPL2-rate samples carried between runs */
    double   pcm_phase;     /* fractional PCM-sample position, for resampling */
    int16_t  pcm_sample;    /* current held PCM sample (sample-and-hold) */

    int16_t  out[SBCARD_BUFSZ]; /* mixed samples awaiting the next flush */
    int      out_n;             /* samples buffered in out */
} sbcard_t;

/* Install the card: reset the chips and claim the I/O ports. */
void sbcard_init(sbcard_t *c, struct idealpc *pc, uint16_t base, int irq, int dma);

/* Open the audio device. Optional: with none, the DSP, DMA, and IRQ still run
 * (silent) so detection and playback timing work. Returns 0 or -1. */
int sbcard_open(sbcard_t *c);

/* Release the audio device. Safe on a zeroed or unopened card. */
void sbcard_close(sbcard_t *c);

/* Pump DMA, raise interrupts, and render audio up to the given CPU cycle. */
void sbcard_run(sbcard_t *c, uint64_t cycle);

/* Hand this frame's samples to the device, bounding output latency. */
void sbcard_flush(sbcard_t *c);

#endif /* SBCARD_H */
