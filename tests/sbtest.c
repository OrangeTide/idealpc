/* sbtest.c - unit checks for the Sound Blaster DSP core */

/*
 * The DSP core is a protocol engine, so these check its observable behaviour
 * against the hardware contract: the reset handshake yields 0xAA, the version
 * query returns the advertised bytes, the time constant decodes to the right
 * rate, a direct DAC byte converts to a centred signed sample, single-cycle
 * DMA transfers exactly the programmed length and raises one interrupt, that
 * interrupt is acknowledged by reading the status port, and auto-init DMA
 * reloads across block boundaries until told to stop.
 */
#include "sb.h"

#include <stdio.h>
#include <stdlib.h>

static int failures;

static void check(int cond, const char *msg)
{
    printf("%s: %s\n", cond ? "ok" : "FAIL", msg);
    if (!cond)
        failures++;
}

/* Run the two-write reset handshake and return the first queued reply byte. */
static uint8_t do_reset(sb_dsp_t *s)
{
    sb_dsp_write_reset(s, 1);
    sb_dsp_write_reset(s, 0);
    return sb_dsp_read_data(s);
}

/* Pump a whole DMA block of a constant byte, counting the interrupts raised. */
static int pump(sb_dsp_t *s, uint8_t byte, int max, int *samples_out)
{
    int irqs = 0, n = 0;
    while (sb_dsp_dma_active(s) && n < max) {
        sb_dsp_dma_byte(s, byte);
        n++;
        if (s->irq_pending) {
            irqs++;
            sb_dsp_read_status(s);      /* acknowledge, as a driver would */
        }
    }
    if (samples_out)
        *samples_out = n;
    return irqs;
}

