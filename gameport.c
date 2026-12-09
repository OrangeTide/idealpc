/* gameport.c - analog joystick / game port at 201h */
#include "gameport.h"
#include "idealpc.h"

/*
 * Reading 201h returns, per bit:
 *   bit 0-3  axis one-shot outputs (A-X, A-Y, B-X, B-Y)
 *   bit 4-7  button lines, active low (0 = pressed)
 *
 * A write to 201h fires the one-shots. Each axis bit then stays high for
 *   t = 24.2 us + 0.011 us/ohm * R,  R = 0..100 kohm
 * so a centred stick (R = 50 kohm) holds for about 574 us. The resistance maps
 * from the axis position 0.0..1.0. Timing is measured in emulated CPU cycles,
 * which pass at the configured clock rate, so the durations are real time and a
 * game's runtime calibration lines up.
 *
 * With no joystick attached, the axis bits read low at once (an uncalibrated
 * poll loop terminates immediately) and the buttons read released, so detection
 * code sees an empty port rather than hanging.
 */

#define AXIS_BASE_US 24.2       /* one-shot floor at zero resistance */
#define AXIS_SPAN_US 1100.0     /* added span across the full 100 kohm sweep */

static int gameport_clock(idealpc_t *pc)
{
    return pc->turbo ? IDEALPC_CLOCK_HZ_TURBO : IDEALPC_CLOCK_HZ;
}

/* One-shot duration in CPU cycles for an axis at position pos (0..1). */
static uint64_t axis_cycles(idealpc_t *pc, double pos)
{
    if (pos < 0.0) pos = 0.0;
    if (pos > 1.0) pos = 1.0;
    double us = AXIS_BASE_US + AXIS_SPAN_US * pos;
    return (uint64_t)(us * gameport_clock(pc) / 1e6);
}

static uint8_t gameport_read(idealpc_t *pc, uint16_t port)
{
    (void)port;
    gameport_t *gp = &pc->gameport;

    if (!gp->connected)
        return 0xF0;            /* axes timed out, all buttons released */

    uint8_t v = 0;
    uint64_t elapsed = pc->cpu.cycles - gp->trigger;
    for (int i = 0; i < GAMEPORT_AXES; i++) {
        if (gp->present[i] && elapsed < axis_cycles(pc, gp->axis[i]))
            v |= (uint8_t)(1u << i);
    }
    for (int i = 0; i < GAMEPORT_BUTTONS; i++) {
        if (!gp->button[i])     /* active low: released lines read high */
            v |= (uint8_t)(1u << (4 + i));
    }
    return v;
}

static void gameport_write(idealpc_t *pc, uint16_t port, uint8_t val)
{
    (void)port;
    (void)val;                  /* any write fires the one-shots */
    pc->gameport.trigger = pc->cpu.cycles;
}

void gameport_init(gameport_t *gp, idealpc_t *pc, uint16_t base)
{
    gp->base = base;
    gp->pc = pc;
    gp->trigger = 0;
    gp->connected = false;
    for (int i = 0; i < GAMEPORT_AXES; i++) {
        gp->axis[i] = 0.5;
        gp->present[i] = false;
    }
    for (int i = 0; i < GAMEPORT_BUTTONS; i++)
        gp->button[i] = false;

    bus_register_io(&pc->bus, base, 1, gameport_read, gameport_write);
}
