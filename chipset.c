/* chipset.c - 8259A PIC (and later PIT, DMA) for idealpc */
#include "chipset.h"
#include "idealpc.h"
#include <string.h>
#include <stdio.h>

/* ========================================================================
 * 8259A PIC - Programmable Interrupt Controller
 *
 * idealpc models the AT pair: a master 8259A at ports 20h-21h and a slave at
 * A0h-A1h cascaded on the master's IR2, giving IRQ0-15. A slave request drives
 * IR2, and interrupt acknowledge chains to the slave for its vector. See
 * pic_raise / pic_lower / pic_acknowledge.
 * ======================================================================== */

/* master at 20h/21h, slave at A0h/A1h; the even port is command, odd is data */
static uint8_t pic_read(idealpc_t *pc, uint16_t port)
{
    pic_t *pic = (port & 0x80) ? &pc->pic2 : &pc->pic;
    if (!(port & 1)) {
        /* command port (20h/A0h) */
        return pic->read_isr ? pic->isr : pic->irr;
    }
    /* data port (21h/A1h): IMR */
    return pic->imr;
}

static void pic_write(idealpc_t *pc, uint16_t port, uint8_t val)
{
    pic_t *pic = (port & 0x80) ? &pc->pic2 : &pc->pic;

    if (!(port & 1)) {
        if (val & 0x10) {
            /* ICW1 */
            pic->icw[0] = val;
            pic->icw_step = 1;
            pic->init_mode = true;
            pic->imr = 0;
            pic->isr = 0;
            pic->irr = 0;
            pic->read_isr = false;
            pic->priority = 7;
        } else if (val & 0x08) {
            /* OCW3 */
            if (val & 0x02)
                pic->read_isr = (val & 0x01);
        } else {
            /* OCW2 - EOI commands */
            int eoi_type = (val >> 5) & 7;
            switch (eoi_type) {
            case 1: /* non-specific EOI */
                /* clear highest priority in-service bit */
                for (int i = 0; i < 8; i++) {
                    int pri = (pic->priority + 1 + i) & 7;
                    if (pic->isr & (1 << pri)) {
                        pic->isr &= ~(1 << pri);
                        break;
                    }
                }
                break;
            case 3: /* specific EOI */
                pic->isr &= ~(1 << (val & 7));
                break;
            case 5: /* rotate on non-specific EOI */
                for (int i = 0; i < 8; i++) {
                    int pri = (pic->priority + 1 + i) & 7;
                    if (pic->isr & (1 << pri)) {
                        pic->isr &= ~(1 << pri);
                        pic->priority = pri;
                        break;
                    }
                }
                break;
            case 7: /* rotate on specific EOI */
                pic->isr &= ~(1 << (val & 7));
                pic->priority = val & 7;
                break;
            }
        }
        return;
    }

    /* data port (21h/A1h) */
    if (pic->init_mode) {
        pic->icw[pic->icw_step] = val;
        switch (pic->icw_step) {
        case 1: /* ICW2 - vector base */
            pic->vector_base = val & 0xF8;
            /* ICW1 bit 1 (SNGL) set = single PIC, so ICW3 is skipped. ICW4
             * follows only when ICW1 bit 0 (IC4) is set; otherwise init ends
             * here. In cascade mode ICW3 is next. */
            if (pic->icw[0] & 0x02) {
                if (pic->icw[0] & 0x01)
                    pic->icw_step = 3;
                else
                    pic->init_mode = false;
            } else {
                pic->icw_step = 2;
            }
            break;
        case 2: /* ICW3 - cascade config */
            /* if ICW1 bit 0 set = ICW4 needed */
            if (pic->icw[0] & 0x01)
                pic->icw_step = 3;
            else
                pic->init_mode = false;
            break;
        case 3: /* ICW4 */
            pic->init_mode = false;
            break;
        }
    } else {
        /* OCW1 - interrupt mask */
        pic->imr = val;
    }
}

