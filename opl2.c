/* opl2.c - Yamaha YM3812 (OPL2) FM synthesis core */
#include "opl2.h"

#include <math.h>
#include <string.h>

/*
 * The chip has nine channels, each built from two of the eighteen operators.
 * An operator is a sine (or one of four shaped sines) whose phase advances at
 * the channel pitch and whose amplitude is shaped by an ADSR envelope. In a
 * channel the two operators are wired either in series (operator 0 modulates
 * the phase of operator 1, classic FM) or in parallel (both sound, additive).
 *
 * Signal path, per operator, per sample:
 *   phase index -> shaped-sine lookup in the log domain (attenuation units)
 *   + envelope + total level + key-scale level + tremolo, still in the log
 *   domain -> exponential table -> a signed linear sample.
 * Summing attenuations in the log domain and converting once at the end is how
 * the hardware works, and it keeps every volume control a simple addition.
 *
 * The tables below are generated from the documented formulas at first reset,
 * not transcribed from another emulator. The envelope stepping follows the
 * chip's counter model (a rate selects how often and how much the attenuation
 * moves); the exact sub-step pattern is the published 4-by-8 divider pattern.
 */

/****************************************************************
 * Operator and channel geometry
 ****************************************************************/

/*
 * Operators are addressed in the register file by a non-linear slot offset
 * within each 0x20 block: 0x00-0x05, 0x08-0x0D, 0x10-0x15, with gaps at 6-7
 * and 0x0E-0x0F. op[] is stored in that slot order; slot_to_op maps a raw
 * offset (0..0x1F) back to an op index, or -1 in a gap.
 */
static const uint8_t slot_off[OPL2_OPS] = {
    0, 1, 2, 3, 4, 5, 8, 9, 10, 11, 12, 13, 16, 17, 18, 19, 20, 21,
};
static int8_t slot_to_op[0x20];

/* Channel c's modulator (operator 0) and carrier (operator 1) op indices. */
static int8_t ch_mod[OPL2_CHANNELS];
static int8_t ch_car[OPL2_CHANNELS];

/****************************************************************
 * Generated tables
 ****************************************************************/

#define WAVE_SILENT 4096        /* a slot the waveform mutes (bigger than any att) */

static int tables_ready = 0;
static uint16_t logsin[256];            /* quarter-wave, attenuation units (256/oct) */
static uint16_t exp_tab[256];           /* fractional 2^-x mantissa */
static uint16_t wave_att[4][1024];      /* shaped-sine attenuation per phase index */
static uint8_t  wave_neg[4][1024];      /* and whether that sample is negated */

/* MULT frequency multiples, stored doubled so 0 encodes the 0.5x setting. */
static const uint8_t mult_x2[16] = {
    1, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 20, 24, 24, 30, 30,
};

/*
 * Envelope divider: of every eight ticks, which ones advance the attenuation.
 * The two low bits of the effective rate pick a row; this is the chip's
 * documented stepping pattern.
 */
static const uint8_t eg_pattern[4][8] = {
    { 0, 1, 0, 1, 0, 1, 0, 1 },
    { 0, 1, 0, 1, 1, 1, 0, 1 },
    { 0, 1, 1, 1, 0, 1, 1, 1 },
    { 0, 1, 1, 1, 1, 1, 1, 1 },
};

static void build_tables(void)
{
    if (tables_ready)
        return;

    for (int i = 0; i < 0x20; i++)
        slot_to_op[i] = -1;
    for (int i = 0; i < OPL2_OPS; i++)
        slot_to_op[slot_off[i]] = (int8_t)i;

    static const uint8_t mod_slot[OPL2_CHANNELS] = {
        0, 1, 2, 8, 9, 10, 16, 17, 18,
    };
    static const uint8_t car_slot[OPL2_CHANNELS] = {
        3, 4, 5, 11, 12, 13, 19, 20, 21,
    };
    for (int c = 0; c < OPL2_CHANNELS; c++) {
        ch_mod[c] = slot_to_op[mod_slot[c]];
        ch_car[c] = slot_to_op[car_slot[c]];
    }

    /* quarter log-sine: -log2(sin) scaled so 256 units is one octave (6 dB) */
    for (int i = 0; i < 256; i++) {
        double s = sin((i + 0.5) * M_PI / 512.0);
        logsin[i] = (uint16_t)lround(-log2(s) * 256.0);
    }
    /* exponential: the fractional part of 2^(x/256), with the 1.0 implied */
    for (int i = 0; i < 256; i++)
        exp_tab[i] = (uint16_t)lround((pow(2.0, i / 256.0) - 1.0) * 1024.0);

    /* four waveforms, built from the quarter log-sine by symmetry and muting */
    for (int p = 0; p < 1024; p++) {
        int quarter = (p >> 8) & 1;     /* second/fourth quarter of the cycle */
        int neg = (p >> 9) & 1;         /* second half of the cycle */
        int idx = quarter ? (255 - (p & 255)) : (p & 255);
        uint16_t a = logsin[idx];

        wave_att[0][p] = a;             /* full sine */
        wave_neg[0][p] = (uint8_t)neg;

        wave_att[1][p] = neg ? WAVE_SILENT : a; /* half sine */
        wave_neg[1][p] = 0;

        wave_att[2][p] = a;             /* absolute sine */
        wave_neg[2][p] = 0;

        wave_att[3][p] = quarter ? WAVE_SILENT : a; /* quarter sine */
        wave_neg[3][p] = 0;
    }

    tables_ready = 1;
}

