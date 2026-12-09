/* parallel.h - LPT parallel port (printer), with a host-file sink */
#ifndef PARALLEL_H
#define PARALLEL_H

#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>

struct idealpc;

#define LPT_COUNT 3             /* LPT1 (378h), LPT2 (278h), LPT3 (3BCh) */

typedef struct lpt {
    uint8_t data;           /* data latch (base+0) */
    uint8_t control;        /* control register (base+2) */

    uint16_t base_port;     /* LPT1 = 378h, LPT2 = 278h, LPT3 = 3BCh */
    int irq;                /* LPT1 = IRQ7, LPT2 = IRQ5 */
    bool dac_host;          /* the LPT the Covox/Disney DAC is wired to */

    /* Centronics handshake timing, in CPU cycles. A strobe makes the printer
     * busy for a short window, then pulses the acknowledge line; both are
     * computed lazily against the current cycle when the status port is read. */
    uint64_t busy_until;    /* BUSY asserted (nBusy reads 0) until this cycle */
    uint64_t ack_until;     /* nAck pulses low from busy_until to this cycle */

    FILE *sink;             /* host file that receives printed bytes, or NULL */
} lpt_t;

/* Register the port and wire its IRQ. The port is always present (a real
 * machine has the hardware whether or not a printer is attached); bytes are
 * simply discarded until a sink is attached. */
void lpt_init(lpt_t *lpt, struct idealpc *pc, uint16_t base_port, int irq);

/* Attach a host file to receive printed bytes. Returns 0 on success, -1 if the
 * file cannot be opened. */
int lpt_attach_sink(lpt_t *lpt, const char *path);

/* Close the sink file if one is open. Safe on a zeroed or unattached port. */
void lpt_close(lpt_t *lpt);

#endif /* PARALLEL_H */
