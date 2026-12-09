/* cmostest.c - unit checks for the RTC interrupt path (IRQ8) */

/*
 * The MC146818 raises IRQ8 from three sources: the periodic interrupt (register
 * A rate plus register B bit 6), the alarm (bit 5), and the update-ended
 * interrupt (bit 4). cmos_tick advances them from a CPU-cycle count. These
 * checks drive it directly against a mock PIC and confirm the periodic rate,
 * that the flag sets but the line stays low while the enable is off, that
 * reading register C clears the flags and lowers IRQ8, and that the alarm and
 * update-ended sources fire when enabled. The register handlers are captured
 * from the bus_register_io stub so register C can be read the way the INT 70h
 * handler would.
 */
#include "idealpc.h"
#include "cmos.h"

#include <stdio.h>

static int failures;

static void check(int cond, const char *msg)
{
    printf("%s: %s\n", cond ? "ok" : "FAIL", msg);
    if (!cond)
        failures++;
}

/* mock PIC: count IRQ8 edges and track the line level */
static int g_irq8_edges;
static int g_irq8_level;

void pic_raise(idealpc_t *pc, int irq)
{
    (void)pc;
    if (irq == 8) {
        g_irq8_edges++;
        g_irq8_level = 1;
    }
}
void pic_lower(idealpc_t *pc, int irq)
{
    (void)pc;
    if (irq == 8)
        g_irq8_level = 0;
}

static io_read_fn g_read;
static io_write_fn g_write;

void bus_register_io(bus_t *bus, uint16_t base, uint16_t count,
    io_read_fn read, io_write_fn write)
{
    (void)bus; (void)count;
    if (base == 0x70) {
        g_read = read;
        g_write = write;
    }
}

static idealpc_t pc;

/* select a register and write it through the port handlers */
static void rtc_write(uint8_t idx, uint8_t val)
{
    g_write(&pc, 0x70, idx);
    g_write(&pc, 0x71, val);
}

static uint8_t rtc_read(uint8_t idx)
{
    g_write(&pc, 0x70, idx);
    return g_read(&pc, 0x71);
}

/* run cmos_tick in 64-cycle steps for the given number of cycles */
static void run_cycles(uint64_t cycles)
{
    uint64_t base = pc.cpu.cycles;
    while (pc.cpu.cycles - base < cycles) {
        pc.cpu.cycles += 64;
        cmos_tick(&pc.cmos, &pc, pc.cpu.cycles);
    }
}

int main(void)
{
    cmos_init(&pc.cmos, &pc);
    pc.turbo = 0;                       /* 6 MHz: one emulated second = 6e6 */
    check(g_read && g_write, "cmos_init registers the port handlers");

    /* register A seeds rate 6 (1024 Hz); enable the periodic interrupt */
    rtc_write(0x0B, 0x42);              /* register B: 24-hour + PIE */
    g_irq8_edges = 0;
    run_cycles(6000000);                /* one emulated second */
    check(g_irq8_edges >= 1016 && g_irq8_edges <= 1032,
        "periodic interrupt fires ~1024 times per second at rate 6");
    check(g_irq8_level == 1, "IRQ8 is asserted while unacknowledged");

    /* reading register C returns the flags and lowers the line */
    uint8_t creg = rtc_read(0x0C);
    check((creg & 0x40) && (creg & 0x80),
        "register C shows the periodic flag and IRQF");
    check(g_irq8_level == 0, "reading register C lowers IRQ8");

    /* with the periodic enable off, the flag still sets but no IRQ fires */
    rtc_write(0x0B, 0x02);              /* clear PIE */
    (void)rtc_read(0x0C);               /* clear any pending flags */
    g_irq8_edges = 0;
    run_cycles(6000000);
    check(g_irq8_edges == 0, "no IRQ8 while the periodic enable is off");
    check(rtc_read(0x0C) & 0x40, "the periodic flag still sets with PIE off");

    /* a faster rate fires proportionally more often (rate 3 = 8192 Hz) */
    rtc_write(0x0A, 0x23);              /* divider 010, rate 3 */
    rtc_write(0x0B, 0x42);              /* PIE on */
    (void)rtc_read(0x0C);
    g_irq8_edges = 0;
    run_cycles(6000000);
    check(g_irq8_edges >= 8100 && g_irq8_edges <= 8280,
        "rate 3 fires ~8192 times per second");

    /* update-ended interrupt: once per emulated second when UIE is set */
    rtc_write(0x0A, 0x20);              /* rate 0: periodic off */
    rtc_write(0x0B, 0x12);              /* UIE on, PIE off */
    (void)rtc_read(0x0C);
    g_irq8_edges = 0;
    run_cycles(6000000 * 3);            /* three seconds */
    check(g_irq8_edges == 3, "update-ended interrupt fires once per second");
    check(rtc_read(0x0C) & 0x10, "the update-ended flag is set");

    /* alarm interrupt: a don't-care alarm matches every second */
    rtc_write(0x01, 0xFF);              /* seconds alarm: don't care */
    rtc_write(0x03, 0xFF);              /* minutes alarm: don't care */
    rtc_write(0x05, 0xFF);              /* hours alarm: don't care */
    rtc_write(0x0B, 0x22);              /* AIE on, others off */
    (void)rtc_read(0x0C);
    g_irq8_edges = 0;
    run_cycles(6000000);                /* one second: one match */
    check(g_irq8_edges == 1, "alarm interrupt fires on a match");
    check(rtc_read(0x0C) & 0x20, "the alarm flag is set");

    if (failures) {
        printf("\n%d check(s) FAILED\n", failures);
        return 1;
    }
    printf("\nall RTC interrupt checks passed\n");
    return 0;
}
