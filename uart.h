/* uart.h - 8250/16450 UART serial port (COM1/COM2) */
#ifndef UART_H
#define UART_H

#include <stdint.h>
#include <stdbool.h>

#include "uart_backend.h"

struct idealpc;
struct uart;

/*
 * The 8250/16450 the 5170 AT carries has a single receive holding register: the
 * CPU can hold exactly one unread byte, and a byte clocked in off the line while
 * the previous one is still unread is an overrun (the old byte is destroyed and
 * the overrun-error bit sets). That is modelled directly below (rbr plus the
 * data-ready bit). The ring here is not the guest-visible buffer; it is a host-
 * side staging queue that decouples the once-per-frame backend drain and the
 * mouse's multi-byte packets from the guest, which are then metered into the
 * holding register at the programmed baud rate by uart_tick. It is deliberately
 * larger than any one frame's intake so it does not bottleneck a fast line.
 */
#define UART_RX_STAGE 256

/* Called after the modem control register (MCR) changes, so an attached device
 * (a serial mouse) can react to the DTR/RTS lines. */
typedef void (*uart_mcr_hook_fn)(struct idealpc *pc, struct uart *uart);

typedef struct uart {
    /* registers */
    uint8_t rbr;            /* receiver buffer (read) */
    uint8_t thr;            /* transmitter holding (write) */
    uint8_t ier;            /* interrupt enable */
    uint8_t iir;            /* interrupt identification (read) */
    uint8_t fcr;            /* FIFO control (write) - 16550 */
    uint8_t lcr;            /* line control */
    uint8_t mcr;            /* modem control (DTR, RTS, OUT1, OUT2, LOOP) */
    uint8_t lsr;            /* line status */
    uint8_t msr;            /* modem status (CTS, DSR, etc.) */
    uint8_t scr;            /* scratch register */
    uint16_t divisor;       /* baud rate divisor */

    /* host-side receive staging queue (not the guest-visible buffer); bytes
     * wait here until uart_tick meters them into the single holding register
     * (rbr) at the line rate */
    uint8_t rx_stage[UART_RX_STAGE];
    int rx_head, rx_tail;
    uint64_t rx_next;       /* CPU cycle the next staged byte may clock in */

    bool thre_irq;          /* transmitter-empty interrupt pending */

    /* a byte the backend refused (sink full); held for uart_poll to retry so
     * the guest sees transmit back-pressure instead of a silently dropped byte */
    uint8_t tx_hold;
    bool tx_holding;

    /* attached device (a serial mouse), notified on MCR changes */
    void *device;
    uart_mcr_hook_fn mcr_hook;

    /* host backend (file, pipe, tty, ...); NULL means nothing is attached */
    uart_backend_t *backend;

    /* config */
    uint16_t base_port;     /* COM1 = 3F8h, COM2 = 2F8h */
    int irq;                /* COM1 = IRQ4, COM2 = IRQ3 */
} uart_t;

/* Register a UART at its base port and wire its IRQ. */
void uart_init(uart_t *uart, struct idealpc *pc, uint16_t base_port, int irq);

/* Inject a received byte into the UART (from an attached device). The byte is
 * queued in the host-side staging ring and clocked into the holding register by
 * uart_tick at the line rate, so a device that hands over several bytes at once
 * (the serial mouse) is metered out as the wire would carry them. */
void uart_receive(uart_t *uart, struct idealpc *pc, uint8_t data);

/*
 * Meter staged receive bytes into the single holding register at the programmed
 * baud rate, given the running CPU cycle count. Called from the machine loop on
 * the same cadence as the timers. A byte clocked in while the previous one is
 * still unread sets the overrun-error bit, as on the real 16450.
 */
void uart_tick(uart_t *uart, struct idealpc *pc, uint64_t cycles);

/* Attach a host backend (or NULL to detach). The UART does not own it. */
void uart_set_backend(uart_t *uart, uart_backend_t *backend);

/*
 * Service the backend once per frame: drain received bytes into the host-side
 * staging ring (uart_tick meters them out), retry a transmit the sink refused,
 * and sample the input status lines, raising the modem-status interrupt on a
 * change. Called once per frame from the machine loop; harmless when no backend
 * is attached.
 */
void uart_poll(uart_t *uart, struct idealpc *pc);

#endif /* UART_H */
