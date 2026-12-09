/* uart.c - 8250/16450 UART serial port emulation */
#include "uart.h"
#include "idealpc.h"
#include <string.h>

/*
 * 8250 register map (relative to the base port):
 *   +0  RBR/THR (read/write), or DLL when DLAB=1
 *   +1  IER, or DLM when DLAB=1
 *   +2  IIR (read) / FCR (write, 16550 only)
 *   +3  LCR (line control)
 *   +4  MCR (modem control)
 *   +5  LSR (line status)
 *   +6  MSR (modem status)
 *   +7  SCR (scratch register)
 */

#define DLAB_BIT 0x80   /* LCR bit 7: divisor latch access */

/* LSR bits */
#define LSR_DR   0x01   /* data ready */
#define LSR_OE   0x02   /* overrun error */
#define LSR_THRE 0x20   /* transmitter holding register empty */
#define LSR_TEMT 0x40   /* transmitter empty */

/* IER bits */
#define IER_RDA  0x01   /* received data available */
#define IER_THRE 0x02   /* THR empty */
#define IER_RLSI 0x04   /* receiver line status */
#define IER_MSI  0x08   /* modem status */

/* IIR interrupt identification codes (low 4 bits) */
#define IIR_NONE 0x01   /* no interrupt pending */
#define IIR_MSI  0x00   /* modem status */
#define IIR_THRE 0x02   /* THR empty */
#define IIR_RDA  0x04   /* received data available */

/* MSR bits: delta (low nibble, latched until read) and line level (high) */
#define MSR_DCTS 0x01   /* CTS changed */
#define MSR_DDSR 0x02   /* DSR changed */
#define MSR_TERI 0x04   /* trailing edge of RI (1 -> 0) */
#define MSR_DDCD 0x08   /* DCD changed */
#define MSR_CTS  0x10   /* clear to send */
#define MSR_DSR  0x20   /* data set ready */
#define MSR_RI   0x40   /* ring indicator */
#define MSR_DCD  0x80   /* data carrier detect */

/* LCR bit 6: set-break (hold the TX line spacing) */
#define LCR_BREAK 0x40

/* MCR bits */
#define MCR_DTR  0x01
#define MCR_RTS  0x02
#define MCR_OUT1 0x04
#define MCR_OUT2 0x08   /* required for interrupts to reach the PC's PIC */
#define MCR_LOOP 0x10

/*
 * Recompute the pending interrupt and drive the PIC line. OUT2 gates whether a
 * UART interrupt reaches the PIC at all on a PC. The sources, in priority
 * order, are received data and then the transmitter-empty condition. The IIR
 * reports the highest-priority source so a driver can dispatch it.
 */
static void uart_update_irq(uart_t *uart, idealpc_t *pc)
{
    if (!(uart->mcr & MCR_OUT2)) {
        uart->iir = IIR_NONE;
        pic_lower(pc, uart->irq);
        return;
    }

    bool irq = false;
    uint8_t iir = IIR_NONE;

    if ((uart->ier & IER_RDA) && (uart->lsr & LSR_DR)) {
        iir = IIR_RDA;
        irq = true;
    } else if ((uart->ier & IER_THRE) && uart->thre_irq) {
        iir = IIR_THRE;
        irq = true;
    } else if ((uart->ier & IER_MSI) && (uart->msr & 0x0F)) {
        /* a latched modem-status delta bit, lowest priority */
        iir = IIR_MSI;
        irq = true;
    }

    uart->iir = iir;

    if (irq)
        pic_raise(pc, uart->irq);
    else
        pic_lower(pc, uart->irq);
}

/*
 * Fold a fresh set of input line levels (a mask of UART_IN_*) into the MSR.
 * Any line that changed sets its delta bit, which latches until the MSR is
 * read; the trailing-edge-of-RI delta is set only when RI falls. A change with
 * the modem-status interrupt enabled raises the IRQ.
 */
