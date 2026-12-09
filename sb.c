/* sb.c - Sound Blaster DSP core (8-bit mono PCM command engine) */
#include "sb.h"

#include <string.h>

/* Convert an unsigned 8-bit PCM byte (0x80 centred) to a signed 16-bit sample. */
static int16_t pcm8_to_s16(uint8_t byte)
{
    return (int16_t)(((int)byte - 128) * 256);
}

/* Push a reply byte into the data-port FIFO, dropping it if the FIFO is full. */
static void out_push(sb_dsp_t *s, uint8_t byte)
{
    if (s->out_count >= (int)sizeof(s->out_fifo))
        return;
    s->out_fifo[s->out_tail] = byte;
    s->out_tail = (s->out_tail + 1) % (int)sizeof(s->out_fifo);
    s->out_count++;
}

/* Clear everything a reset touches, leaving the fixed DSP version alone. */
static void reset_common(sb_dsp_t *s)
{
    s->reset_last = 0;
    s->cmd = 0;
    s->have_cmd = false;
    s->args[0] = s->args[1] = 0;
    s->need_args = 0;
    s->got_args = 0;
    s->out_head = s->out_tail = s->out_count = 0;
    s->mode = SB_IDLE;
    s->active = false;
    s->speaker = false;
    s->time_const = 0;
    s->rate = 0;
    s->block_len = 0;
    s->dma_remain = 0;
    s->exit_auto = false;
    s->high_speed = false;
    s->irq_pending = false;
    s->last_sample = 0;
    s->direct_out = false;
}

void sb_dsp_reset(sb_dsp_t *s)
{
    memset(s, 0, sizeof(*s));
    s->ver_major = SB_DSP_MAJOR;
    s->ver_minor = SB_DSP_MINOR;
    reset_common(s);
}

void sb_dsp_write_reset(sb_dsp_t *s, uint8_t val)
{
    /*
     * The host asserts reset by writing 1, holds it, then writes 0. The DSP
     * resets on that 1 -> 0 edge and places 0xAA in the read FIFO, which the
     * detection routine polls for.
     */
    uint8_t prev = s->reset_last;
    s->reset_last = val & 1;
    if (prev && !(val & 1)) {
        reset_common(s);
        out_push(s, 0xAA);
    }
}

/* How many argument bytes a command takes before it can be executed. */
static int cmd_arg_count(uint8_t cmd)
{
    switch (cmd) {
    case 0x10:  /* direct DAC output */
    case 0x40:  /* set time constant */
    case 0xE0:  /* DSP identification */
        return 1;
    case 0x14:  /* single-cycle 8-bit DMA output */
    case 0x48:  /* set DMA block size */
        return 2;
    default:
        return 0;
    }
}

