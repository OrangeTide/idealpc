/* atiega.h - ATI EGA Wonder 800 extension register layer (host-independent) */
#ifndef ATIEGA_H
#define ATIEGA_H

#include <stdint.h>
#include <stdbool.h>

/*
 * The ATI EGA Wonder 800 is an IBM EGA plus a block of extension registers that
 * select the board's emulations (CGA, Hercules), its high-resolution and
 * multisync modes, the monitor type, and the configuration EEPROM. The IBM core
 * (ega.c) is untouched by this: the extensions are a separate indexed register
 * file reached through one pair of ports, and the host layer reads this state to
 * decide how to drive the core. This module is pure data over those ports, no
 * SDL, no bus, no rendering.
 *
 * The registers are indexed: the index is written to port 1CEh, the data read
 * or written at 1CFh, and the index is rewritten before each data access. The
 * documented family is B0h-BFh. Lower indices exist on later silicon but are not
 * modeled. An access to an index outside B0h-BFh is accepted and ignored, which
 * is how the real card treats an unimplemented index.
 *
 * The bit layouts are purpose-verified against the ATI chip reference, whose
 * verbatim coverage is the 18800-generation part. The original 1987 board used
 * the earlier 16899, so treat the bits as correct in intent, not guaranteed
 * bit-exact for the first silicon. The 800+ is the implementation target.
 */

/* The extension index and data ports. Later ATI silicon (the 18800 generation)
 * publishes the base in the word at C000:0010 and uses 1CEh. */
#define ATI_PORT_EXT_INDEX  0x1CE
#define ATI_PORT_EXT_DATA   0x1CF

/*
 * The monitor-type sense port. The 1987 EGA Wonder 800 (the 16899 part this ROM
 * drives) reports the attached display through port 3CDh rather than the later
 * 1CEh/1CFh index scheme: the card BIOS polls it during and after mode set and
 * chooses the IBM compatibility, native EGA, or extended-mode programming from
 * the value. The encoding was recovered empirically from the version 1.03 ROM:
 * 0x60 is the setting under which the ROM programs native EGA graphics (mode
 * 10h as 640x350 planar) rather than falling back to CGA/MDA emulation. The
 * extended multisync modes (800x600, 640x480, 132-column) are gated further,
 * behind the configuration EEPROM, and are not reached through this ROM.
 */
#define ATI_PORT_MONITOR    0x3CD
#define ATI_MON_EGA         0x60    /* native EGA color display (640x350 max) */
#define ATI_MON_MULTISYNC   0x38    /* multisync-class display: 132-column modes */

/* The modeled extension registers, by index. The register file stores the
 * whole B0h-BFh range; these name the ones with known meaning. */
#define ATI_EXT_FIRST   0xB0    /* first stored index */
#define ATI_EXT_B1      0xB1    /* EGA compatibility and scan control */
#define ATI_EXT_B3      0xB3    /* configuration EEPROM interface */
#define ATI_EXT_B4      0xB4    /* emulation control */
#define ATI_EXT_B6      0xB6    /* high-resolution enable */
#define ATI_EXT_BB      0xBB    /* monitor type (set by BIOS) */
#define ATI_EXT_BD      0xBD    /* EGA switch settings */
#define ATI_EXT_BE      0xBE    /* clock select */
#define ATI_EXT_BF      0xBF    /* last stored index */
#define ATI_EXT_COUNT   0x10    /* B0h-BFh inclusive */

/* Internal register 0x14: the enhanced-features gate. Bit 7 is the ATI
 * enhanced-features enable, strapped at power-up by configuration switch 8 and
 * toggled at runtime by SMS ENAB/DISAB. When clear the card behaves as a plain
 * IBM EGA: the VGA-style AH=1Ah/1Bh calls and the ATI enhanced modes (132
 * column text, 640x480, 800x600) are withheld. This register is reached through
 * 1CEh/1CFh like the B0h-BFh block but lives at a lower index, so it is stored
 * on its own rather than in the ext[] file. */
#define ATI_REG_GATE    0x14    /* enhanced-features gate register */
#define ATI_GATE_ENH    0x80    /* bit 7: enhanced features enabled */

/* B4h Emulation Control bits. */
#define ATI_B4_CGA      0x01    /* bit 0: CGA emulation enabled */
#define ATI_B4_HERC     0x02    /* bit 1: Hercules emulation enabled */
/* bits 2-7 write-protect groups of IBM CRTC registers so the emulated timing
 * is not disturbed; modeled as stored bits, not yet acted on. */

/* B6h High-Resolution Enable bits (stored; the enhanced modes are a later
 * cut). Named for the fields the configuration code touches. */
#define ATI_B6_HICLOCK  0x01    /* doubled horizontal timing for 16-color APA */
#define ATI_B6_VINT     0x80    /* vertical-interrupt enable */

typedef struct atiega {
    uint8_t ext[ATI_EXT_COUNT]; /* extension registers B0h-BFh */
    uint8_t ext_index;          /* the index last written to 1CEh */
    uint8_t monitor;            /* monitor-type sense reported at 3CDh */
    uint8_t gate;               /* reg 0x14: enhanced-features gate */
} atiega_t;

/* Power-on reset: clear the extension registers and the index, and set the
 * monitor sense to a native EGA color display. */
void atiega_reset(atiega_t *a);

/* Set the monitor-type sense byte reported at 3CDh (see ATI_MON_*). */
void atiega_set_monitor(atiega_t *a, uint8_t sense);

/* Strap the enhanced-features gate (configuration switch 8) on or off. Sets or
 * clears bit 7 of reg 0x14 without disturbing its other bits. */
void atiega_set_enhanced(atiega_t *a, bool on);

/* Does this port belong to the extension layer (1CEh, 1CFh, or the 3CDh
 * monitor sense)? */
bool atiega_owns_port(uint16_t port);

/* Index/data access over 1CEh / 1CFh. A data access to an index outside the
 * B0h-BFh range writes nothing and reads back 0xFF. */
void atiega_io_write(atiega_t *a, uint16_t port, uint8_t val);
uint8_t atiega_io_read(atiega_t *a, uint16_t port);

/* Read one stored extension register by its index, or 0 if out of range.
 * Convenience for the host layer when deciding how to drive the core. */
uint8_t atiega_ext(const atiega_t *a, uint8_t index);

/* Emulation state from B4h: which IBM adapter the board is pretending to be.
 * Both false means native EGA. */
bool atiega_cga_emulation(const atiega_t *a);
bool atiega_herc_emulation(const atiega_t *a);

/* Are the ATI enhanced features enabled (reg 0x14 bit 7)? When false the card
 * is a plain IBM EGA: AH=1Ah/1Bh and the enhanced modes are withheld. */
bool atiega_enhanced(const atiega_t *a);

#endif /* ATIEGA_H */
