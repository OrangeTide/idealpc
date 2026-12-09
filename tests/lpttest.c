/* lpttest.c - unit checks for the LPT Centronics busy/acknowledge handshake */

/*
 * A strobe makes the printer busy for a short window, then pulses the
 * acknowledge line before going ready again, and raises the port IRQ when
 * enabled. nInit resets the handshake. These checks drive the port through its
 * registered I/O handlers and step the CPU cycle counter by hand to land inside
 * and past each window.
 */
#include "idealpc.h"
#include "parallel.h"

#include <stdio.h>
#include <string.h>

static int failures;

static void check(int cond, const char *msg)
{
    printf("%s: %s\n", cond ? "ok" : "FAIL", msg);
    if (!cond)
        failures++;
}

/* captured port handlers and the last IRQ the port raised */
static io_read_fn g_read;
static io_write_fn g_write;
static int g_last_irq;

void bus_register_io(bus_t *bus, uint16_t base, uint16_t count,
    io_read_fn read, io_write_fn write)
{
    (void)bus; (void)count;
    if (base == 0x378) {
        g_read = read;
        g_write = write;
    }
}

void pic_raise(idealpc_t *pc, int irq) { (void)pc; g_last_irq = irq; }
void pic_lower(idealpc_t *pc, int irq) { (void)pc; (void)irq; }

/* the DAC is absent in these checks, so the printer handshake governs */
bool lptdac_busy(const lptdac_t *d) { (void)d; return false; }
void lptdac_data_write(lptdac_t *d, uint64_t c, uint8_t v) { (void)d; (void)c; (void)v; }
void lptdac_strobe(lptdac_t *d, uint64_t c, uint8_t v) { (void)d; (void)c; (void)v; }

static idealpc_t pc;

static void wr(uint16_t off, uint8_t v) { g_write(&pc, 0x378 + off, v); }
static uint8_t rd(uint16_t off) { return g_read(&pc, 0x378 + off); }

int main(void)
{
    memset(&pc, 0, sizeof(pc));
    pc.lptdac.mode = LPTDAC_OFF;
    lpt_init(&pc.lpt[0], &pc, 0x378, 7);
    check(g_read && g_write, "lpt_init registers the port handlers");

    /* idle: a ready, online printer with paper */
    pc.cpu.cycles = 1000;
    check(rd(1) == 0xD8, "idle status is ready");

    /* write a data byte and pulse strobe: the printer goes busy */
    wr(0, 0x5A);
    check(rd(0) == 0x5A, "the data latch reads back");
    wr(2, 0x01);                        /* strobe rising from 0 */
    check(rd(1) == (0xD8 & ~0x80), "a strobe asserts busy");

    /* past the busy window, the acknowledge line pulses low */
    pc.cpu.cycles = 1000 + 32 + 4;      /* inside [busy_until, ack_until) */
    check(rd(1) == (0xD8 & ~0x40), "busy clears into an acknowledge pulse");

    /* past the acknowledge window, ready again */
    pc.cpu.cycles = 1000 + 32 + 8 + 1;
    check(rd(1) == 0xD8, "the port returns to ready");

    /* a strobe with the IRQ enabled raises the port's interrupt */
    g_last_irq = -1;
    wr(2, 0x00);                        /* drop strobe so the next write edges */
    wr(2, 0x11);                        /* strobe rising with IRQ enable (0x10) */
    check(g_last_irq == 7, "a strobe raises the port IRQ when enabled");

    /* nInit (bit 2, active low) resets the printer and drops a pending busy */
    pc.cpu.cycles = 2000;
    wr(2, 0x04);                        /* nInit high, strobe low */
    wr(2, 0x05);                        /* strobe rising, nInit still high */
    check(rd(1) == (0xD8 & ~0x80), "busy is asserted before the reset");
    wr(2, 0x00);                        /* nInit high -> low: reset */
    check(rd(1) == 0xD8, "nInit clears the pending handshake");

    if (failures) {
        printf("\n%d check(s) FAILED\n", failures);
        return 1;
    }
    printf("\nall LPT handshake checks passed\n");
    return 0;
}
