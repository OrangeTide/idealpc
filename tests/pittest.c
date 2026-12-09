/* pittest.c - unit checks for 8254 PIT counting, focused on reload of 0 */

/*
 * The interesting case is a reload value of 0. On the 8254 that means a full
 * 65536-count period (10000h), not an immediate terminal count: the counter
 * loads 0 and the first decrement wraps it to 0xFFFF, so it runs the whole
 * range before OUT changes. These checks drive one channel a tick at a time
 * and count how many ticks a mode-0 counter takes to reach terminal count.
 *
 * chipset.c is included directly so the per-channel tick (a file-static helper)
 * can be driven in isolation; the stubs below satisfy its external references.
 */
#include "idealpc.h"
#include "chipset.c"

#include <stdio.h>
#include <string.h>

static int failures;

static void check(int cond, const char *msg)
{
    printf("%s: %s\n", cond ? "ok" : "FAIL", msg);
    if (!cond)
        failures++;
}

/* external references pulled in with chipset.c */
uint8_t bus_read8(bus_t *bus, uint32_t addr) { (void)bus; (void)addr; return 0xFF; }
void bus_write8(bus_t *bus, uint32_t addr, uint8_t val) { (void)bus; (void)addr; (void)val; }
void bus_register_io(bus_t *bus, uint16_t base, uint16_t count,
    io_read_fn r, io_write_fn w) { (void)bus; (void)base; (void)count; (void)r; (void)w; }
void speaker_level_changed(speaker_t *spkr, uint64_t cycle) { (void)spkr; (void)cycle; }

/*
 * Load a mode-0 counter with reload and tick until OUT goes high (terminal
 * count). Returns the number of ticks that took, or 0 if it did not fire within
 * a full 16-bit period plus slack.
 */
static long mode0_ticks_to_tc_bcd(uint16_t reload, bool bcd)
{
    pit_channel_t ch;
    memset(&ch, 0, sizeof(ch));
    ch.gate = true;
    ch.out = true;              /* mode 0 drives OUT low on load, high at TC */
    ch.mode = 0;
    ch.bcd = bcd;
    ch.reload = reload;
    ch.reload_pending = true;

    for (long n = 1; n <= 70000; n++) {
        pit_tick_channel(&ch);
        if (ch.out)
            return n;
    }
    return 0;
}

static long mode0_ticks_to_tc(uint16_t reload)
{
    return mode0_ticks_to_tc_bcd(reload, false);
}

int main(void)
{
    /* a normal reload fires after exactly that many ticks */
    check(mode0_ticks_to_tc(4) == 4, "mode 0 reload 4 reaches TC in 4 ticks");
    check(mode0_ticks_to_tc(1) == 1, "mode 0 reload 1 reaches TC in 1 tick");
    check(mode0_ticks_to_tc(100) == 100, "mode 0 reload 100 reaches TC in 100 ticks");

    /* reload 0 means a full 65536-count period, not an immediate terminal count */
    check(mode0_ticks_to_tc(0) == 65536, "mode 0 reload 0 is a 65536-count period");

    /* OUT must stay low across the whole period: sample it partway through */
    {
        pit_channel_t ch;
        memset(&ch, 0, sizeof(ch));
        ch.gate = true;
        ch.out = true;
        ch.mode = 0;
        ch.reload = 0;
        ch.reload_pending = true;
        for (int i = 0; i < 1000; i++)
            pit_tick_channel(&ch);
        check(ch.out == false, "mode 0 reload 0 holds OUT low early in the period");
    }

    /* BCD decrement: borrow across packed decimal digits, wrap 0 -> 0x9999 */
    check(pit_dec(0x0010, true) == 0x0009, "BCD decrement borrows a digit");
    check(pit_dec(0x0100, true) == 0x0099, "BCD decrement borrows two digits");
    check(pit_dec(0x0000, true) == 0x9999, "BCD decrement wraps 0 to 9999");
    check(pit_dec(0x1234, true) == 0x1233, "BCD decrement of a plain value");

    /* BCD counting periods: a reload is a decimal digit count, and reload 0 is a
     * full 10000-count period (10000h), not 65536 */
    check(mode0_ticks_to_tc_bcd(0x0010, true) == 10,
        "BCD reload 0x0010 is 10 ticks");
    check(mode0_ticks_to_tc_bcd(0x0100, true) == 100,
        "BCD reload 0x0100 is 100 ticks");
    check(mode0_ticks_to_tc_bcd(0x0000, true) == 10000,
        "BCD reload 0 is a 10000-count period");

    /* power-on gates: channels 0 and 1 tied high, channel 2 (speaker) low */
    {
        idealpc_t pc;
        memset(&pc, 0, sizeof(pc));
        pit_init(&pc.pit, &pc);
        check(pc.pit.ch[0].gate && pc.pit.ch[1].gate,
            "channels 0 and 1 gate high at power-on");
        check(!pc.pit.ch[2].gate, "channel 2 gate is low at power-on");
    }

    /* read-back command: latch the status byte and, optionally, the count */
    {
        idealpc_t pc;
        memset(&pc, 0, sizeof(pc));
        pc.pit.ch[0].gate = true;

        /* program counter 0: rw LSB/MSB (3), mode 2, binary -> control 0x34 */
        pit_write(&pc, 0x43, 0x34);

        /* read back the status before a count is written: NULL COUNT (bit 6)
         * is set, OUT is high (mode 2), rw=11, mode=010, bcd=0 -> 0xF4 */
        pit_write(&pc, 0x43, 0xE2);     /* read-back: status only, counter 0 */
        check(pit_read(&pc, 0x40) == 0xF4, "read-back status shows NULL COUNT");

        /* write a count (4) and let it load, then NULL COUNT clears -> 0xB4 */
        pit_write(&pc, 0x40, 0x04);     /* LSB */
        pit_write(&pc, 0x40, 0x00);     /* MSB */
        pit_tick_channel(&pc.pit.ch[0]);/* loads the count element */
        pit_write(&pc, 0x43, 0xE2);
        check(pit_read(&pc, 0x40) == 0xB4, "read-back status clears NULL COUNT");

        /* latch status and count together: status reads out first, then the
         * latched count low byte then high byte */
        pit_write(&pc, 0x43, 0xC2);     /* read-back: status + count, counter 0 */
        uint8_t st = pit_read(&pc, 0x40);
        check((st & 0x40) == 0, "combined read-back returns status first");
        uint8_t lo = pit_read(&pc, 0x40);
        uint8_t hi = pit_read(&pc, 0x40);
        check(((hi << 8) | lo) == pc.pit.ch[0].count,
            "combined read-back then returns the latched count");
    }

    if (failures) {
        printf("\n%d check(s) FAILED\n", failures);
        return 1;
    }
    printf("\nall PIT counting checks passed\n");
    return 0;
}
