/* speaker.h : PC speaker audio (PIT channel 2 tone plus direct bit-1 PWM/PCM) */
#ifndef SPEAKER_H
#define SPEAKER_H

#include <stdint.h>

#include "audiostream.h"

struct idealpc;

typedef struct speaker {
	audiostream_t as;	/* the rendered output channel */
	struct idealpc *pc;	/* machine, for live PIT ch2 and port 61h state */
} speaker_t;

/*
 * Open the default audio device and start playback. The SDL audio subsystem
 * must already be initialised. Returns 0 on success, -1 on failure; a failure
 * is not fatal to the emulator, which then simply runs silent.
 */
int speaker_open(speaker_t *spkr, struct idealpc *pc);

/* Stop playback and release the device. Safe on a zeroed or unopened speaker. */
void speaker_close(speaker_t *spkr);

/*
 * Render audio up to the given emulated CPU cycle using the currently held
 * output level. Called as emulated time passes so steady stretches produce
 * samples even when nothing toggles.
 */
void speaker_run(speaker_t *spkr, uint64_t cycle);

/*
 * The effective speaker output (port 61h bit 1 AND PIT channel 2 output) may
 * have changed as of the given cycle. Renders up to that cycle at the old
 * level, then latches the new one. Called from the port 61h write and from
 * every channel 2 output transition, so both the normal square-wave beep and
 * direct bit-1 toggle playback (PWM/PCM) are captured with correct timing.
 */
void speaker_level_changed(speaker_t *spkr, uint64_t cycle);

/* Hand this frame's rendered samples to the audio device. */
void speaker_flush(speaker_t *spkr);

#endif /* SPEAKER_H */