void pic_init(pic_t *pic, idealpc_t *pc)
{
    memset(pic, 0, sizeof(*pic));
    pic->vector_base = 0x08; /* default: IRQ0 = INT 08h */
    pic->imr = 0xFF; /* all masked until BIOS inits */
    bus_register_io(&pc->bus, 0x20, 2, pic_read, pic_write);

    /*
     * AT slave 8259A at A0h/A1h, cascaded on the master's IR2, serving
     * IRQ8-15 (RTC on 8, hard disk on 14). A slave request is mirrored onto
     * the master's IR2 and acknowledge chains to the slave for the vector.
     */
    memset(&pc->pic2, 0, sizeof(pc->pic2));
    pc->pic2.vector_base = 0x70; /* default: IRQ8 = INT 70h */
    pc->pic2.imr = 0xFF;
    bus_register_io(&pc->bus, 0xA0, 2, pic_read, pic_write);
}

void pic_raise_irq(pic_t *pic, int irq)
{
    pic->irr |= (1 << irq);
}

void pic_lower_irq(pic_t *pic, int irq)
{
    pic->irr &= ~(1 << irq);
}

/*
 * Mirror the slave controller's output onto the master's IR2 input. The slave's
 * INT pin is asserted whenever it has an unmasked request pending, and that pin
 * is wired to the master's IR2. Recomputing IR2 from the slave state each time
 * the slave changes keeps the cascade level-accurate without a dedicated wire.
 */
static void pic_cascade_update(idealpc_t *pc)
{
    if (pc->pic2.irr & ~pc->pic2.imr)
        pc->pic.irr |= (1 << 2);
    else
        pc->pic.irr &= ~(1 << 2);
}

/*
 * Raise or lower an interrupt by its AT IRQ number (0-15). Lines 0-7 are on the
 * master, 8-15 on the slave; a slave line also drives the master's IR2 cascade.
 * Devices on the slave (RTC on 8, hard disk on 14) use these instead of poking
 * a controller directly.
 */
void pic_raise(idealpc_t *pc, int irq)
{
    if (irq >= 8)
        pc->pic2.irr |= (1 << (irq - 8));
    else
        pc->pic.irr |= (1 << irq);
    pic_cascade_update(pc);
}

void pic_lower(idealpc_t *pc, int irq)
{
    if (irq >= 8)
        pc->pic2.irr &= ~(1 << (irq - 8));
    else
        pc->pic.irr &= ~(1 << irq);
    pic_cascade_update(pc);
}

/*
 * Acknowledge the highest-priority pending interrupt and return its vector, or
 * -1 if none can be delivered. When the master selects IR2 (the cascade), the
 * slave supplies the real vector: the CPU's second INTA cycle is steered to the
 * slave on a real AT, and that is modeled here by chaining the two lookups.
 */
int pic_acknowledge(idealpc_t *pc)
{
    pic_cascade_update(pc);
    int vec = pic_get_interrupt(&pc->pic);
    if (vec < 0)
        return -1;
    if ((vec - pc->pic.vector_base) == 2) {
        int svec = pic_get_interrupt(&pc->pic2);
        if (svec >= 0)
            return svec;
        /* slave deasserted between request and ack: slave spurious IR7 */
        return pc->pic2.vector_base + 7;
    }
    return vec;
}

int pic_get_interrupt(pic_t *pic)
{
    /* find highest priority unmasked, non-in-service request */
    uint8_t pending = pic->irr & ~pic->imr;
    if (!pending)
        return -1;

    for (int i = 0; i < 8; i++) {
        int pri = (pic->priority + 1 + i) & 7;
        if (pending & (1 << pri)) {
            /* check if higher-priority interrupt is in service */
            for (int j = 0; j < i; j++) {
                int hp = (pic->priority + 1 + j) & 7;
                if (pic->isr & (1 << hp))
                    return -1; /* blocked by higher priority */
            }
            pic->irr &= ~(1 << pri);
            pic->isr |= (1 << pri);
            return pic->vector_base + pri;
        }
    }
    return -1;
}

