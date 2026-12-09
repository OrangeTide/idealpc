/* lptdac.h : parallel-port 8-bit DAC audio (Covox Speech Thing, Disney Sound Source) */
#ifndef LPTDAC_H
#define LPTDAC_H

#include <stdint.h>
#include <stdbool.h>

#include "audiostream.h"

struct idealpc;

typedef enum lptdac_mode {
	LPTDAC_OFF = 0,
	LPTDAC_COVOX,		/* bare R-2R DAC on the data lines */
	LPTDAC_DISNEY,		/* Disney Sound Source: FIFO clocked at ~7 kHz */
} lptdac_mode_t;

#define DSS_FIFO_SIZE 16	/* the Disney Sound Source holds 16 samples */

typedef struct lptdac {
	audiostream_t as;	/* the rendered output channel */
	struct idealpc *pc;
	lptdac_mode_t mode;

	/* Disney Sound Source FIFO, clocked out to the DAC at ~7 kHz. */
	uint8_t fifo[DSS_FIFO_SIZE];
	int head, tail, count;
	uint64_t next_pop;	/* emulated cycle of the next FIFO pop */
	uint8_t held;		/* last sample sent to the DAC (held when starved) */
} lptdac_t;

/*
 * Open the DAC in the given mode and start its audio stream. LPTDAC_OFF leaves
 * the device closed and every call a no-op. Returns 0 on success (or when off),
 * -1 if the audio device cannot be opened; a failure is not fatal.
 */
int lptdac_open(lptdac_t *d, struct idealpc *pc, lptdac_mode_t mode);

/* Release the audio device. Safe on a zeroed or off DAC. */
void lptdac_close(lptdac_t *d);

/* Covox: the data latch drives the DAC directly. Called on a data-port write. */
void lptdac_data_write(lptdac_t *d, uint64_t cycle, uint8_t data);

/* Disney: a strobe rising edge clocks the data byte into the FIFO. */
void lptdac_strobe(lptdac_t *d, uint64_t cycle, uint8_t data);

/* Disney: true when the FIFO is full, which the LPT busy status bit reports. */
bool lptdac_busy(const lptdac_t *d);

/* Advance rendering (and the Disney 7 kHz FIFO clock) to the given cycle. */
void lptdac_run(lptdac_t *d, uint64_t cycle);

/* Hand this frame's rendered samples to the audio device. */
void lptdac_flush(lptdac_t *d);

#endif /* LPTDAC_H */
