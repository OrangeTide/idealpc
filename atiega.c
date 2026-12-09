/* atiega.c - ATI EGA Wonder 800 extension register layer */
#include "atiega.h"

void atiega_reset(atiega_t *a)
{
    for (int i = 0; i < ATI_EXT_COUNT; i++)
        a->ext[i] = 0x00;
    a->ext_index = 0x00;
    a->monitor = ATI_MON_EGA;
    a->gate = ATI_GATE_ENH;     /* enhanced features on until strapped off */
}

void atiega_set_monitor(atiega_t *a, uint8_t sense)
{
    a->monitor = sense;
}

void atiega_set_enhanced(atiega_t *a, bool on)
{
    if (on)
        a->gate |= ATI_GATE_ENH;
    else
        a->gate &= (uint8_t)~ATI_GATE_ENH;
}

bool atiega_owns_port(uint16_t port)
{
    return port == ATI_PORT_EXT_INDEX || port == ATI_PORT_EXT_DATA ||
           port == ATI_PORT_MONITOR;
}

/* True when idx is in the stored B0h-BFh range; slot returns its array slot. */
static bool ext_slot(uint8_t idx, int *slot)
{
    if (idx < ATI_EXT_FIRST || idx > ATI_EXT_BF)
        return false;
    if (slot)
        *slot = idx - ATI_EXT_FIRST;
    return true;
}

void atiega_io_write(atiega_t *a, uint16_t port, uint8_t val)
{
    if (port == ATI_PORT_EXT_INDEX) {
        a->ext_index = val;
        return;
    }
    if (port == ATI_PORT_EXT_DATA) {
        int slot;
        if (a->ext_index == ATI_REG_GATE)
            a->gate = val;          /* SMS ENAB/DISAB write the gate here */
        else if (ext_slot(a->ext_index, &slot))
            a->ext[slot] = val;
        /* an index outside the modeled range drops the write, as an
         * unimplemented register does on the card */
    }
}

uint8_t atiega_io_read(atiega_t *a, uint16_t port)
{
    if (port == ATI_PORT_MONITOR)
        return a->monitor;
    if (port == ATI_PORT_EXT_INDEX)
        return a->ext_index;
    if (port == ATI_PORT_EXT_DATA) {
        int slot;
        if (a->ext_index == ATI_REG_GATE)
            return a->gate;
        if (ext_slot(a->ext_index, &slot))
            return a->ext[slot];
        return 0xFF;            /* unimplemented index floats high */
    }
    return 0xFF;
}

uint8_t atiega_ext(const atiega_t *a, uint8_t index)
{
    int slot;
    if (ext_slot(index, &slot))
        return a->ext[slot];
    return 0x00;
}

bool atiega_cga_emulation(const atiega_t *a)
{
    return (atiega_ext(a, ATI_EXT_B4) & ATI_B4_CGA) != 0;
}

bool atiega_herc_emulation(const atiega_t *a)
{
    return (atiega_ext(a, ATI_EXT_B4) & ATI_B4_HERC) != 0;
}

bool atiega_enhanced(const atiega_t *a)
{
    return (a->gate & ATI_GATE_ENH) != 0;
}