void pic_tick(pic_t *pic, idealpc_t *pc)
{
    /* keep the master's cascade input in step with the slave before deciding */
    if (pic == &pc->pic)
        pic_cascade_update(pc);

    uint8_t pending = pic->irr & ~pic->imr;
    /* check if any unmasked interrupt can preempt current ISR */
    for (int i = 0; i < 8; i++) {
        int pri = (pic->priority + 1 + i) & 7;
        if (pic->isr & (1 << pri))
            break; /* higher priority in service, no preempt */
        if (pending & (1 << pri)) {
            pc->cpu.irq_pending = true;
            return;
        }
    }
    pc->cpu.irq_pending = false;
}

/* ========================================================================
 * 8254 PIT - Programmable Interval Timer (ports 40h-43h)
 * ======================================================================== */

/*
 * The status byte a read-back command latches: the OUT pin state (bit 7), the
 * null-count flag (bit 6, set while a written count has not yet been loaded into
 * the counting element), and the programmed rw mode, mode, and BCD bits as the
 * control word set them.
 */
static uint8_t pit_status_byte(const pit_channel_t *ch)
{
    uint8_t s = 0;
    if (ch->out)
        s |= 0x80;
    if (ch->null_count)
        s |= 0x40;
    s |= (uint8_t)((ch->rw_mode & 3) << 4);
    s |= (uint8_t)((ch->mode & 7) << 1);
    s |= ch->bcd & 1;
    return s;
}

static uint8_t pit_read(idealpc_t *pc, uint16_t port)
{
    pit_t *pit = &pc->pit;
    int ch_idx = port & 3;

    if (ch_idx == 3)
        return 0xFF; /* control port is write-only */

    pit_channel_t *ch = &pit->ch[ch_idx];
    uint8_t val;

    /* a latched status byte is returned before any latched count */
    if (ch->status_latched) {
        ch->status_latched = false;
        return ch->status_latch;
    }

    if (ch->latched) {
        if (!ch->msb_next || ch->rw_mode != 3) {
            val = ch->latch & 0xFF;
            if (ch->rw_mode == 3)
                ch->msb_next = true;
            else
                ch->latched = false;
        } else {
            val = (ch->latch >> 8) & 0xFF;
            ch->msb_next = false;
            ch->latched = false;
        }
    } else {
        uint16_t count = ch->count;
        if (!ch->msb_next || ch->rw_mode != 3) {
            val = count & 0xFF;
            if (ch->rw_mode == 3)
                ch->msb_next = true;
        } else {
            val = (count >> 8) & 0xFF;
            ch->msb_next = false;
        }
    }
    return val;
}

static void pit_write(idealpc_t *pc, uint16_t port, uint8_t val)
{
    pit_t *pit = &pc->pit;
    int ch_idx = port & 3;

    if (ch_idx == 3) {
        /* control word */
        int sel = (val >> 6) & 3;
        if (sel == 3) {
            /*
             * Read-back command (8254). Bit 5 low latches the count of each
             * selected counter, bit 4 low latches its status byte; both can be
             * requested at once, and then the status byte reads out before the
             * count. A latch is ignored if one of the same kind is still waiting
             * to be read, so the first latched value is preserved.
             */
            bool latch_count = !(val & 0x20);
            bool latch_status = !(val & 0x10);
            for (int i = 0; i < 3; i++) {
                if (!(val & (2 << i)))
                    continue;
                if (latch_status && !pit->ch[i].status_latched) {
                    pit->ch[i].status_latch = pit_status_byte(&pit->ch[i]);
                    pit->ch[i].status_latched = true;
                }
                if (latch_count && !pit->ch[i].latched) {
                    pit->ch[i].latch = pit->ch[i].count;
                    pit->ch[i].latched = true;
                }
            }
            return;
        }

        pit_channel_t *ch = &pit->ch[sel];
        int rw = (val >> 4) & 3;
        if (rw == 0) {
            /* counter latch command */
            ch->latch = ch->count;
            ch->latched = true;
            return;
        }
        ch->rw_mode = rw;
        ch->mode = (val >> 1) & 7;
        ch->bcd = val & 1;
        ch->msb_next = false;
        ch->reload_pending = false;
        ch->counting = false;
        ch->null_count = true;      /* no count loaded until one is written */
        ch->out = (ch->mode == 0) ? false : true;
        return;
    }

    /* data port */
    pit_channel_t *ch = &pit->ch[ch_idx];
    switch (ch->rw_mode) {
    case 1: /* LSB only */
        ch->reload = (ch->reload & 0xFF00) | val;
        ch->reload_pending = true;
        ch->null_count = true;
        break;
    case 2: /* MSB only */
        ch->reload = (ch->reload & 0x00FF) | ((uint16_t)val << 8);
        ch->reload_pending = true;
        ch->null_count = true;
        break;
    case 3: /* LSB then MSB */
        if (!ch->msb_next) {
            ch->reload = (ch->reload & 0xFF00) | val;
            ch->msb_next = true;
        } else {
            ch->reload = (ch->reload & 0x00FF) | ((uint16_t)val << 8);
            ch->msb_next = false;
            ch->reload_pending = true;
            ch->null_count = true;
        }
        break;
    }
}

