/* gameport.h - analog joystick / game port at 201h */
#ifndef GAMEPORT_H
#define GAMEPORT_H

#include <stdint.h>
#include <stdbool.h>

struct idealpc;

#define GAMEPORT_AXES    4
#define GAMEPORT_BUTTONS 4

/*
 * The IBM game port is a quad one-shot (a 558 timer) read at port 201h. A write
 * to 201h triggers the one-shots; each then holds its bit high for a time
 * proportional to that axis potentiometer's resistance. Software polls 201h and
 * counts how long each bit stays set, which encodes the stick position. The top
 * four bits report the button lines, active low (0 = pressed).
 *
 * The host fills axis[] (0.0..1.0, 0.5 centred) and button[] each frame from a
 * real controller; connected says whether a joystick is attached. present[]
 * marks which of the four axes a mapped controller actually drives.
 */
typedef struct gameport {
    uint16_t base;              /* 201h */
    struct idealpc *pc;

    uint64_t trigger;           /* CPU cycle of the last 201h write */
    bool connected;             /* a joystick is attached */
    double axis[GAMEPORT_AXES]; /* position 0..1 (0.5 centre), host-updated */
    bool present[GAMEPORT_AXES];/* this axis is driven by the controller */
    bool button[GAMEPORT_BUTTONS]; /* true = pressed, host-updated */
} gameport_t;

/* Register the port at its base (201h). The port is always present; an absent
 * joystick simply reads as no deflection with the buttons released. */
void gameport_init(gameport_t *gp, struct idealpc *pc, uint16_t base);

#endif /* GAMEPORT_H */
