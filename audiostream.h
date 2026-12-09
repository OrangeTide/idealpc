/* audiostream.h : one-channel push-model audio renderer over SDL3 */
#ifndef AUDIOSTREAM_H
#define AUDIOSTREAM_H

#include <stdint.h>

/*
 * A single mono audio channel driven from the emulation thread. The caller
 * sets a time-varying output level (already in amplitude units, roughly
 * [-1, 1]) latched at an emulated CPU cycle; this integrates that level over
 * each 1/44100 s window (a box filter), runs it through a one-pole DC blocker,
 * and queues the samples to an SDL audio stream. Several of these opened on the
 * default device mix in SDL, so the PC speaker and the LPT DAC each own one.
 */

#define AUDIOSTREAM_BUF 2048	/* samples held before a flush (a few frames) */

typedef struct audiostream {
	void *stream;		/* SDL_AudioStream, opaque to keep SDL out of here */
	uint64_t last_cycle;	/* emulated cycle rendered up to so far */
	double level;		/* current output amplitude */
	double accum;		/* cycles gathered toward the current sample */
	double area;		/* level-weighted cycles toward the current sample */
	double dc_x;		/* DC blocker: previous input */
	double dc_y;		/* DC blocker: previous output */
	float buf[AUDIOSTREAM_BUF];
	int nbuf;
} audiostream_t;

/*
 * Open the default playback device as a mono 44100 Hz float stream and start
 * it. The SDL audio subsystem must already be initialised. Rendering begins at
 * start_cycle. Returns 0 on success, -1 on failure; on failure the stream is
 * left NULL and every other call is a safe no-op, so the caller runs silent.
 */
int audiostream_open(audiostream_t *as, uint64_t start_cycle);

/* Stop and release the device. Safe on a zeroed or unopened stream. */
void audiostream_close(audiostream_t *as);

/* Integrate up to `cycle` at the current level. clock_hz maps cycles to time. */
void audiostream_run(audiostream_t *as, uint64_t cycle, int clock_hz);

/* Render up to `cycle` at the old level, then latch `level` as the new one. */
void audiostream_set(audiostream_t *as, uint64_t cycle, int clock_hz,
    double level);

/* Hand buffered samples to the device, bounding output latency. */
void audiostream_flush(audiostream_t *as);

#endif /* AUDIOSTREAM_H */