void pit_init(pit_t *pit, idealpc_t *pc)
{
    memset(pit, 0, sizeof(*pit));
    for (int i = 0; i < 3; i++)
        pit->ch[i].out = true;
    /*
     * Channels 0 and 1 have their gate inputs tied high on the PC/AT, so they
     * always count. Channel 2's gate is the speaker tone enable, port 61h bit 0,
     * which is low at power-on; sysctl_write drives it high when the guest sets
     * that bit. Start it low to match the hardware rather than gated on.
     */
    pit->ch[0].gate = true;
    pit->ch[1].gate = true;
    pit->ch[2].gate = false;
    bus_register_io(&pc->bus, 0x40, 4, pit_read, pit_write);
}

/*
 * Decrement a counter by one, honouring BCD mode. In binary the value wraps
 * 0x0000 -> 0xFFFF; in BCD it is four packed decimal digits that wrap 0x0000 ->
 * 0x9999 with a borrow across digits. The guest writes the reload in the same
 * encoding, so no conversion is needed on load.
 */
static uint16_t pit_dec(uint16_t count, bool bcd)
{
    if (!bcd)
        return (uint16_t)(count - 1);
    if (count & 0x000F)
        return (uint16_t)(count - 0x0001);
    if (count & 0x00F0)
        return (uint16_t)((count - 0x0010) | 0x0009);
    if (count & 0x0F00)
        return (uint16_t)((count - 0x0100) | 0x0099);
    if (count & 0xF000)
        return (uint16_t)((count - 0x1000) | 0x0999);
    return 0x9999;
}