/****************************************************************
 * Reset and register decode
 ****************************************************************/

void opl2_reset(opl2_t *o)
{
    build_tables();
    memset(o, 0, sizeof(*o));
    for (int i = 0; i < OPL2_OPS; i++) {
        o->op[i].state = OPL2_EG_OFF;
        o->op[i].env = 0x1FF;
    }
    o->noise = 1;       /* a zero LFSR would stick at zero */
}

/* Gate an operator's envelope, restarting the attack on a rising edge. */
static void set_key(opl2_op_t *op, int on)
{
    if (on && !op->key) {
        op->state = OPL2_EG_ATTACK;
        op->phase = 0;
    } else if (!on && op->key) {
        op->state = OPL2_EG_RELEASE;
    }
    op->key = on ? 1 : 0;
}

/*
 * Rhythm mode retasks the six operators of channels 6-8 into five percussion
 * voices, keyed by the 0xBD trigger bits: bass drum (channel 6, both
 * operators), hi-hat and snare (channel 7's two operators), tom-tom and top
 * cymbal (channel 8's two operators). When rhythm is off those operators fall
 * back to the normal channel key-on. Call this on a 0xBD write and whenever a
 * 6-8 channel is keyed.
 */
static void update_rhythm_keys(opl2_t *o)
{
    if (o->rhythm & 0x20) {
        set_key(&o->op[ch_mod[6]], o->rhythm & 0x10);   /* bass drum */
        set_key(&o->op[ch_car[6]], o->rhythm & 0x10);
        set_key(&o->op[ch_mod[7]], o->rhythm & 0x01);   /* hi-hat */
        set_key(&o->op[ch_car[7]], o->rhythm & 0x08);   /* snare drum */
        set_key(&o->op[ch_mod[8]], o->rhythm & 0x04);   /* tom-tom */
        set_key(&o->op[ch_car[8]], o->rhythm & 0x02);   /* top cymbal */
    } else {
        for (int c = 6; c <= 8; c++) {
            set_key(&o->op[ch_mod[c]], o->ch[c].keyon);
            set_key(&o->op[ch_car[c]], o->ch[c].keyon);
        }
    }
}

/* Key scale number: block and one fnum bit, selected by note-select. */
static int key_scale_number(const opl2_t *o, const opl2_ch_t *ch)
{
    int fbit = o->nts ? ((ch->fnum >> 8) & 1) : ((ch->fnum >> 9) & 1);
    return (ch->block << 1) | fbit;
}

