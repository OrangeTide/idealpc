/* lptdac.c : parallel-port 8-bit DAC audio (Covox Speech Thing, Disney Sound Source) */
#include "lptdac.h"
#include "idealpc.h"

/*
 * Two 8-bit DACs that hang off the LPT port and share its data lines.
 *
 *   - Covox Speech Thing: a bare R-2R ladder on the eight data lines. The DAC
 *     output simply follows whatever byte is written to the data register, so
 *     the host program sets the playback rate by how often it writes. Rendered
 *     by latching the data byte as the output level at the cycle it is written.
 *
 *   - Disney Sound Source: a 16-byte FIFO fed by the data lines and clocked on
 *     the Centronics strobe, played out to the DAC by an on-board oscillator at
 *     about 7 kHz. Software polls the LPT busy line (driven here by the FIFO
 *     fill) and pushes samples ahead of the clock. Rendered by advancing a
 *     7 kHz pop clock in emulated time and latching each popped byte.
 *
 * Both map an unsigned byte (0..255, centred on 128) to a signed amplitude and
 * feed the shared audiostream, which integrates and DC-blocks the result.
 */

#define DAC_GAIN  0.5		/* peak amplitude of a full-scale 8-bit sample */
#define DSS_RATE  7000		/* Disney Sound Source playback clock, Hz */

static int lptdac_clock(idealpc_t *pc)
{
	return pc->turbo ? IDEALPC_CLOCK_HZ_TURBO : IDEALPC_CLOCK_HZ;
}

/* Map an unsigned 8-bit DAC code to a signed output amplitude. */
static double lptdac_level(uint8_t b)
{
	return ((double)b - 128.0) / 128.0 * DAC_GAIN;
}

int lptdac_open(lptdac_t *d, idealpc_t *pc, lptdac_mode_t mode)
{
	d->pc = pc;
	d->mode = mode;
	d->head = d->tail = d->count = 0;
	d->held = 128;
	d->next_pop = pc->cpu.cycles;
	if (mode == LPTDAC_OFF)
		return 0;
	return audiostream_open(&d->as, pc->cpu.cycles);
}

void lptdac_close(lptdac_t *d)
{
	audiostream_close(&d->as);
}

void lptdac_data_write(lptdac_t *d, uint64_t cycle, uint8_t data)
{
	if (d->mode != LPTDAC_COVOX)
		return;
	audiostream_set(&d->as, cycle, lptdac_clock(d->pc), lptdac_level(data));
}

void lptdac_strobe(lptdac_t *d, uint64_t cycle, uint8_t data)
{
	(void)cycle;
	if (d->mode != LPTDAC_DISNEY || d->count >= DSS_FIFO_SIZE)
		return;		/* a full FIFO drops the write, as the real one does */
	d->fifo[d->tail] = data;
	d->tail = (d->tail + 1) % DSS_FIFO_SIZE;
	d->count++;
}

bool lptdac_busy(const lptdac_t *d)
{
	return d->mode == LPTDAC_DISNEY && d->count >= DSS_FIFO_SIZE;
}

void lptdac_run(lptdac_t *d, uint64_t cycle)
{
	if (d->mode == LPTDAC_OFF)
		return;

	int clk = lptdac_clock(d->pc);

	if (d->mode == LPTDAC_DISNEY) {
		double per_pop = (double)clk / DSS_RATE;
		/* Pop the FIFO at the 7 kHz clock, latching each sample at its
		 * cycle. An empty FIFO holds the last sample, as the hardware
		 * does when the host falls behind. */
		while (d->next_pop <= cycle) {
			if (d->count > 0) {
				d->held = d->fifo[d->head];
				d->head = (d->head + 1) % DSS_FIFO_SIZE;
				d->count--;
			}
			audiostream_set(&d->as, d->next_pop, clk,
			    lptdac_level(d->held));
			d->next_pop += (uint64_t)per_pop;
			if (per_pop < 1.0)	/* guard against a stuck clock */
				break;
		}
	}

	audiostream_run(&d->as, cycle, clk);
}

void lptdac_flush(lptdac_t *d)
{
	if (d->mode == LPTDAC_OFF)
		return;
	audiostream_flush(&d->as);
}