/* Decrement one channel by a tick; returns true if the output changed. */
static bool pit_tick_channel(pit_channel_t *ch)
{
    if (!ch->gate && ch->mode != 1 && ch->mode != 5)
        return false;

    if (ch->reload_pending) {
        /*
         * A reload of 0 means a full 65536-count period on the 8254 (10000h in
         * BCD): the counter loads 0 and the first decrement wraps it to 0xFFFF,
         * so it counts the whole range before reaching terminal count. The
         * per-mode decrements below wrap a uint16_t, so storing 0 as-is gives
         * exactly that; there is no separate zero case to special-case.
         */
        ch->count = ch->reload;
        ch->reload_pending = false;
        ch->counting = true;
        ch->null_count = false;     /* the count is now in the counting element */
        if (ch->mode == 0)
            ch->out = false;
    }

    if (!ch->counting)
        return false;

    bool old_out = ch->out;
    /* the value a down-by-two or odd reload underflows to: 0xFFFF binary, 0x9999
     * BCD (the maximum count, reached only by wrapping past zero) */
    uint16_t uflow = ch->bcd ? 0x9999 : 0xFFFF;

    switch (ch->mode) {
    case 0: /* interrupt on terminal count */
        /*
         * Decrement with wraparound rather than clamping at zero: a reload of 0
         * must count the full period before terminal count (65536 binary, 10000
         * BCD), and the real counter keeps running past zero while OUT stays
         * high. OUT is raised once when the count reaches zero and held until a
         * new count is written, so the later wrap-around sets it again with no
         * edge.
         */
        ch->count = pit_dec(ch->count, ch->bcd);
        if (ch->count == 0)
            ch->out = true;
        break;
    case 2: /* rate generator */
        ch->count = pit_dec(ch->count, ch->bcd);
        if (ch->count == 1)
            ch->out = false;
        else if (ch->count == 0) {
            ch->count = ch->reload;
            ch->out = true;
        }
        break;
    case 3: /* square wave */
        ch->count = pit_dec(pit_dec(ch->count, ch->bcd), ch->bcd);
        /* An odd reload decrements past zero to the underflow value rather than
         * landing on it; treat that as the terminal count too, so odd divisors
         * (the common case for BIOS beeps) still toggle the output. */
        if (ch->count == 0 || ch->count == uflow) {
            ch->out = !ch->out;
            ch->count = ch->reload;
        }
        break;
    case 1: /* one-shot */
    case 4: /* software strobe */
        if (ch->count > 0)
            ch->count = pit_dec(ch->count, ch->bcd);
        if (ch->count == 0)
            ch->out = !old_out;
        break;
    case 5: /* hardware strobe */
        if (ch->counting && ch->count > 0)
            ch->count = pit_dec(ch->count, ch->bcd);
        if (ch->count == 0)
            ch->out = true;
        break;
    }

    return ch->out != old_out;
}

/* ========================================================================
 * System control port B (61h)
 * ======================================================================== */

static uint8_t sysctl_read(idealpc_t *pc, uint16_t port)
{
    (void)port;
    uint8_t v = pc->port61 & 0x0F;
    /* bit 4: DRAM refresh request, toggles continuously so POST sees life */
    if ((pc->cpu.cycles >> 3) & 1)
        v |= 0x10;
    /* bit 5: timer channel 2 output (speaker tone) */
    if (pc->pit.ch[2].out)
        v |= 0x20;
    return v;
}

static void sysctl_write(idealpc_t *pc, uint16_t port, uint8_t val)
{
    (void)port;
    /* trace the speaker tone gate (both bit 0 and bit 1 set) switching state,
     * so a headless test can see a POST beep sound */
    if (pc->debug & DBG_SPKR) {
        bool was = (pc->port61 & 0x03) == 0x03;
        bool now = (val & 0x03) == 0x03;
        if (now && !was)
            fprintf(stderr, "SPKR ON\n");
        else if (!now && was)
            fprintf(stderr, "SPKR OFF\n");
    }
    pc->port61 = val;
    /* bit 0 gates timer channel 2 (the speaker tone generator) */
    pc->pit.ch[2].gate = (val & 0x01) != 0;
    /* bit 1 (and the gate change) alters the effective speaker output; let the
     * audio renderer latch it with the current cycle so tone and direct-toggle
     * PWM/PCM playback both time correctly */
    speaker_level_changed(&pc->speaker, pc->cpu.cycles);
}

void sysctl_init(idealpc_t *pc)
{
    pc->port61 = 0;
    bus_register_io(&pc->bus, 0x61, 1, sysctl_read, sysctl_write);
}

void pit_tick(pit_t *pit, idealpc_t *pc, uint64_t cpu_cycles)
{
    uint64_t start = pit->last_tick;
    uint64_t elapsed = cpu_cycles - start;
    pit->last_tick = cpu_cycles;

    int clock_hz = pc->turbo ? IDEALPC_CLOCK_HZ_TURBO : IDEALPC_CLOCK_HZ;
    static uint64_t pit_accum = 0;
    pit_accum += elapsed * PIT_CLOCK_HZ;
    uint64_t ticks = pit_accum / clock_hz;
    pit_accum %= clock_hz;

    for (uint64_t t = 0; t < ticks; t++) {
        /* channel 0: system timer -> IRQ0 */
        if (pit_tick_channel(&pit->ch[0])) {
            if (pit->ch[0].out)
                pic_raise_irq(&pc->pic, 0);
        }
        /* channel 1: DRAM refresh, ticked only */
        pit_tick_channel(&pit->ch[1]);
        /* channel 2: PC speaker tone. On an output toggle, timestamp it at the
         * interpolated cycle within this batch so the speaker renders the
         * square wave with the right frequency. */
        if (pit_tick_channel(&pit->ch[2])) {
            uint64_t at = start + (t + 1) * elapsed / ticks;
            speaker_level_changed(&pc->speaker, at);
        }
    }
}