static void uart_apply_status(uart_t *uart, idealpc_t *pc, uint8_t in)
{
    uint8_t lines = 0;
    if (in & UART_IN_CTS) lines |= MSR_CTS;
    if (in & UART_IN_DSR) lines |= MSR_DSR;
    if (in & UART_IN_RI)  lines |= MSR_RI;
    if (in & UART_IN_DCD) lines |= MSR_DCD;

    uint8_t old = uart->msr & 0xF0;
    uint8_t changed = lines ^ old;
    if (!changed)
        return;

    uint8_t delta = 0;
    if (changed & MSR_CTS) delta |= MSR_DCTS;
    if (changed & MSR_DSR) delta |= MSR_DDSR;
    if (changed & MSR_DCD) delta |= MSR_DDCD;
    if ((old & MSR_RI) && !(lines & MSR_RI)) delta |= MSR_TERI;

    uart->msr = lines | (uart->msr & 0x0F) | delta;
    uart_update_irq(uart, pc);
}

/* Drive the output control lines (DTR, RTS, and the LCR break) to the backend. */
static void uart_push_control(uart_t *uart)
{
    if (!uart->backend || !uart->backend->set_control)
        return;
    uint8_t out = 0;
    if (uart->mcr & MCR_DTR)   out |= UART_OUT_DTR;
    if (uart->mcr & MCR_RTS)   out |= UART_OUT_RTS;
    if (uart->lcr & LCR_BREAK) out |= UART_OUT_BREAK;
    uart->backend->set_control(uart->backend, out);
}

/* Hand the programmed baud and frame format to the backend. */
static void uart_push_format(uart_t *uart)
{
    if (!uart->backend || !uart->backend->set_format)
        return;
    uint32_t baud = uart->divisor ? 115200u / uart->divisor : 115200u;
    int bits = 5 + (uart->lcr & 0x03);
    int stop = (uart->lcr & 0x04) ? 2 : 1;
    int parity = 0;                 /* 0 none, 1 odd, 2 even */
    if (uart->lcr & 0x08)
        parity = (uart->lcr & 0x10) ? 2 : 1;
    uart->backend->set_format(uart->backend, baud, bits, parity, stop);
}

static uart_t *uart_for_port(idealpc_t *pc, uint16_t port)
{
    for (int i = 0; i < 2; i++) {
        uart_t *u = &pc->com[i];
        if (port >= u->base_port && port < u->base_port + 8)
            return u;
    }
    return &pc->com[0];
}

static uint8_t uart_read(idealpc_t *pc, uint16_t port)
{
    uart_t *uart = uart_for_port(pc, port);
    int reg = port - uart->base_port;

    switch (reg) {
    case 0:                     /* RBR or DLL */
        if (uart->lcr & DLAB_BIT)
            return uart->divisor & 0xFF;
        /* the single holding register empties on read: data-ready clears and
         * the next staged byte is not visible until uart_tick clocks it in */
        uart->lsr &= ~LSR_DR;
        uart_update_irq(uart, pc);
        return uart->rbr;

    case 1:                     /* IER or DLM */
        if (uart->lcr & DLAB_BIT)
            return (uart->divisor >> 8) & 0xFF;
        return uart->ier;

    case 2: {                   /* IIR */
        uint8_t val = uart->iir;
        /* reading the IIR acknowledges a THR-empty interrupt */
        if ((val & 0x0F) == IIR_THRE) {
            uart->thre_irq = false;
            uart_update_irq(uart, pc);
        }
        return val;
    }

    case 3: return uart->lcr;
    case 4: return uart->mcr;

    case 5: {                   /* LSR */
        uint8_t val = uart->lsr;
        /* error bits clear on read */
        uart->lsr &= (LSR_DR | LSR_THRE | LSR_TEMT);
        return val;
    }

    case 6: {                   /* MSR */
        uint8_t val = uart->msr;
        if (uart->mcr & MCR_LOOP) {
            /* in loopback the modem outputs feed the modem inputs */
            val = 0;
            if (uart->mcr & MCR_RTS) val |= 0x10;   /* -> CTS */
            if (uart->mcr & MCR_DTR) val |= 0x20;   /* -> DSR */
            if (uart->mcr & MCR_OUT1) val |= 0x40;  /* -> RI */
            if (uart->mcr & MCR_OUT2) val |= 0x80;  /* -> DCD */
        }
        uart->msr &= 0xF0;      /* delta bits clear on read */
        uart_update_irq(uart, pc);  /* clearing the deltas drops any MSI */
        return val;
    }

    case 7: return uart->scr;
    }
    return 0xFF;
}

