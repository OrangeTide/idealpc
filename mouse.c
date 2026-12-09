/* mouse.c - Microsoft serial mouse protocol over a UART */
#include "mouse.h"
#include "uart.h"
#include "idealpc.h"
#include <string.h>

#define MCR_DTR 0x01
#define MCR_RTS 0x02

/*
 * The Microsoft mouse reports in three-byte packets at 1200 baud, 7N1:
 *   byte 0: 0 1 LB RB Y7 Y6 X7 X6   (bit 6 is the sync/lead bit)
 *   byte 1: 0 0 X5 X4 X3 X2 X1 X0
 *   byte 2: 0 0 Y5 Y4 Y3 Y2 Y1 Y0
 * X and Y are signed 8-bit deltas, positive X right and positive Y down. A
 * delta larger than one packet can carry is clamped and the remainder is sent
 * in following packets.
 */
static void mouse_send_packet(idealpc_t *pc, mouse_t *m)
{
    int dx = m->dx, dy = m->dy;
    if (dx < -128) dx = -128; else if (dx > 127) dx = 127;
    if (dy < -128) dy = -128; else if (dy > 127) dy = 127;
    m->dx -= dx;
    m->dy -= dy;

    uint8_t x = (uint8_t)(int8_t)dx;
    uint8_t y = (uint8_t)(int8_t)dy;
    uint8_t b0 = 0x40 | (m->lb ? 0x20 : 0) | (m->rb ? 0x10 : 0)
               | (((y >> 6) & 3) << 2) | ((x >> 6) & 3);

    uart_receive(m->uart, pc, b0);
    uart_receive(m->uart, pc, x & 0x3F);
    uart_receive(m->uart, pc, y & 0x3F);
}

/*
 * The driver resets the mouse by asserting the DTR and RTS lines, which on a
 * real mouse powers it. On that rising edge a Microsoft mouse replies with the
 * identifier byte 'M' so the driver knows what is attached.
 */
static void mouse_mcr_hook(idealpc_t *pc, uart_t *uart)
{
    mouse_t *m = uart->device;
    uint8_t mcr = uart->mcr;

    bool was_on = (m->last_mcr & MCR_RTS) && (m->last_mcr & MCR_DTR);
    bool now_on = (mcr & MCR_RTS) && (mcr & MCR_DTR);
    m->last_mcr = mcr;

    if (now_on && !was_on) {
        m->dx = m->dy = 0;
        m->pending = false;
        m->active = true;
        uart_receive(uart, pc, 'M');
    }
}

void mouse_init(mouse_t *m, idealpc_t *pc, uart_t *uart)
{
    (void)pc;
    memset(m, 0, sizeof(*m));
    m->uart = uart;
    uart->device = m;
    uart->mcr_hook = mouse_mcr_hook;
}

void mouse_motion(idealpc_t *pc, mouse_t *m, int dx, int dy)
{
    (void)pc;
    if (dx == 0 && dy == 0)
        return;
    m->dx += dx;
    m->dy += dy;
    m->pending = true;
}

void mouse_buttons(idealpc_t *pc, mouse_t *m, bool left, bool right)
{
    (void)pc;
    if (left == m->lb && right == m->rb)
        return;
    m->lb = left;
    m->rb = right;
    m->pending = true;
}

void mouse_tick(idealpc_t *pc, mouse_t *m)
{
    if (!m->active || !m->pending)
        return;
    mouse_send_packet(pc, m);
    /* a large move spans several packets; keep reporting until it is drained */
    m->pending = (m->dx != 0 || m->dy != 0);
}