/* ========================================================================
 * 8237 DMA controller (primary, channels 0-3)
 * Ports 00h-0Fh (channel and control registers), 81h-83h/87h (page registers)
 * ======================================================================== */

static uint8_t dma_read(idealpc_t *pc, uint16_t port)
{
    dma_t *dma = &pc->dma;

    switch (port) {
    case 0x00: case 0x02: case 0x04: case 0x06:
    {
        /* current address register (channels 0-3), low then high byte */
        int ch = port >> 1;
        uint8_t val;
        if (!dma->flipflop)
            val = dma->ch[ch].curr_addr & 0xFF;
        else
            val = (dma->ch[ch].curr_addr >> 8) & 0xFF;
        dma->flipflop = !dma->flipflop;
        return val;
    }
    case 0x01: case 0x03: case 0x05: case 0x07:
    {
        /* current count register, low then high byte */
        int ch = (port - 1) >> 1;
        uint8_t val;
        if (!dma->flipflop)
            val = dma->ch[ch].curr_count & 0xFF;
        else
            val = (dma->ch[ch].curr_count >> 8) & 0xFF;
        dma->flipflop = !dma->flipflop;
        return val;
    }
    case 0x08: /* status register: TC bits clear on read */
    {
        uint8_t s = dma->status;
        dma->status &= 0xF0;
        return s;
    }
    }
    return 0xFF;
}

static void dma_write(idealpc_t *pc, uint16_t port, uint8_t val)
{
    dma_t *dma = &pc->dma;

    switch (port) {
    case 0x00: case 0x02: case 0x04: case 0x06:
    {
        int ch = port >> 1;
        if (!dma->flipflop)
            dma->ch[ch].base_addr = (dma->ch[ch].base_addr & 0xFF00) | val;
        else
            dma->ch[ch].base_addr = (dma->ch[ch].base_addr & 0x00FF) |
                ((uint16_t)val << 8);
        dma->ch[ch].curr_addr = dma->ch[ch].base_addr;
        dma->flipflop = !dma->flipflop;
        break;
    }
    case 0x01: case 0x03: case 0x05: case 0x07:
    {
        int ch = (port - 1) >> 1;
        if (!dma->flipflop)
            dma->ch[ch].base_count = (dma->ch[ch].base_count & 0xFF00) | val;
        else
            dma->ch[ch].base_count = (dma->ch[ch].base_count & 0x00FF) |
                ((uint16_t)val << 8);
        dma->ch[ch].curr_count = dma->ch[ch].base_count;
        dma->flipflop = !dma->flipflop;
        break;
    }
    case 0x08: /* command register */
        dma->command = val;
        break;
    case 0x09: /* software request register: not implemented */
        break;
    case 0x0A: /* single channel mask */
        dma->ch[val & 3].masked = (val & 4) != 0;
        break;
    case 0x0B: /* mode register */
        dma->ch[val & 3].mode = val;
        break;
    case 0x0C: /* clear byte pointer flip-flop */
        dma->flipflop = false;
        break;
    case 0x0D: /* master clear */
        dma->flipflop = false;
        dma->status = 0;
        dma->command = 0;
        for (int i = 0; i < 4; i++)
            dma->ch[i].masked = true;
        break;
    case 0x0E: /* clear mask register (enable all channels) */
        for (int i = 0; i < 4; i++)
            dma->ch[i].masked = false;
        break;
    case 0x0F: /* write all mask bits */
        for (int i = 0; i < 4; i++)
            dma->ch[i].masked = (val >> i) & 1;
        break;
    }
}

