/* audiostream.c : one-channel push-model audio renderer over SDL3 */
#include "audiostream.h"
#include <SDL3/SDL.h>
#include <stdio.h>

#define SAMPLE_RATE 44100
#define DC_POLE     0.9995	/* DC blocker pole, corner of a few Hz */
#define MAX_QUEUED  (SAMPLE_RATE / 4 * (int)sizeof(float))	/* ~250 ms cap */

static void audiostream_push(audiostream_t *as)
{
	if (as->stream && as->nbuf > 0)
		SDL_PutAudioStreamData(as->stream, as->buf,
		    as->nbuf * (int)sizeof(float));
	as->nbuf = 0;
}

static void audiostream_emit(audiostream_t *as, double avg)
{
	double y = avg - as->dc_x + DC_POLE * as->dc_y;
	as->dc_x = avg;
	as->dc_y = y;

	if (as->nbuf >= AUDIOSTREAM_BUF)
		audiostream_push(as);
	as->buf[as->nbuf++] = (float)y;
}

void audiostream_run(audiostream_t *as, uint64_t cycle, int clock_hz)
{
	if (!as->stream || cycle <= as->last_cycle) {
		/* no device, no progress, or a warm reset wound the count back */
		as->last_cycle = cycle;
		return;
	}

	double cps = (double)clock_hz / SAMPLE_RATE;	/* cycles per sample */
	double remaining = (double)(cycle - as->last_cycle);
	as->last_cycle = cycle;

	while (remaining > 0.0) {
		double need = cps - as->accum;
		double take = remaining < need ? remaining : need;
		as->area += as->level * take;
		as->accum += take;
		remaining -= take;
		if (as->accum >= cps - 1e-9) {
			audiostream_emit(as, as->area / cps);
			as->accum = 0.0;
			as->area = 0.0;
		}
	}
}

void audiostream_set(audiostream_t *as, uint64_t cycle, int clock_hz,
    double level)
{
	audiostream_run(as, cycle, clock_hz);
	as->level = level;
}

void audiostream_flush(audiostream_t *as)
{
	audiostream_push(as);
	if (as->stream && SDL_GetAudioStreamQueued(as->stream) > MAX_QUEUED)
		SDL_ClearAudioStream(as->stream);
}

int audiostream_open(audiostream_t *as, uint64_t start_cycle)
{
	as->last_cycle = start_cycle;
	as->level = 0.0;
	as->accum = 0.0;
	as->area = 0.0;
	as->dc_x = 0.0;
	as->dc_y = 0.0;
	as->nbuf = 0;
	as->stream = NULL;

	SDL_AudioSpec spec = {
		.format = SDL_AUDIO_F32,
		.channels = 1,
		.freq = SAMPLE_RATE,
	};
	SDL_AudioStream *s = SDL_OpenAudioDeviceStream(
	    SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
	if (!s) {
		fprintf(stderr, "idealpc: no audio output: %s\n", SDL_GetError());
		return -1;
	}
	as->stream = s;
	SDL_ResumeAudioStreamDevice(s);
	return 0;
}

void audiostream_close(audiostream_t *as)
{
	if (as->stream) {
		SDL_DestroyAudioStream(as->stream);
		as->stream = NULL;
	}
}
