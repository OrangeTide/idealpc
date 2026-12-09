/* opl2test.c - unit checks for the OPL2 FM core */

/*
 * No public per-sample reference corpus exists for the YM3812, so this checks
 * the core against first principles instead: a programmed note comes out at the
 * programmed frequency, raising the total level by 6 dB halves the amplitude,
 * a slow attack ramps rather than jumps, and the detection timers set the
 * status flags on the AdLib presence sequence.
 */
#include "opl2.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

static int failures;

static void check(int cond, const char *msg)
{
    printf("%s: %s\n", cond ? "ok" : "FAIL", msg);
    if (!cond)
        failures++;
}

/* Program channel 0 as a single sounding sine (additive, modulator muted). */
static void setup_tone(opl2_t *o, int fnum, int block, int car_tl, int car_ar)
{
    /* modulator at slot 0x00: multiple 1, attack 0 so it never leaves silence */
    opl2_write_reg(o, 0x20, 0x01);
    opl2_write_reg(o, 0x40, 0x3F);      /* total level max (silent) */
    opl2_write_reg(o, 0x60, 0x00);      /* attack 0, decay 0 */
    opl2_write_reg(o, 0x80, 0x00);
    opl2_write_reg(o, 0xE0, 0x00);      /* sine */

    /* carrier at slot 0x03: sustaining (EG-type 1) so the tone holds */
    opl2_write_reg(o, 0x23, 0x21);
    opl2_write_reg(o, 0x43, (uint8_t)(car_tl & 0x3F));
    opl2_write_reg(o, 0x63, (uint8_t)((car_ar << 4) & 0xF0));
    opl2_write_reg(o, 0x83, 0x0F);      /* sustain full, release fast */
    opl2_write_reg(o, 0xE3, 0x00);

    opl2_write_reg(o, 0xC0, 0x01);      /* additive, no feedback */
    opl2_write_reg(o, 0xA0, (uint8_t)(fnum & 0xFF));
    opl2_write_reg(o, 0xB0, (uint8_t)(0x20 | (block << 2) | ((fnum >> 8) & 3)));
}

static double rms(const int16_t *b, int n)
{
    double acc = 0.0;
    for (int i = 0; i < n; i++)
        acc += (double)b[i] * b[i];
    return sqrt(acc / n);
}

static int peak(const int16_t *b, int n)
{
    int p = 0;
    for (int i = 0; i < n; i++) {
        int a = b[i] < 0 ? -b[i] : b[i];
        if (a > p)
            p = a;
    }
    return p;
}

static int crossings(const int16_t *b, int n)
{
    int c = 0;
    for (int i = 1; i < n; i++)
        if (b[i - 1] <= 0 && b[i] > 0)
            c++;
    return c;
}

/* Program one percussion operator to a loud, sustaining patch. */
static void setup_drum_op(opl2_t *o, int slot)
{
    opl2_write_reg(o, 0x20 + slot, 0x21);       /* sustaining, multiple 1 */
    opl2_write_reg(o, 0x40 + slot, 0x00);       /* loud */
    opl2_write_reg(o, 0x60 + slot, 0xF0);       /* instant attack, no decay */
    opl2_write_reg(o, 0x80 + slot, 0x00);       /* hold at full */
    opl2_write_reg(o, 0xE0 + slot, 0x00);       /* sine */
}

/* Program channels 6-8 for percussion and give each a pitch. */
static void setup_rhythm(opl2_t *o)
{
    static const int slot[6] = { 0x10, 0x11, 0x12, 0x13, 0x14, 0x15 };
    for (int i = 0; i < 6; i++)
        setup_drum_op(o, slot[i]);
    for (int c = 6; c <= 8; c++) {
        opl2_write_reg(o, 0xC0 + c, 0x01);      /* additive bass drum */
        opl2_write_reg(o, 0xA0 + c, 0x00);
        opl2_write_reg(o, 0xB0 + c, (uint8_t)(0x10 | 2)); /* block 4, fnum 512 */
    }
}