void opl2_write_reg(opl2_t *o, uint8_t reg, uint8_t val)
{
    o->reg[reg] = val;

    if (reg == 0x01) {
        /* test register / waveform-select enable; nothing audible to model */
        return;
    }
    if (reg == 0x02) { o->t1_reload = val; return; }
    if (reg == 0x03) { o->t2_reload = val; return; }
    if (reg == 0x04) {
        if (val & 0x80) {
            /* IRQ reset: clear the timer flags and the IRQ line */
            o->status = 0;
            return;
        }
        o->t1_mask = (val >> 6) & 1;
        o->t2_mask = (val >> 5) & 1;
        o->t2_run = (val >> 1) & 1;
        o->t1_run = val & 1;
        if (o->t1_run)
            o->t1_count = o->t1_reload;
        if (o->t2_run)
            o->t2_count = o->t2_reload;
        return;
    }
    if (reg == 0x08) { o->nts = (val >> 6) & 1; return; }
    if (reg == 0xBD) {
        o->am_depth = (val >> 7) & 1;
        o->vib_depth = (val >> 6) & 1;
        o->rhythm = val & 0x3F;
        update_rhythm_keys(o);
        return;
    }

    int group = reg & 0xE0;
    if (group == 0x20 || group == 0x40 || group == 0x60 ||
        group == 0x80 || group == 0xE0) {
        int slot = reg & 0x1F;
        if (slot >= 0x20 || slot_to_op[slot] < 0)
            return;
        opl2_op_t *op = &o->op[slot_to_op[slot]];
        switch (group) {
        case 0x20:
            op->mult = val & 0x0F;
            op->ksr = (val >> 4) & 1;
            op->egt = (val >> 5) & 1;
            op->vib = (val >> 6) & 1;
            op->am = (val >> 7) & 1;
            break;
        case 0x40:
            op->tl = val & 0x3F;
            op->ksl = (val >> 6) & 3;
            break;
        case 0x60:
            op->dr = val & 0x0F;
            op->ar = (val >> 4) & 0x0F;
            break;
        case 0x80:
            op->rr = val & 0x0F;
            op->sl = (val >> 4) & 0x0F;
            break;
        case 0xE0:
            op->wave = val & 3;
            break;
        }
        return;
    }

    group = reg & 0xF0;
    int c = reg & 0x0F;
    if (c >= OPL2_CHANNELS)
        return;
    opl2_ch_t *ch = &o->ch[c];
    if (group == 0xA0) {
        ch->fnum = (ch->fnum & 0x300) | val;
    } else if (group == 0xB0) {
        ch->fnum = (ch->fnum & 0x0FF) | ((val & 3) << 8);
        ch->block = (val >> 2) & 7;
        ch->keyon = (val >> 5) & 1;
        /* in rhythm mode the 0xBD bits own channels 6-8, not this key-on */
        if (!((o->rhythm & 0x20) && c >= 6)) {
            set_key(&o->op[ch_mod[c]], ch->keyon);
            set_key(&o->op[ch_car[c]], ch->keyon);
        }
    } else if (group == 0xC0) {
        ch->fb = (val >> 1) & 7;
        ch->cnt = val & 1;
    }
}

void opl2_address(opl2_t *o, uint8_t addr)
{
    o->addr = addr;
}

void opl2_write(opl2_t *o, uint8_t val)
{
    opl2_write_reg(o, o->addr, val);
}

uint8_t opl2_status(const opl2_t *o)
{
    return o->status;
}

/****************************************************************
 * Timers (used by AdLib presence detection)
 ****************************************************************/

void opl2_tick_us(opl2_t *o, double us)
{
    if (o->t1_run) {
        o->t1_count += us / 80.0;       /* one count every 80 us */
        while (o->t1_count >= 256.0) {
            o->t1_count -= 256.0 - o->t1_reload;
            if (!o->t1_mask)
                o->status |= 0xC0;      /* IRQ + timer 1 flag */
        }
    }
    if (o->t2_run) {
        o->t2_count += us / 320.0;      /* one count every 320 us */
        while (o->t2_count >= 256.0) {
            o->t2_count -= 256.0 - o->t2_reload;
            if (!o->t2_mask)
                o->status |= 0xA0;      /* IRQ + timer 2 flag */
        }
    }
}

/****************************************************************
 * Envelope generator
 ****************************************************************/

/* Target attenuation for a sustain-level code (0.1875 dB units). */
static int32_t sustain_level(uint8_t sl)
{
    return sl == 15 ? 0x1F0 : (int32_t)sl << 4;
}

/* Effective 0..63 rate from a 4-bit rate parameter and the key-scale offset. */
static int effective_rate(int param, int rof)
{
    int r;
    if (param == 0)
        return 0;
    r = param * 4 + rof;
    return r > 63 ? 63 : r;
}

