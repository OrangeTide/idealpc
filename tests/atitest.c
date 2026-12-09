/* atitest.c - unit checks for the ATI EGA Wonder 800 extension registers */

/*
 * The extension layer is an indexed register file reached through ports 1CEh
 * (index) and 1CFh (data). These checks drive it the way the card BIOS and the
 * configuration utilities do: select an index, write and read back the data,
 * confirm that indices outside the modeled B0h-BFh range drop writes and float
 * high on a read, and that the emulation-control helpers decode B4h.
 */
#include "atiega.h"

#include <stdio.h>

static int failures;

static void check(int cond, const char *msg)
{
    printf("%s: %s\n", cond ? "ok" : "FAIL", msg);
    if (!cond)
        failures++;
}

/* Write val to extension register idx through the index/data ports. */
static void ext_write(atiega_t *a, uint8_t idx, uint8_t val)
{
    atiega_io_write(a, ATI_PORT_EXT_INDEX, idx);
    atiega_io_write(a, ATI_PORT_EXT_DATA, val);
}

/* Read extension register idx through the ports. */
static uint8_t ext_read(atiega_t *a, uint8_t idx)
{
    atiega_io_write(a, ATI_PORT_EXT_INDEX, idx);
    return atiega_io_read(a, ATI_PORT_EXT_DATA);
}

int main(void)
{
    atiega_t a;
    atiega_reset(&a);

    check(atiega_owns_port(ATI_PORT_EXT_INDEX) &&
          atiega_owns_port(ATI_PORT_EXT_DATA) &&
          atiega_owns_port(ATI_PORT_MONITOR),
        "the layer owns 1CEh, 1CFh, and the 3CDh monitor sense");
    check(!atiega_owns_port(0x3C0) && !atiega_owns_port(0x1CD),
        "the layer owns no other port");

    /* the monitor-type sense at 3CDh: EGA color after reset, settable */
    check(atiega_io_read(&a, ATI_PORT_MONITOR) == ATI_MON_EGA,
        "reset straps the monitor sense to a native EGA color display");
    atiega_set_monitor(&a, ATI_MON_MULTISYNC);
    check(atiega_io_read(&a, ATI_PORT_MONITOR) == ATI_MON_MULTISYNC,
        "the monitor sense reads back a multisync value");
    atiega_reset(&a);
    check(atiega_io_read(&a, ATI_PORT_MONITOR) == ATI_MON_EGA,
        "reset restores the EGA monitor sense");

    /* reset clears every modeled register */
    check(ext_read(&a, ATI_EXT_B4) == 0x00 && ext_read(&a, ATI_EXT_BF) == 0x00,
        "reset clears the extension registers");

    /* a write to a modeled index reads back */
    ext_write(&a, ATI_EXT_B6, 0x81);
    check(ext_read(&a, ATI_EXT_B6) == 0x81, "B6h round-trips");
    check(atiega_ext(&a, ATI_EXT_B6) == 0x81, "atiega_ext reads B6h");

    /* the index port reads back the selected index */
    atiega_io_write(&a, ATI_PORT_EXT_INDEX, ATI_EXT_BB);
    check(atiega_io_read(&a, ATI_PORT_EXT_INDEX) == ATI_EXT_BB,
        "the index port reads back the current index");

    /* distinct indices do not alias */
    ext_write(&a, ATI_EXT_B1, 0x11);
    ext_write(&a, ATI_EXT_BF, 0x22);
    check(ext_read(&a, ATI_EXT_B1) == 0x11 && ext_read(&a, ATI_EXT_BF) == 0x22,
        "B1h and BFh hold independent values");

    /* an index below B0h drops the write and floats high on read */
    atiega_io_write(&a, ATI_PORT_EXT_INDEX, 0xAF);
    atiega_io_write(&a, ATI_PORT_EXT_DATA, 0x55);
    check(atiega_io_read(&a, ATI_PORT_EXT_DATA) == 0xFF,
        "an index below B0h is unimplemented: write dropped, read 0xFF");
    check(atiega_ext(&a, 0xAF) == 0x00, "atiega_ext is 0 for an out-of-range index");

    /* an index above BFh behaves the same */
    atiega_io_write(&a, ATI_PORT_EXT_INDEX, 0xC0);
    atiega_io_write(&a, ATI_PORT_EXT_DATA, 0x66);
    check(atiega_io_read(&a, ATI_PORT_EXT_DATA) == 0xFF,
        "an index above BFh is unimplemented too");

    /* emulation control decodes from B4h */
    ext_write(&a, ATI_EXT_B4, 0x00);
    check(!atiega_cga_emulation(&a) && !atiega_herc_emulation(&a),
        "B4h = 0: native EGA, no emulation");
    ext_write(&a, ATI_EXT_B4, ATI_B4_CGA);
    check(atiega_cga_emulation(&a) && !atiega_herc_emulation(&a),
        "B4h bit 0: CGA emulation");
    ext_write(&a, ATI_EXT_B4, ATI_B4_HERC);
    check(!atiega_cga_emulation(&a) && atiega_herc_emulation(&a),
        "B4h bit 1: Hercules emulation");

    /* the enhanced-features gate: reg 0x14 bit 7, strapped by switch 8 */
    atiega_reset(&a);
    check(atiega_enhanced(&a),
        "reset leaves enhanced features enabled (switch 8 on)");
    check(ext_read(&a, ATI_REG_GATE) == ATI_GATE_ENH,
        "reg 0x14 reads back the enhanced bit through 1CEh/1CFh");

    atiega_set_enhanced(&a, false);
    check(!atiega_enhanced(&a), "strapping switch 8 off clears the gate");
    check((ext_read(&a, ATI_REG_GATE) & ATI_GATE_ENH) == 0,
        "reg 0x14 bit 7 reads back clear when disabled");

    atiega_set_enhanced(&a, true);
    check(atiega_enhanced(&a), "strapping switch 8 on sets the gate again");

    /* SMS ENAB/DISAB drive the gate by writing reg 0x14 directly */
    ext_write(&a, ATI_REG_GATE, 0x00);
    check(!atiega_enhanced(&a), "a write clearing reg 0x14 bit 7 disables (DISAB)");
    ext_write(&a, ATI_REG_GATE, ATI_GATE_ENH);
    check(atiega_enhanced(&a), "a write setting reg 0x14 bit 7 enables (ENAB)");

    /* set_enhanced preserves the other bits of reg 0x14 */
    ext_write(&a, ATI_REG_GATE, 0x2A);
    atiega_set_enhanced(&a, true);
    check(ext_read(&a, ATI_REG_GATE) == (0x2A | ATI_GATE_ENH),
        "enabling keeps the low bits of reg 0x14");
    atiega_set_enhanced(&a, false);
    check(ext_read(&a, ATI_REG_GATE) == 0x2A,
        "disabling keeps the low bits of reg 0x14");

    if (failures) {
        printf("\n%d check(s) FAILED\n", failures);
        return 1;
    }
    printf("\nall ATI extension checks passed\n");
    return 0;
}