/* Carry out a fully assembled command. */
static void cmd_execute(sb_dsp_t *s)
{
    uint8_t c = s->cmd;
    int len = s->args[0] | (s->args[1] << 8);

    switch (c) {
    case 0x10:  /* direct DAC: emit one sample immediately */
        s->last_sample = pcm8_to_s16(s->args[0]);
        s->direct_out = true;
        break;

    case 0x14:  /* single-cycle 8-bit DMA, length = args + 1 */
        s->block_len = len + 1;
        s->dma_remain = s->block_len;
        s->mode = SB_DMA_SINGLE;
        s->active = true;
        s->exit_auto = false;
        break;

    case 0x1C:  /* auto-init 8-bit DMA, length from the 0x48 block size */
        s->dma_remain = s->block_len;
        s->mode = SB_DMA_AUTO;
        s->active = true;
        s->exit_auto = false;
        break;

    case 0x90:  /* high-speed auto-init DMA, length from the 0x48 block size */
        s->dma_remain = s->block_len;
        s->mode = SB_DMA_AUTO;
        s->active = true;
        s->exit_auto = false;
        s->high_speed = true;
        break;

    case 0x91:  /* high-speed single-cycle DMA, length from the 0x48 block size */
        s->dma_remain = s->block_len;
        s->mode = SB_DMA_SINGLE;
        s->active = true;
        s->exit_auto = false;
        s->high_speed = true;
        break;

    case 0x40:  /* set time constant: rate = 1000000 / (256 - tc) */
        s->time_const = s->args[0];
        s->rate = 1000000u / (256u - s->time_const);
        break;

    case 0x48:  /* set DMA block size, length = args + 1 */
        s->block_len = len + 1;
        break;

    case 0xD0:  /* halt DMA: pause, keeping the block position */
        s->active = false;
        break;

    case 0xD1:  /* speaker (output amplifier) on */
        s->speaker = true;
        break;

    case 0xD3:  /* speaker off */
        s->speaker = false;
        break;

    case 0xD4:  /* continue DMA after a halt */
        if (s->mode != SB_IDLE)
            s->active = true;
        break;

    case 0xDA:  /* exit auto-init DMA: stop at the next block boundary */
        s->exit_auto = true;
        break;

    case 0xE0:  /* DSP identification: reply with the argument inverted */
        out_push(s, (uint8_t)~s->args[0]);
        break;

    case 0xE1:  /* DSP version: major then minor */
        out_push(s, s->ver_major);
        out_push(s, s->ver_minor);
        break;

    case 0xF2:  /* force an 8-bit interrupt (diagnostic) */
        s->irq_pending = true;
        break;

    default:
        /* unknown or unsupported command: ignore */
        break;
    }
}

void sb_dsp_write_cmd(sb_dsp_t *s, uint8_t val)
{
    /*
     * In high-speed mode the DSP has left the command loop: it ignores every
     * command-port write, including a half-assembled command, until a DSP
     * reset clears the mode. Drop the byte.
     */
    if (s->high_speed)
        return;

    if (!s->have_cmd) {
        s->cmd = val;
        s->need_args = cmd_arg_count(val);
        s->got_args = 0;
        if (s->need_args == 0) {
            cmd_execute(s);
        } else {
            s->have_cmd = true;
        }
        return;
    }

    /* collecting an argument byte for the command in progress */
    s->args[s->got_args++] = val;
    if (s->got_args >= s->need_args) {
        s->have_cmd = false;
        cmd_execute(s);
    }
}

uint8_t sb_dsp_read_data(sb_dsp_t *s)
{
    if (s->out_count == 0)
        return 0xFF;    /* nothing queued: the last byte floats high */
    uint8_t byte = s->out_fifo[s->out_head];
    s->out_head = (s->out_head + 1) % (int)sizeof(s->out_fifo);
    s->out_count--;
    return byte;
}

uint8_t sb_dsp_write_status(const sb_dsp_t *s)
{
    (void)s;
    /* bit 7 clear: the write buffer is always ready to take a byte */
    return 0x00;
}

uint8_t sb_dsp_read_status(sb_dsp_t *s)
{
    /* Reading this port acknowledges a pending 8-bit DMA interrupt. */
    s->irq_pending = false;
    return s->out_count > 0 ? 0x80 : 0x00;
}

bool sb_dsp_dma_active(const sb_dsp_t *s)
{
    return s->active && s->mode != SB_IDLE && s->dma_remain > 0;
}

int16_t sb_dsp_dma_byte(sb_dsp_t *s, uint8_t byte)
{
    s->last_sample = pcm8_to_s16(byte);

    if (s->dma_remain > 0)
        s->dma_remain--;

    if (s->dma_remain == 0) {
        /* block complete: raise the interrupt and either stop or reload */
        s->irq_pending = true;
        if (s->mode == SB_DMA_AUTO && !s->exit_auto) {
            s->dma_remain = s->block_len;
        } else {
            s->mode = SB_IDLE;
            s->active = false;
            s->exit_auto = false;
        }
    }

    return s->last_sample;
}