static void eg_step(opl2_op_t *op, int ksn, uint32_t egcnt)
{
    int rof = op->ksr ? ksn : (ksn >> 2);
    int param, rate;

    switch (op->state) {
    case OPL2_EG_OFF:
        op->env = 0x1FF;
        return;
    case OPL2_EG_ATTACK:
        param = op->ar;
        break;
    case OPL2_EG_DECAY:
        param = op->dr;
        break;
    case OPL2_EG_SUSTAIN:
        /* a sustaining voice holds; a percussive one keeps decaying */
        param = op->egt ? 0 : op->rr;
        break;
    default: /* release */
        param = op->rr;
        break;
    }

    rate = effective_rate(param, rof);
    if (rate == 0)
        goto settle;        /* rate 0 never advances */

    int rate_hi = rate >> 2;
    int rate_lo = rate & 3;
    int shift = rate_hi < 12 ? (12 - rate_hi) : 0;
    if (egcnt & ((1u << shift) - 1))
        goto settle;        /* not a tick for this rate yet */

    int inc = eg_pattern[rate_lo][(egcnt >> shift) & 7];
    if (rate_hi > 12)
        inc <<= (rate_hi - 12);         /* the fastest rates move several steps */
    if (inc == 0)
        goto settle;

    if (op->state == OPL2_EG_ATTACK) {
        /* attack approaches full volume exponentially */
        int32_t delta = (op->env * inc) >> 3;
        if (delta == 0)
            delta = 1;
        op->env -= delta;
        if (op->env <= 0) {
            op->env = 0;
            op->state = OPL2_EG_DECAY;
        }
    } else {
        op->env += inc;
        if (op->env > 0x1FF)
            op->env = 0x1FF;
        if (op->state == OPL2_EG_DECAY && op->env >= sustain_level(op->sl)) {
            op->env = sustain_level(op->sl);
            op->state = OPL2_EG_SUSTAIN;
        } else if (op->state == OPL2_EG_RELEASE && op->env >= 0x1FF) {
            op->state = OPL2_EG_OFF;
        }
    }
    return;

settle:
    /* no advance this sample, but still land cleanly on the sustain level */
    if (op->state == OPL2_EG_DECAY && op->env >= sustain_level(op->sl))
        op->state = OPL2_EG_SUSTAIN;
}

/****************************************************************
 * Sample generation
 ****************************************************************/

/* Key-scale-level base attenuation for a channel, 0.1875 dB units at 6 dB/oct. */
static int32_t ksl_base(const opl2_ch_t *ch)
{
    double oct = ch->block + log2((ch->fnum ? ch->fnum : 1) / 1024.0);
    if (oct < 0.0)
        oct = 0.0;
    return (int32_t)(oct * 6.0 / 0.1875);       /* 6 dB per octave */
}

/* One operator's output, given its phase index and any extra attenuation. */
static int32_t op_out(const opl2_op_t *op, uint32_t idx, int32_t extra)
{
    uint16_t base = wave_att[op->wave][idx & 0x3FF];
    if (base >= WAVE_SILENT)
        return 0;

    int32_t level = op->env + ((int32_t)op->tl << 2) + extra;
    if (level > 0x1FF)
        level = 0x1FF;

    int32_t att = base + (level << 3);          /* to the fine attenuation unit */
    int shift = (att >> 8) & 0x1F;
    int32_t mant = ((exp_tab[(~att) & 0xFF] + 1024) << 1) >> shift;
    return wave_neg[op->wave][idx & 0x3FF] ? -mant : mant;
}