int main(void)
{
    sb_dsp_t sb;
    sb_dsp_reset(&sb);

    /* reset handshake queues 0xAA */
    check(do_reset(&sb) == 0xAA, "reset handshake returns 0xAA");

    /* DSP version query returns the advertised major.minor */
    sb_dsp_write_cmd(&sb, 0xE1);
    uint8_t maj = sb_dsp_read_data(&sb);
    uint8_t min = sb_dsp_read_data(&sb);
    check(maj == SB_DSP_MAJOR && min == SB_DSP_MINOR,
        "version query returns 2.01");

    /* identification inverts its argument */
    sb_dsp_write_cmd(&sb, 0xE0);
    sb_dsp_write_cmd(&sb, 0x55);
    check(sb_dsp_read_data(&sb) == (uint8_t)~0x55, "identify inverts argument");

    /* time constant 0xA6 (166) -> 1000000 / 90 = 11111 Hz */
    sb_dsp_write_cmd(&sb, 0x40);
    sb_dsp_write_cmd(&sb, 0xA6);
    check(sb.rate == 1000000u / (256u - 0xA6u), "time constant decodes to rate");
    check(sb.rate == 11111, "0xA6 time constant is 11111 Hz");

    /* direct DAC: 0x80 is silence (0), 0xFF near full positive, 0x00 full negative */
    sb_dsp_write_cmd(&sb, 0x10);
    sb_dsp_write_cmd(&sb, 0x80);
    check(sb.last_sample == 0, "direct DAC 0x80 is centred silence");
    sb_dsp_write_cmd(&sb, 0x10);
    sb_dsp_write_cmd(&sb, 0xFF);
    check(sb.last_sample > 32000, "direct DAC 0xFF is near full positive");
    sb_dsp_write_cmd(&sb, 0x10);
    sb_dsp_write_cmd(&sb, 0x00);
    check(sb.last_sample == -32768, "direct DAC 0x00 is full negative");

    /* speaker control */
    sb_dsp_write_cmd(&sb, 0xD1);
    check(sb.speaker, "speaker on");
    sb_dsp_write_cmd(&sb, 0xD3);
    check(!sb.speaker, "speaker off");

    /* single-cycle DMA of 100 bytes: exactly 100 samples, one interrupt */
    sb_dsp_write_cmd(&sb, 0x14);
    sb_dsp_write_cmd(&sb, 99);          /* length low  (99 + 1 = 100) */
    sb_dsp_write_cmd(&sb, 0);           /* length high */
    check(sb_dsp_dma_active(&sb), "single-cycle DMA is active after 0x14");
    int got = 0;
    int irqs = pump(&sb, 0xC0, 1000, &got);
    check(got == 100, "single-cycle DMA transfers exactly 100 bytes");
    check(irqs == 1, "single-cycle DMA raises one interrupt");
    check(!sb_dsp_dma_active(&sb), "single-cycle DMA stops at terminal count");

    /* reading the status port clears the interrupt */
    sb.irq_pending = true;
    (void)sb_dsp_read_status(&sb);
    check(!sb.irq_pending, "status-port read acknowledges the interrupt");

    /* auto-init DMA: block size 64, pump four blocks -> four interrupts, never stops */
    sb_dsp_write_cmd(&sb, 0x48);
    sb_dsp_write_cmd(&sb, 63);          /* block size 63 + 1 = 64 */
    sb_dsp_write_cmd(&sb, 0);
    sb_dsp_write_cmd(&sb, 0x1C);        /* start auto-init */
    check(sb_dsp_dma_active(&sb), "auto-init DMA is active after 0x1C");
    int total = 0, autoirqs = 0;
    for (int block = 0; block < 4; block++) {
        int n = 0;
        autoirqs += pump(&sb, 0x90, 64, &n);
        total += n;
        check(sb_dsp_dma_active(&sb), "auto-init DMA keeps running between blocks");
    }
    check(total == 256, "auto-init DMA transferred four 64-byte blocks");
    check(autoirqs == 4, "auto-init DMA raised one interrupt per block");

    /* 0xDA exits auto-init at the next boundary */
    sb_dsp_write_cmd(&sb, 0xDA);
    int tail = 0;
    pump(&sb, 0x90, 64, &tail);
    check(tail == 64, "auto-init finishes the current block after 0xDA");
    check(!sb_dsp_dma_active(&sb), "auto-init stops after 0xDA block boundary");

    /* pause and continue */
    sb_dsp_write_cmd(&sb, 0x14);
    sb_dsp_write_cmd(&sb, 0xFF);
    sb_dsp_write_cmd(&sb, 0x00);        /* 256-byte block */
    sb_dsp_dma_byte(&sb, 0x80);         /* one byte transferred */
    sb_dsp_write_cmd(&sb, 0xD0);        /* halt */
    check(!sb_dsp_dma_active(&sb), "0xD0 halts the transfer");
    sb_dsp_write_cmd(&sb, 0xD4);        /* continue */
    check(sb_dsp_dma_active(&sb), "0xD4 resumes the transfer");

    /* high-speed DMA: a clean reset, then a rate above the normal-mode ceiling */
    check(do_reset(&sb) == 0xAA, "reset before high-speed returns 0xAA");
    sb_dsp_write_cmd(&sb, 0x40);
    sb_dsp_write_cmd(&sb, 0xE9);        /* tc 233 -> 1000000 / 23 = 43478 Hz */
    check(sb.rate == 1000000u / (256u - 0xE9u), "high-speed time constant decodes");
    check(sb.rate > 23000, "high-speed rate is above the normal-mode ceiling");

    /* 0x90 high-speed auto-init: block size from 0x48, four blocks, one IRQ each */
    sb_dsp_write_cmd(&sb, 0x48);
    sb_dsp_write_cmd(&sb, 63);          /* block size 64 */
    sb_dsp_write_cmd(&sb, 0);
    sb_dsp_write_cmd(&sb, 0x90);        /* start high-speed auto-init */
    check(sb_dsp_dma_active(&sb), "high-speed auto-init is active after 0x90");
    check(sb.high_speed, "0x90 enters high-speed mode");

    /* the command port is locked: a halt and an exit request are both ignored */
    sb_dsp_write_cmd(&sb, 0xD0);
    check(sb_dsp_dma_active(&sb), "0xD0 is ignored in high-speed mode");
    sb_dsp_write_cmd(&sb, 0xDA);
    int hstotal = 0, hsirqs = 0;
    for (int block = 0; block < 4; block++) {
        int n = 0;
        hsirqs += pump(&sb, 0x80, 64, &n);
        hstotal += n;
        check(sb_dsp_dma_active(&sb), "high-speed auto-init ignores 0xDA and runs on");
    }
    check(hstotal == 256, "high-speed auto-init transferred four 64-byte blocks");
    check(hsirqs == 4, "high-speed auto-init raised one interrupt per block");

    /* only a DSP reset leaves high-speed mode */
    check(do_reset(&sb) == 0xAA, "reset leaves high-speed mode");
    check(!sb.high_speed, "high-speed mode is clear after a reset");
    check(!sb_dsp_dma_active(&sb), "reset stops the high-speed transfer");

    /* 0x91 high-speed single-cycle: one block from 0x48, then stop but stay locked */
    sb_dsp_write_cmd(&sb, 0x48);
    sb_dsp_write_cmd(&sb, 31);          /* block size 32 */
    sb_dsp_write_cmd(&sb, 0);
    sb_dsp_write_cmd(&sb, 0x91);        /* start high-speed single-cycle */
    check(sb_dsp_dma_active(&sb), "high-speed single-cycle is active after 0x91");
    int hs1 = 0;
    int hs1irqs = pump(&sb, 0x80, 1000, &hs1);
    check(hs1 == 32, "high-speed single-cycle transfers exactly one block");
    check(hs1irqs == 1, "high-speed single-cycle raises one interrupt");
    check(!sb_dsp_dma_active(&sb), "high-speed single-cycle stops at terminal count");
    check(sb.high_speed, "high-speed mode persists after a single-cycle block");

    /* the port stays locked until reset: a fresh transfer command is ignored */
    sb_dsp_write_cmd(&sb, 0x14);
    sb_dsp_write_cmd(&sb, 0xFF);
    sb_dsp_write_cmd(&sb, 0x00);
    check(!sb_dsp_dma_active(&sb), "command port stays locked until a reset");

    /* after a reset, ordinary commands work again */
    check(do_reset(&sb) == 0xAA, "reset after high-speed returns 0xAA");
    sb_dsp_write_cmd(&sb, 0xD1);
    check(sb.speaker, "ordinary commands resume after a reset");

    if (failures) {
        printf("\n%d check(s) FAILED\n", failures);
        return 1;
    }
    printf("\nall SB DSP checks passed\n");
    return 0;
}
