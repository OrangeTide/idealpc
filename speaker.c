/* speaker.c : PC speaker audio (PIT channel 2 tone plus direct bit-1 PWM/PCM) */
#include "speaker.h"
#include "idealpc.h"

/*
 * The PC speaker cone follows the logical AND of port 61h bit 1 (the speaker
 * data line) and the PIT channel 2 output. Two idioms drive it:
 *
 *   - Tone: channel 2 runs in a periodic mode and both bits are set, so the
 *     timer toggles its output and the speaker sounds a square wave at
 *     PIT_CLOCK_HZ / reload.
 *
 *   - Direct toggle (PWM / PCM, "RealSound"): software pins the channel 2
 *     output high and rapidly flips bit 1 itself, so the duty cycle over each
 *     short window encodes an audio sample.
 *
 * Both reduce to a single output bit that changes at known emulated cycles.
 * The shared audiostream integrates that level over each output sample, which
 * preserves the tone and reconstructs PWM/PCM playback alike.
 */

#define AMPLITUDE 0.18		/* keep the square wave from sounding harsh */

static int speaker_clock(idealpc_t *pc)
{
	return pc->turbo ? IDEALPC_CLOCK_HZ_TURBO : IDEALPC_CLOCK_HZ;
}

int speaker_open(speaker_t *spkr, idealpc_t *pc)
{
	spkr->pc = pc;
	return audiostream_open(&spkr->as, pc->cpu.cycles);
}

void speaker_close(speaker_t *spkr)
{
	audiostream_close(&spkr->as);
}

void speaker_run(speaker_t *spkr, uint64_t cycle)
{
	audiostream_run(&spkr->as, cycle, speaker_clock(spkr->pc));
}

void speaker_level_changed(speaker_t *spkr, uint64_t cycle)
{
	idealpc_t *pc = spkr->pc;
	double level = ((pc->port61 & 0x02) && pc->pit.ch[2].out)
	    ? AMPLITUDE : -AMPLITUDE;
	audiostream_set(&spkr->as, cycle, speaker_clock(pc), level);
}

void speaker_flush(speaker_t *spkr)
{
	audiostream_flush(&spkr->as);
}