void opl2_generate(opl2_t *o, int16_t *buf, int n)
{
    for (int s = 0; s < n; s++) {
        o->am_count++;
        o->vib_count++;

        /* tremolo: a ~3.7 Hz triangle, shallow 1.0 dB or deep 4.8 dB */
        uint32_t am_period = OPL2_RATE * 10 / 37;       /* ~13437 samples */
        uint32_t ap = o->am_count % am_period;
        uint32_t tri = ap < am_period / 2 ? ap : am_period - ap;
        int32_t am_full = o->am_depth ? 26 : 5;
        int32_t am = (int32_t)(tri * 2 * am_full / am_period);

        /* vibrato: a ~6.1 Hz eight-step pattern on the pitch */
        static const int vib_step[8] = { 0, 1, 2, 1, 0, -1, -2, -1 };
        uint32_t vib_period = OPL2_RATE * 10 / 61;      /* ~8150 samples */
        int vp = (int)((o->vib_count % vib_period) * 8 / vib_period) & 7;

        /*
         * Rhythm percussion, shared by channels 7 and 8 this sample. The
         * hi-hat and cymbal mix a few bits of two operators' phases, and the
         * hi-hat, snare, and cymbal also fold in one bit of a 23-bit noise
         * LFSR. These give the drums their metallic, noisy character.
         */
        int rhy = o->rhythm & 0x20;
        int rm_xor = 0, hh8 = 0, nbit = 0;
        if (rhy) {
            uint32_t hhp = o->op[ch_mod[7]].phase >> 10;    /* hi-hat operator */
            uint32_t tcp = o->op[ch_car[8]].phase >> 10;    /* cymbal operator */
            rm_xor = (((hhp >> 2) ^ (hhp >> 7)) |
                      ((hhp >> 3) ^ (tcp >> 5)) |
                      ((tcp >> 3) ^ (tcp >> 5))) & 1;
            hh8 = (hhp >> 8) & 1;
            nbit = o->noise & 1;
            uint32_t nfb = ((o->noise >> 14) ^ o->noise) & 1;
            o->noise = (o->noise >> 1) | (nfb << 22);       /* taps 14 and 0 */
        }

        int32_t mix = 0;
        for (int c = 0; c < OPL2_CHANNELS; c++) {
            opl2_ch_t *ch = &o->ch[c];
            opl2_op_t *m = &o->op[ch_mod[c]];
            opl2_op_t *r = &o->op[ch_car[c]];
            int ksn = key_scale_number(o, ch);
            int32_t kbase = ksl_base(ch);

            eg_step(m, ksn, o->am_count);
            eg_step(r, ksn, o->am_count);

            int32_t vib_m = m->vib ?
                (ch->fnum >> (o->vib_depth ? 7 : 8)) * vib_step[vp] : 0;
            int32_t vib_r = r->vib ?
                (ch->fnum >> (o->vib_depth ? 7 : 8)) * vib_step[vp] : 0;
            uint32_t m_inc = (((uint32_t)((ch->fnum + vib_m) & 0x3FF) << ch->block)
                * mult_x2[m->mult]) >> 1;
            uint32_t r_inc = (((uint32_t)((ch->fnum + vib_r) & 0x3FF) << ch->block)
                * mult_x2[r->mult]) >> 1;

            int32_t m_ksl = m->ksl ? (kbase >> (3 - m->ksl)) : 0;
            int32_t r_ksl = r->ksl ? (kbase >> (3 - r->ksl)) : 0;
            int32_t m_am = m->am ? am : 0;
            int32_t r_am = r->am ? am : 0;

            if (rhy && (c == 7 || c == 8)) {
                /* two independent percussion operators, no inter-op FM */
                int32_t mo = 0, ro = 0;
                if (m->state != OPL2_EG_OFF) {
                    uint32_t idx = c == 7 ?       /* hi-hat vs tom-tom */
                        (((uint32_t)rm_xor << 9) | ((rm_xor ^ nbit) ? 0xD0u : 0x34u)) :
                        (m->phase >> 10);
                    mo = op_out(m, idx, m_ksl + m_am);
                }
                if (r->state != OPL2_EG_OFF) {
                    uint32_t idx = c == 7 ?       /* snare vs top cymbal */
                        (((uint32_t)hh8 << 9) | ((uint32_t)(hh8 ^ nbit) << 8)) :
                        (((uint32_t)rm_xor << 9) | 0x80u);
                    ro = op_out(r, idx, r_ksl + r_am);
                }
                m->phase = (m->phase + m_inc) & 0xFFFFF;
                r->phase = (r->phase + r_inc) & 0xFFFFF;
                mix += mo + ro;
                continue;
            }

            if (m->state == OPL2_EG_OFF && r->state == OPL2_EG_OFF) {
                m->phase = (m->phase + m_inc) & 0xFFFFF;
                r->phase = (r->phase + r_inc) & 0xFFFFF;
                continue;
            }

            /* feedback for the modulator, from its own last two outputs */
            int32_t fb = ch->fb ? ((m->prev + m->out) >> (9 - ch->fb)) : 0;
            int32_t mo = op_out(m, (m->phase >> 10) + fb, m_ksl + m_am);
            m->prev = m->out;
            m->out = mo;

            int32_t sample;
            if (ch->cnt)                /* additive: both operators sound */
                sample = mo + op_out(r, r->phase >> 10, r_ksl + r_am);
            else                        /* FM: the modulator bends the phase */
                sample = op_out(r, (r->phase >> 10) + (mo >> 1), r_ksl + r_am);

            m->phase = (m->phase + m_inc) & 0xFFFFF;
            r->phase = (r->phase + r_inc) & 0xFFFFF;
            mix += sample;
        }

        mix <<= 1;              /* headroom: a few channels before the clamp */
        if (mix > 32767)
            mix = 32767;
        else if (mix < -32768)
            mix = -32768;
        buf[s] = (int16_t)mix;
    }
}