static void uart_write(idealpc_t *pc, uint16_t port, uint8_t val)
{
    uart_t *uart = uart_for_port(pc, port);
    int reg = port - uart->base_port;

    switch (reg) {
    case 0:                     /* THR or DLL */
        if (uart->lcr & DLAB_BIT) {
            uart->divisor = (uart->divisor & 0xFF00) | val;
            uart_push_format(uart);
            break;
        }
        uart->thr = val;
        /*
         * A real UART shifts the byte out over time; we complete it at once,
         * so the transmitter is immediately empty again and the THR-empty
         * interrupt fires. In loopback the byte loops straight back to the
         * receiver. If a backend refuses the byte (sink full), hold it and
         * leave the transmitter marked busy so the guest sees back-pressure;
         * uart_poll retries it when the sink drains.
         */
        {
            bool accepted = true;
            if (uart->mcr & MCR_LOOP)
                uart_receive(uart, pc, val);     /* loopback: byte feeds RX */
            else if (uart->backend && uart->backend->tx)
                accepted = uart->backend->tx(uart->backend, val);

            if (accepted) {
                uart->lsr |= LSR_THRE | LSR_TEMT;
                uart->thre_irq = true;
                uart->tx_holding = false;
            } else {
                uart->lsr &= ~(LSR_THRE | LSR_TEMT);
                uart->thre_irq = false;
                uart->tx_hold = val;
                uart->tx_holding = true;
            }
        }
        uart_update_irq(uart, pc);
        break;

    case 1:                     /* IER or DLM */
        if (uart->lcr & DLAB_BIT) {
            uart->divisor = (uart->divisor & 0x00FF) | ((uint16_t)val << 8);
            uart_push_format(uart);
        } else {
            uart->ier = val & 0x0F;
            /* enabling the THR-empty interrupt while the THR is empty asserts
             * it at once, as the 8250 does */
            if ((uart->ier & IER_THRE) && (uart->lsr & LSR_THRE))
                uart->thre_irq = true;
        }
        uart_update_irq(uart, pc);
        break;

    case 2:                     /* FCR (16550) - absorb */
        uart->fcr = val;
        break;

    case 3:                     /* LCR: format bits, DLAB, and set-break */
        uart->lcr = val;
        uart_push_format(uart);
        uart_push_control(uart);    /* the break bit lives here */
        break;

    case 4: {                   /* MCR */
        uint8_t old = uart->mcr;
        uart->mcr = val & 0x1F;
        if (uart->mcr != old) {
            if (uart->mcr_hook)
                uart->mcr_hook(pc, uart);
            uart_push_control(uart);
            /* sample the backend at once so handshake-driven software sees the
             * response without waiting for the next poll */
            if (!(uart->mcr & MCR_LOOP) && uart->backend &&
                uart->backend->poll_status)
                uart_apply_status(uart, pc,
                    uart->backend->poll_status(uart->backend));
        }
        uart_update_irq(uart, pc);
        break;
    }

    case 7: uart->scr = val; break;
    }
}

void uart_init(uart_t *uart, idealpc_t *pc, uint16_t base_port, int irq)
{
    memset(uart, 0, sizeof(*uart));
    uart->base_port = base_port;
    uart->irq = irq;
    uart->lsr = LSR_THRE | LSR_TEMT;    /* transmitter ready */
    uart->msr = 0x30;                   /* CTS + DSR asserted */
    uart->iir = IIR_NONE;
    uart->divisor = 12;                 /* 9600 baud default */

    bus_register_io(&pc->bus, base_port, 8, uart_read, uart_write);
}

void uart_receive(uart_t *uart, idealpc_t *pc, uint8_t data)
{
    (void)pc;
    /*
     * Queue the byte in the host-side staging ring. This is not the guest's
     * overrun: a real line overrun happens when a byte clocks into the holding
     * register before the previous one is read, which uart_tick models. Here we
     * only guard the host buffer; if it is full the host source is delivering
     * faster than the emulated line can carry, so drop and leave back-pressure
     * to the kernel socket/pipe buffer.
     */
    int next = (uart->rx_tail + 1) % UART_RX_STAGE;
    if (next == uart->rx_head)
        return;                         /* staging full: hold off the source */
    uart->rx_stage[uart->rx_tail] = data;
    uart->rx_tail = next;
}

