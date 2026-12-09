/* mouse.h - Microsoft serial mouse attached to a UART */
#ifndef MOUSE_H
#define MOUSE_H

#include <stdint.h>
#include <stdbool.h>

struct idealpc;
struct uart;

typedef struct mouse {
    struct uart *uart;      /* the COM port the mouse sits on */
    uint8_t last_mcr;       /* previous MCR, to catch the reset edge */
    int dx, dy;             /* accumulated motion not yet reported */
    bool lb, rb;            /* current button state */
    bool pending;           /* motion or button change to report */
    bool active;            /* driver has reset and identified the mouse */
} mouse_t;

/* Attach a serial mouse to a UART (COM1). Installs the UART's MCR hook. */
void mouse_init(mouse_t *m, struct idealpc *pc, struct uart *uart);

/* Host input: accumulate relative motion, and set the button state. */
void mouse_motion(struct idealpc *pc, mouse_t *m, int dx, int dy);
void mouse_buttons(struct idealpc *pc, mouse_t *m, bool left, bool right);

/* Send a pending movement/button packet. Call once per frame. */
void mouse_tick(struct idealpc *pc, mouse_t *m);

#endif /* MOUSE_H */
