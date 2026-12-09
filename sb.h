/* sb.h - Sound Blaster DSP core (8-bit mono PCM command engine) */
#ifndef SB_H
#define SB_H

#include <stdint.h>
#include <stdbool.h>

/*
 * The DSP of an original 8-bit mono Sound Blaster, modelled as a self-contained
 * command engine. It owns only its own state: the reset handshake, the command
 * and argument assembly written at the command port, the small reply FIFO read
 * back at the data port, the sample-rate time constant, and the PCM playback
 * setup (direct output, single-cycle DMA, and auto-init DMA).
 *
 * It does not touch the bus or the interrupt controller itself. The host walks
 * the DMA channel and feeds each fetched byte in through sb_dsp_dma_byte, which
 * returns the converted sample and, at the end of a block, raises the internal
 * interrupt flag. The host reflects that flag onto the PIC line; a read of the
 * read-buffer status port (base + 0xE) acknowledges it, as on real hardware.
 *
 * The advertised DSP version defaults to 2.01 (major 2, minor 1): still 8-bit
 * mono, but with the auto-init DMA that SB 2.0 drivers and most games expect.
 *
 * SB 2.0 also adds the high-speed DMA commands (0x90 auto-init, 0x91
 * single-cycle), which reach the higher sample rates by taking the DSP out of
 * the command loop: once a high-speed transfer starts, the DSP ignores every
 * further command-port write until a DSP reset. The reply FIFO and the
 * interrupt acknowledge on the status port still work, since those are other
 * ports. The length comes from the preceding 0x48 block-size command.
 */

/* Default DSP version: SB 2.0 (DSP 2.01), the 8-bit auto-init generation. */
#define SB_DSP_MAJOR 2
#define SB_DSP_MINOR 1

/* PCM playback mode. */
typedef enum sb_mode {
    SB_IDLE,            /* no DMA transfer in progress */
    SB_DMA_SINGLE,      /* single-cycle DMA: one block, then stop */
    SB_DMA_AUTO,        /* auto-init DMA: reload and continue each block */
} sb_mode_t;

typedef struct sb_dsp {
    /* identity, fixed at power-on */
    uint8_t ver_major;
    uint8_t ver_minor;

    /* reset handshake on the reset port (base + 0x6) */
    uint8_t reset_last;     /* last value written, to spot the 1 -> 0 edge */

    /* command and argument assembly at the command port (base + 0xC) */
    uint8_t cmd;            /* command byte awaiting its arguments */
    bool    have_cmd;       /* a command is mid-assembly */
    uint8_t args[2];        /* collected argument bytes */
    int     need_args;      /* arguments still expected */
    int     got_args;       /* arguments collected so far */

    /* reply FIFO read back at the data port (base + 0xA) */
    uint8_t out_fifo[16];
    int     out_head;
    int     out_tail;
    int     out_count;

    /* playback setup */
    sb_mode_t mode;
    bool    active;         /* DMA running (not paused by 0xD0) */
    bool    speaker;        /* output amplifier enabled (0xD1 / 0xD3) */
    uint8_t time_const;     /* 0x40 argument */
    uint32_t rate;          /* sample rate in Hz, derived from time_const */
    int     block_len;      /* bytes per block (from 0x48, or a 0x14 length) */
    int     dma_remain;     /* bytes left in the block being transferred */
    bool    exit_auto;      /* 0xDA: finish this block, then stop */
    bool    high_speed;     /* 0x90/0x91: command port locked until a reset */

    /* interrupt and output */
    bool    irq_pending;    /* 8-bit DMA (or 0xF2) interrupt, awaiting ack */
    int16_t last_sample;    /* last converted sample (held while idle/paused) */
    bool    direct_out;     /* a fresh direct-DAC sample is in last_sample */
} sb_dsp_t;

/* Power-on reset: clears all state and fixes the advertised DSP version. */
void sb_dsp_reset(sb_dsp_t *s);

/* Write to the reset port (base + 0x6); a 1 -> 0 edge resets the DSP. */
void sb_dsp_write_reset(sb_dsp_t *s, uint8_t val);

/* Write a command or argument byte to the command port (base + 0xC). */
void sb_dsp_write_cmd(sb_dsp_t *s, uint8_t val);

/* Read one reply byte from the data port (base + 0xA). */
uint8_t sb_dsp_read_data(sb_dsp_t *s);

/* Write-buffer status at the command port (base + 0xC) read: bit 7 = busy. */
uint8_t sb_dsp_write_status(const sb_dsp_t *s);

/*
 * Read-buffer status at base + 0xE: bit 7 set when a reply byte is waiting.
 * Reading this port also acknowledges a pending 8-bit DMA interrupt.
 */
uint8_t sb_dsp_read_status(sb_dsp_t *s);

/* True while a DMA block is active and unpaused, so the host should pump it. */
bool sb_dsp_dma_active(const sb_dsp_t *s);

/*
 * Feed one byte fetched from the DMA channel. Returns the converted signed
 * sample and advances the block; at terminal count it raises irq_pending and
 * either stops (single-cycle) or reloads (auto-init).
 */
int16_t sb_dsp_dma_byte(sb_dsp_t *s, uint8_t byte);

#endif /* SB_H */
