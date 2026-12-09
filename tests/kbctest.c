/* kbctest.c - unit checks for 8042 keyboard device commands */

/*
 * These drive the keyboard device through the registered 60h/64h handlers and
 * read its replies back from the output buffer. The focus is the two-byte
 * commands whose parameter must be consumed as data rather than decoded as a
 * new command (set-LEDs EDh, set-typematic F3h, set-scan-set F0h), plus the
 * echo (EEh) and resend (FEh) replies. The reset and identify replies are
 * checked too, since they share the path.
 */
#include "idealpc.h"
#include "i8042.h"

#include <stdio.h>

static int failures;

static void check(int cond, const char *msg)
{
    printf("%s: %s\n", cond ? "ok" : "FAIL", msg);
    if (!cond)
        failures++;
}

/* stubs: the controller links against the PIC and the bus */
void pic_raise_irq(pic_t *pic, int irq) { (void)pic; (void)irq; }
void pic_lower_irq(pic_t *pic, int irq) { (void)pic; (void)irq; }

static io_read_fn g_read;
static io_write_fn g_write;

void bus_register_io(bus_t *bus, uint16_t base, uint16_t count,
    io_read_fn read, io_write_fn write)
{
    (void)bus; (void)count;
    if (base == 0x60) {
        g_read = read;
        g_write = write;
    }
}

static idealpc_t pc;

static void kb(uint8_t val) { g_write(&pc, 0x60, val); }   /* to keyboard */
static uint8_t rd(void)     { return g_read(&pc, 0x60); }  /* read reply */
static int queue_empty(void) { return pc.kbc.qhead == pc.kbc.qtail; }

int main(void)
{
    i8042_init(&pc.kbc, &pc);
    check(g_read && g_write, "i8042_init registers the port handlers");

    /* set-LEDs: ACK the command, then ACK the LED byte and store it */
    kb(0xED);
    check(rd() == 0xFA, "set-LEDs is acknowledged");
    kb(0x02);
    check(rd() == 0xFA, "the LED parameter is acknowledged");
    check(pc.kbc.kbd_leds == 0x02, "the LED state is stored");

    /* the fix: a parameter that is itself a command byte (F2h, read-ID) is
     * consumed as the LED value, not decoded as a new command */
    kb(0xED);
    check(rd() == 0xFA, "set-LEDs acked again");
    kb(0xF2);
    check(rd() == 0xFA, "a command-like parameter is taken as data");
    check(pc.kbc.kbd_leds == (0xF2 & 0x07), "stored as the LED byte");
    check(queue_empty(), "no spurious identify reply was queued");

    /* set-typematic: ACK the command, then ACK and store the rate byte */
    kb(0xF3);
    check(rd() == 0xFA, "set-typematic is acknowledged");
    kb(0x2C);
    check(rd() == 0xFA, "the typematic parameter is acknowledged");
    check(pc.kbc.kbd_rate == 0x2C, "the typematic rate is stored");

    /* set-scan-set with 0 reports the current set (2 at reset) */
    kb(0xF0);
    check(rd() == 0xFA, "set-scan-set is acknowledged");
    kb(0x00);
    check(rd() == 0xFA, "the scan-set query is acknowledged");
    check(rd() == 2, "the current scan code set (2) is reported");

    /* echo replies EEh rather than ACK */
    kb(0xEE);
    check(rd() == 0xEE, "echo replies EEh");

    /* resend repeats the last transmitted byte (the echo) */
    kb(0xFE);
    check(rd() == 0xEE, "resend repeats the last byte sent");

    /* reset: ACK then the BAT self-test-passed byte */
    kb(0xFF);
    check(rd() == 0xFA && rd() == 0xAA, "reset returns ACK then BAT");

    /* identify: ACK then the two-byte ID */
    kb(0xF2);
    check(rd() == 0xFA && rd() == 0xAB && rd() == 0x83,
        "identify returns ACK then the keyboard ID");

    /* the command byte's system flag (bit 2) mirrors into the status SYS bit.
     * Write the command byte through 64h/60h, then read status at 64h. */
    g_write(&pc, 0x64, 0x60);               /* "write command byte" */
    g_write(&pc, 0x60, 0x04);               /* system flag set */
    check((g_read(&pc, 0x64) & 0x04) != 0, "command byte SYS sets status SYS");
    g_write(&pc, 0x64, 0x60);
    g_write(&pc, 0x60, 0x00);               /* system flag clear */
    check((g_read(&pc, 0x64) & 0x04) == 0, "clearing command byte SYS clears it");

    if (failures) {
        printf("\n%d check(s) FAILED\n", failures);
        return 1;
    }
    printf("\nall 8042 keyboard checks passed\n");
    return 0;
}