/*
 * The AT adds a second 8237 at ports C0h-DFh for the 16-bit channels 4-7
 * (channel 4 is the cascade to the first controller). Its registers sit on
 * even addresses, so the port decode drops the low bit: r = (port - C0h) >> 1.
 * Only the register latching is modeled; no 16-bit channel drives a transfer
 * yet. POST writes test patterns to the address and count registers and reads
 * them back, so they must latch (QUADTEL stops with code 12h otherwise).
 */
static uint8_t dma2_read(idealpc_t *pc, uint16_t port)
{
    dma_t *dma = &pc->dma;
    int r = (port - 0xC0) >> 1;
    switch (r) {
    case 0: case 2: case 4: case 6:
    {
        dma_channel_t *ch = &dma->ch[4 + (r >> 1)];
        uint8_t val = dma->flipflop2 ? (ch->curr_addr >> 8)
                                     : (ch->curr_addr & 0xFF);
        dma->flipflop2 = !dma->flipflop2;
        return val;
    }
    case 1: case 3: case 5: case 7:
    {
        dma_channel_t *ch = &dma->ch[4 + (r >> 1)];
        uint8_t val = dma->flipflop2 ? (ch->curr_count >> 8)
                                     : (ch->curr_count & 0xFF);
        dma->flipflop2 = !dma->flipflop2;
        return val;
    }
    case 8: /* status: TC bits clear on read */
    {
        uint8_t s = dma->status2;
        dma->status2 &= 0xF0;
        return s;
    }
    }
    return 0xFF;
}

static void dma2_write(idealpc_t *pc, uint16_t port, uint8_t val)
{
    dma_t *dma = &pc->dma;
    int r = (port - 0xC0) >> 1;
    switch (r) {
    case 0: case 2: case 4: case 6:
    {
        dma_channel_t *ch = &dma->ch[4 + (r >> 1)];
        if (dma->flipflop2)
            ch->base_addr = (ch->base_addr & 0x00FF) | ((uint16_t)val << 8);
        else
            ch->base_addr = (ch->base_addr & 0xFF00) | val;
        ch->curr_addr = ch->base_addr;
        dma->flipflop2 = !dma->flipflop2;
        break;
    }
    case 1: case 3: case 5: case 7:
    {
        dma_channel_t *ch = &dma->ch[4 + (r >> 1)];
        if (dma->flipflop2)
            ch->base_count = (ch->base_count & 0x00FF) | ((uint16_t)val << 8);
        else
            ch->base_count = (ch->base_count & 0xFF00) | val;
        ch->curr_count = ch->base_count;
        dma->flipflop2 = !dma->flipflop2;
        break;
    }
    case 8: /* command register */
        dma->command2 = val;
        break;
    case 9: /* software request: not implemented */
        break;
    case 10: /* single channel mask (channels 4-7) */
        dma->ch[4 + (val & 3)].masked = (val & 4) != 0;
        break;
    case 11: /* mode register */
        dma->ch[4 + (val & 3)].mode = val;
        break;
    case 12: /* clear byte pointer flip-flop */
        dma->flipflop2 = false;
        break;
    case 13: /* master clear */
        dma->flipflop2 = false;
        dma->status2 = 0;
        dma->command2 = 0;
        for (int i = 4; i < 8; i++)
            dma->ch[i].masked = true;
        break;
    case 14: /* clear mask register */
        for (int i = 4; i < 8; i++)
            dma->ch[i].masked = false;
        break;
    case 15: /* write all mask bits */
        for (int i = 0; i < 4; i++)
            dma->ch[4 + i].masked = (val >> i) & 1;
        break;
    }
}

