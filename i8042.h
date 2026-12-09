/* i8042.h - AT keyboard controller (8042), ports 60h and 64h
 *
 * The AT puts an 8042 microcontroller between the CPU and the keyboard. It
 * also owns the A20 gate and the CPU reset line through its output port. This
 * is the controller, not the keyboard device; scancodes are fed in from the
 * host side with i8042_key.
 */
#ifndef I8042_H
#define I8042_H

#include <stdint.h>
#include <stdbool.h>

struct idealpc;

/* status register (read at 64h) */
#define KBC_ST_OBF   0x01   /* output buffer full, data waiting at 60h */
#define KBC_ST_IBF   0x02   /* input buffer full, controller still reading */
#define KBC_ST_SYS   0x04   /* system flag, set after a passing self-test */
#define KBC_ST_CMD   0x08   /* last write was a command (64h) not data (60h) */
#define KBC_ST_INH   0x10   /* keyboard not inhibited (keylock sense, 1=open) */
#define KBC_ST_AUX   0x20   /* output buffer holds auxiliary (mouse) data */

#define KBC_QUEUE 32

typedef struct i8042 {
    uint8_t status;         /* 64h status register */
    uint8_t outbuf;         /* 60h output buffer */
    uint8_t cmd_byte;       /* controller command byte */
    uint8_t output_port;    /* P2: bit0 reset, bit1 A20 */
    uint8_t input_port;     /* P1: jumpers, display type, keyboard lock */
    int expect;             /* pending data byte meaning (see KBC_EXP_*) */

    uint8_t queue[KBC_QUEUE];   /* bytes waiting to reach the output buffer */
    bool queue_raw[KBC_QUEUE];  /* true: a device reply, never set-2 translated */
    int qhead, qtail;
    bool xlat_break;            /* saw an f0 break prefix; OR the next make with 80h */

    /* controller reply held until the first status read after a command */
    uint8_t pending;
    bool pending_sys;       /* reply also sets the system flag (self-test) */
    bool has_pending;

    /* keyboard device state (the keyboard, not the controller) */
    uint8_t kbd_cmd;        /* two-byte keyboard command awaiting its parameter */
    uint8_t kbd_leds;       /* LED state from set-LEDs (EDh) */
    uint8_t kbd_rate;       /* typematic rate and delay from set-typematic (F3h) */
    uint8_t kbd_scanset;    /* scan code set from set-scan-set (F0h); 2 at reset */
    uint8_t last_sent;      /* last byte the keyboard transmitted (FEh resend) */

    bool reset_requested;   /* pulse on the reset line, machine consumes it */
} i8042_t;

void i8042_init(i8042_t *k, struct idealpc *pc);
void i8042_reset(i8042_t *k, struct idealpc *pc);

/* Queue one AT scan-code-set-2 byte from the host keyboard, as the keyboard
 * sends it on the wire: a make code, an f0 break prefix, or an e0 extended
 * prefix. The controller translates set 2 to set 1 on the way to the CPU when
 * its command byte enables translation, and raises IRQ1 when it is allowed. A
 * multi-byte key (break, extended) is delivered one call per byte, in order. */
void i8042_key(i8042_t *k, struct idealpc *pc, uint8_t scancode);

#endif /* I8042_H */