int main(void)
{
    static int16_t buf[OPL2_RATE];      /* one second */
    opl2_t o;

    /* 1. frequency: A440 is fnum 580 at block 4 */
    opl2_reset(&o);
    setup_tone(&o, 580, 4, 0, 15);
    opl2_generate(&o, buf, OPL2_RATE);

    int first = -1, last = -1, ncross = 0;
    for (int i = 1; i < OPL2_RATE; i++) {
        if (buf[i - 1] <= 0 && buf[i] > 0) {
            if (first < 0)
                first = i;
            last = i;
            ncross++;
        }
    }
    double hz = first >= 0 && last > first ?
        (double)(ncross - 1) * OPL2_RATE / (last - first) : 0.0;
    printf("measured %.2f Hz (want ~440)\n", hz);
    check(fabs(hz - 440.0) < 4.0, "A440 within 1 percent");

    /* 2. a 6 dB total-level step halves the amplitude */
    double loud = rms(buf + OPL2_RATE / 2, OPL2_RATE / 2);
    opl2_reset(&o);
    setup_tone(&o, 580, 4, 8, 15);      /* +8 TL steps = 6.0 dB */
    opl2_generate(&o, buf, OPL2_RATE);
    double quiet = rms(buf + OPL2_RATE / 2, OPL2_RATE / 2);
    double ratio = loud > 0 ? quiet / loud : 0.0;
    printf("6 dB amplitude ratio %.3f (want ~0.5)\n", ratio);
    check(ratio > 0.45 && ratio < 0.56, "6 dB attenuation halves amplitude");

    /* 3. a slow attack ramps up rather than jumping to full */
    opl2_reset(&o);
    setup_tone(&o, 580, 4, 0, 3);       /* slow attack */
    opl2_generate(&o, buf, OPL2_RATE);
    int early = peak(buf, OPL2_RATE / 20);              /* first 50 ms */
    int late = peak(buf + OPL2_RATE - OPL2_RATE / 20, OPL2_RATE / 20);
    printf("attack peaks early %d late %d\n", early, late);
    check(early < late / 2, "slow attack ramps up");

    /* 4. AdLib detection: timer 1 overflow raises the status flags */
    opl2_reset(&o);
    opl2_write_reg(&o, 0x04, 0x60);     /* mask both timers */
    opl2_write_reg(&o, 0x04, 0x80);     /* reset IRQ / flags */
    uint8_t st1 = opl2_status(&o);
    opl2_write_reg(&o, 0x02, 0xFF);     /* timer 1 reload: overflow in 80 us */
    opl2_write_reg(&o, 0x04, 0x21);     /* unmask and start timer 1 */
    opl2_tick_us(&o, 100.0);
    uint8_t st2 = opl2_status(&o);
    printf("detect status before %02X after %02X (want 00 then C0)\n", st1, st2);
    check(st1 == 0x00, "status clear before timer");
    check((st2 & 0xE0) == 0xC0, "timer 1 overflow sets IRQ and T1 flags");

    /* 5. rhythm mode: all five drums produce audible sound */
    opl2_reset(&o);
    setup_rhythm(&o);
    opl2_write_reg(&o, 0xBD, 0x3F);     /* rhythm on, all five triggers */
    opl2_generate(&o, buf, OPL2_RATE / 10);
    double drum_rms = rms(buf, OPL2_RATE / 10);
    printf("rhythm RMS %.0f\n", drum_rms);
    check(drum_rms > 1000.0, "percussion is audible");

    /* 6. the noise-driven hi-hat is far noisier than the tonal bass drum */
    opl2_reset(&o);
    setup_rhythm(&o);
    opl2_write_reg(&o, 0xBD, 0x30);     /* rhythm on, bass drum only */
    opl2_generate(&o, buf, OPL2_RATE / 10);
    int bd_cross = crossings(buf, OPL2_RATE / 10);
    opl2_reset(&o);
    setup_rhythm(&o);
    opl2_write_reg(&o, 0xBD, 0x21);     /* rhythm on, hi-hat only */
    opl2_generate(&o, buf, OPL2_RATE / 10);
    int hh_cross = crossings(buf, OPL2_RATE / 10);
    printf("bass-drum crossings %d, hi-hat crossings %d\n", bd_cross, hh_cross);
    check(bd_cross > 0 && hh_cross > bd_cross * 5, "hi-hat is noisy, bass drum tonal");

    printf("%s\n", failures ? "FAILURES" : "all passed");
    return failures ? 1 : 0;
}
