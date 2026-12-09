/* opl2.h - Yamaha YM3812 (OPL2) FM synthesis core */
#ifndef OPL2_H
#define OPL2_H

#include <stdint.h>
#include <stdbool.h>

/*
 * A self-contained OPL2 (AdLib) sound chip: nine two-operator FM channels, the
 * four OPL2 waveforms, per-operator ADSR envelopes with key scaling, a global
 * tremolo/vibrato LFO, percussion mode, and the two detection timers. It owns
 * only its own state. The caller forwards the two AdLib I/O ports to it, ticks
 * its timers in step with emulated time, and pulls rendered samples.
 *
 * The signal path mirrors the hardware: a logarithmic sine lookup plus an
 * exponential table, with every attenuation (envelope, total level, key-scale
 * level, tremolo) summed in the log domain before the exp converts back to a
 * linear sample. This is behaviour copied from no particular implementation;
 * the tables are generated from the documented formulas at reset.
 */

#define OPL2_RATE     49716     /* YM3812 native sample rate, Hz */
#define OPL2_CHANNELS 9
#define OPL2_OPS      18        /* two operators per channel */

/* Envelope generator phase for one operator. */
enum opl2_eg {
    OPL2_EG_OFF,
    OPL2_EG_ATTACK,
    OPL2_EG_DECAY,
    OPL2_EG_SUSTAIN,
    OPL2_EG_RELEASE,
};

typedef struct opl2_op {
    /* parameters decoded from the register file */
    uint8_t  mult;      /* frequency multiple selector (0x20, low nibble) */
    uint8_t  ksr;       /* key-scale-rate: steepen the envelope with pitch */
    uint8_t  egt;       /* envelope type: 1 holds at sustain, 0 decays away */
    uint8_t  vib;       /* vibrato (pitch LFO) enable */
    uint8_t  am;        /* tremolo (amplitude LFO) enable */
    uint8_t  ksl;       /* key-scale level: attenuate with pitch (0x40, 2 bits) */
    uint8_t  tl;        /* total level, 0.75 dB steps (0x40, 6 bits) */
    uint8_t  ar;        /* attack rate (0x60 high nibble) */
    uint8_t  dr;        /* decay rate (0x60 low nibble) */
    uint8_t  sl;        /* sustain level (0x80 high nibble) */
    uint8_t  rr;        /* release rate (0x80 low nibble) */
    uint8_t  wave;      /* waveform select, 0..3 (0xE0) */

    /* live state */
    uint8_t  key;       /* keyed on (melodic key-on or a percussion trigger) */
    uint32_t phase;     /* 20-bit fractional phase accumulator */
    enum opl2_eg state; /* envelope phase */
    int32_t  env;       /* attenuation, 0.1875 dB units, 0 loud .. 511 silent */
    int32_t  out;       /* last sample, for modulation and feedback */
    int32_t  prev;      /* the sample before that (feedback averages the two) */
} opl2_op_t;

typedef struct opl2_ch {
    uint16_t fnum;      /* 10-bit F-number (pitch) */
    uint8_t  block;     /* 3-bit block/octave */
    uint8_t  keyon;     /* key-on gate from the last 0xB0 write */
    uint8_t  fb;        /* operator-1 feedback depth, 0..7 */
    uint8_t  cnt;       /* connection: 0 = FM (op0 modulates op1), 1 = additive */
} opl2_ch_t;

typedef struct opl2 {
    opl2_op_t op[OPL2_OPS];
    opl2_ch_t ch[OPL2_CHANNELS];
    uint8_t   reg[256];     /* raw register file, for read-back and decode */
    uint8_t   addr;         /* register address latched at the address port */

    /* detection timers */
    uint8_t   t1_reload;    /* timer 1 reload (80 us per count) */
    uint8_t   t2_reload;    /* timer 2 reload (320 us per count) */
    uint8_t   t1_run;       /* timer 1 running */
    uint8_t   t2_run;       /* timer 2 running */
    uint8_t   t1_mask;      /* timer 1 overflow does not raise the flag */
    uint8_t   t2_mask;      /* timer 2 overflow does not raise the flag */
    uint8_t   status;       /* status byte read at the base port */
    double    t1_count;     /* timer 1 counter, fractional counts */
    double    t2_count;     /* timer 2 counter, fractional counts */

    /* global LFO and percussion */
    uint32_t  am_count;     /* tremolo LFO phase */
    uint32_t  vib_count;    /* vibrato LFO phase */
    uint8_t   am_depth;     /* 0xBD bit 7: 1.0 dB vs 4.8 dB tremolo */
    uint8_t   vib_depth;    /* 0xBD bit 6: shallow vs deep vibrato */
    uint8_t   rhythm;       /* 0xBD rhythm enable and the five trigger bits */
    uint32_t  noise;        /* 23-bit LFSR for the hi-hat, snare, and cymbal */
    uint8_t   nts;          /* 0x08 bit 6: keyboard split note select */
} opl2_t;

/* Reset to power-on: registers cleared, envelopes silent, tables ready. */
void opl2_reset(opl2_t *o);

/* Latch the register address written to the address port (base + 0). */
void opl2_address(opl2_t *o, uint8_t addr);

/* Write val to the currently latched register (data port, base + 1). */
void opl2_write(opl2_t *o, uint8_t val);

/* Write val straight to register reg, bypassing the address latch. */
void opl2_write_reg(opl2_t *o, uint8_t reg, uint8_t val);

/* The status byte seen at the base port: bit 7 IRQ, bit 6 T1, bit 5 T2. */
uint8_t opl2_status(const opl2_t *o);

/* Advance the two timers by us microseconds, raising status flags on overflow. */
void opl2_tick_us(opl2_t *o, double us);

/* Render n mono samples at OPL2_RATE into buf (signed 16-bit). */
void opl2_generate(opl2_t *o, int16_t *buf, int n);

#endif /* OPL2_H */