/*
 * DMA page registers hold bits 16-23 of the transfer address. The channel to
 * port mapping is the PC/AT layout; channel 2 (floppy) is at 81h. Ports 80h-8Fh
 * are all latches: the four mapped ones feed a DMA channel, the rest are spare
 * registers that still hold what is written. POST writes test patterns to the
 * whole 80h-8Fh range and reads them back, so every port must latch or the
 * read-back test fails (QUADTEL does this; it stops with code 0Ch otherwise).
 */
static uint8_t dma_page_read(idealpc_t *pc, uint16_t port)
{
    return pc->dma.page_reg[port & 0x0F];
}

static void dma_page_write(idealpc_t *pc, uint16_t port, uint8_t val)
{
    dma_t *dma = &pc->dma;
    /* Port 80h is the spare DMA page latch the AT (and our BIOS) uses for POST
     * checkpoint codes. With the 'i' debug flag, echo it like a POST card. */
    if (port == 0x80 && (pc->debug & DBG_POST))
        fprintf(stderr, "POST %02X\n", val);
    dma->page_reg[port & 0x0F] = val;
    switch (port) {
    case 0x81: dma->ch[2].page = val; break;
    case 0x82: dma->ch[3].page = val; break;
    case 0x83: dma->ch[1].page = val; break;
    case 0x87: dma->ch[0].page = val; break;
    }
}

void dma_init(dma_t *dma, idealpc_t *pc)
{
    memset(dma, 0, sizeof(*dma));
    for (int i = 0; i < 8; i++)
        dma->ch[i].masked = true;

    bus_register_io(&pc->bus, 0x00, 16, dma_read, dma_write);
    bus_register_io(&pc->bus, 0x80, 16, dma_page_read, dma_page_write);
    bus_register_io(&pc->bus, 0xC0, 32, dma2_read, dma2_write);
}

int dma_transfer(dma_t *dma, idealpc_t *pc, int channel,
    uint8_t *buf, int count, bool to_memory, bool *reached_tc)
{
    dma_channel_t *ch = &dma->ch[channel];
    if (reached_tc)
        *reached_tc = false;
    if ((pc->debug & DBG_DMA) && channel == 2)
        fprintf(stderr, "DMA2: req=%d to_mem=%d masked=%d addr=%04X "
            "count=%04X page=%02X mode=%02X\n", count, to_memory, ch->masked,
            ch->curr_addr, ch->curr_count, ch->page, ch->mode);
    if (ch->masked)
        return 0;

    int transferred = 0;
    uint32_t page_base = (uint32_t)ch->page << 16;

    /*
     * Mode-register bits 3-2 select the transfer type: 00 verify, 01 write (to
     * memory), 10 read (from memory). A verify transfer clocks the device data
     * through for CRC checking but moves nothing on the host bus, so the address
     * and count still advance while no memory is touched. The 5170 AT BIOS uses
     * this for INT 13h AH=04h (verify sectors): it programs channel 2 for a
     * verify transfer and issues an ordinary FDC READ, since the AT's 8272A has
     * no VERIFY command of its own. Honour it so a verify reaches terminal count
     * and reports success without writing the sectors into guest memory.
     */
    bool verify = ((ch->mode >> 2) & 3) == 0;

    while (count > 0 && ch->curr_count != 0xFFFF) {
        uint32_t addr = page_base | ch->curr_addr;

        if (verify)
            ;                           /* no host transfer, just count it */
        else if (to_memory)
            bus_write8(&pc->bus, addr, *buf++);
        else
            *buf++ = bus_read8(&pc->bus, addr);

        /* mode bit 5 selects address decrement */
        if (ch->mode & 0x20)
            ch->curr_addr--;
        else
            ch->curr_addr++;

        ch->curr_count--;
        transferred++;
        count--;
    }

    if (ch->curr_count == 0xFFFF) {
        /* terminal count reached */
        if (reached_tc)
            *reached_tc = true;
        dma->status |= (1 << channel);
        if (ch->mode & 0x10) {
            /* auto-init: reload the base values */
            ch->curr_addr = ch->base_addr;
            ch->curr_count = ch->base_count;
        } else {
            ch->masked = true;
        }
    }

    return transferred;
}