/* Character time in CPU cycles for the current baud and frame format: one start
 * bit, the programmed data bits, an optional parity bit, and the stop bit(s). */
static uint64_t uart_char_cycles(const uart_t *uart)
{
    uint32_t baud = uart->divisor ? 115200u / uart->divisor : 115200u;
    if (baud == 0)
        baud = 115200u;
    int data = 5 + (uart->lcr & 0x03);
    int stop = (uart->lcr & 0x04) ? 2 : 1;
    int parity = (uart->lcr & 0x08) ? 1 : 0;
    int bits = 1 + data + parity + stop;
    /* Pace against the AT's period clock; turbo is a speed hack where exact
     * wall-clock baud does not matter. */
    uint64_t per = (uint64_t)IDEALPC_CLOCK_HZ * (uint64_t)bits / baud;
    return per ? per : 1;
}

/* Clock one staged byte into the single holding register. If a byte is already
 * waiting unread (data-ready set) it is an overrun: the old byte is lost and the
 * overrun-error bit sets, exactly as the 16450 does. */
static bool uart_clock_in(uart_t *uart, idealpc_t *pc)
{
    if (uart->rx_head == uart->rx_tail)
        return false;                   /* nothing staged */
    uint8_t data = uart->rx_stage[uart->rx_head];
    uart->rx_head = (uart->rx_head + 1) % UART_RX_STAGE;
    if (uart->lsr & LSR_DR)
        uart->lsr |= LSR_OE;            /* previous byte unread: overrun */
    uart->rbr = data;
    uart->lsr |= LSR_DR;
    uart_update_irq(uart, pc);
    return true;
}

void uart_tick(uart_t *uart, idealpc_t *pc, uint64_t cycles)
{
    if (uart->rx_head == uart->rx_tail) {
        /* idle: keep the schedule at now so a byte that arrives next delivers
         * promptly instead of in a banked-up burst */
        uart->rx_next = cycles;
        return;
    }
    if (uart->rx_next == 0 || uart->rx_next > cycles + uart_char_cycles(uart))
        uart->rx_next = cycles;         /* first use, or clock skew after reset */

    while (cycles >= uart->rx_next) {
        if (!uart_clock_in(uart, pc)) {
            uart->rx_next = cycles;
            break;
        }
        uart->rx_next += uart_char_cycles(uart);
    }
}

void uart_set_backend(uart_t *uart, uart_backend_t *backend)
{
    uart->backend = backend;
    if (!backend)
        return;
    /* push the current output lines and format down to the backend */
    uart_push_control(uart);
    uart_push_format(uart);
    /* seed the MSR input levels without a delta or an interrupt (there is no
     * PIC context here; the first uart_poll raises any change) */
    if (backend->poll_status) {
        uint8_t in = backend->poll_status(backend);
        uint8_t lines = 0;
        if (in & UART_IN_CTS) lines |= MSR_CTS;
        if (in & UART_IN_DSR) lines |= MSR_DSR;
        if (in & UART_IN_RI)  lines |= MSR_RI;
        if (in & UART_IN_DCD) lines |= MSR_DCD;
        uart->msr = lines;
    }
}

void uart_poll(uart_t *uart, idealpc_t *pc)
{
    uart_backend_t *b = uart->backend;
    if (!b)
        return;

    /* retry a byte the backend refused earlier, clearing transmit
     * back-pressure once the sink has room again */
    if (uart->tx_holding && b->tx && b->tx(b, uart->tx_hold)) {
        uart->tx_holding = false;
        uart->lsr |= LSR_THRE | LSR_TEMT;
        uart->thre_irq = true;
        uart_update_irq(uart, pc);
    }

    /* drain received bytes into the staging ring while it has room; uart_tick
     * meters them into the holding register at the line rate */
    if (b->rx) {
        uint8_t byte;
        for (;;) {
            int next = (uart->rx_tail + 1) % UART_RX_STAGE;
            if (next == uart->rx_head)
                break;                  /* staging full */
            if (!b->rx(b, &byte))
                break;                  /* nothing waiting */
            uart_receive(uart, pc, byte);
        }
    }

    /* sample the input lines (in loopback they come from the MCR instead) */
    if (!(uart->mcr & MCR_LOOP) && b->poll_status)
        uart_apply_status(uart, pc, b->poll_status(b));
}
