/* idealpc.h - Top-level machine state for the idealpc 286 AT emulator */
#ifndef IDEALPC_H
#define IDEALPC_H

#include <stdint.h>

#include "cpu286.h"
#include "bus.h"
#include "chipset.h"
#include "i8042.h"
#include "cmos.h"
#include "fdc.h"
#include "hdc.h"
#include "hostfs.h"
#include "uart.h"
#include "mouse.h"
#include "gameport.h"
#include "parallel.h"
#include "lptdac.h"
#include "speaker.h"
#include "adlib.h"
#include "sbcard.h"
#include "debug.h"

/* Display. Kept as pointers and forward declared so the machine header does
 * not pull in a display module or its SDL dependency. idealpc.c owns the
 * instance and the I/O port trampolines. Only one adapter is active per run:
 * the monochrome Hercules card by default, or the colour CGA with --cga. */
struct hgc;
struct cga;

/*
 * Clock speeds. idealpc models an IBM PC/AT class 286, not an XT. The original
 * 5170 AT ran its 80286 at 6 MHz. idealpc defaults to a 20 MHz turbo speed so
 * disk-heavy work (compilers, for example) finishes quickly, and the turbo key
 * toggles down to the period-accurate 6 MHz. Time still tracks the wall clock:
 * the frame loop paces to 60 Hz either way, so the clock sets how much the
 * machine does per real second, not how fast the emulator free-runs.
 */
#define IDEALPC_CLOCK_HZ        6000000     /* 286 AT, 6 MHz (period speed) */
#define IDEALPC_CLOCK_HZ_TURBO  20000000    /* turbo: 20 MHz (default) */
/* approximate cycles per frame at 60 fps */
#define IDEALPC_CYCLES_PER_FRAME (IDEALPC_CLOCK_HZ / 60)
/* PIT input clock: 1.193182 MHz (14.31818 MHz / 12, same on PC/XT/AT) */
#define PIT_CLOCK_HZ            1193182

typedef struct idealpc {
    cpu286_t cpu;
    bus_t bus;              /* memory + I/O port dispatch */
    pic_t pic;              /* 8259A master interrupt controller (20h/21h) */
    pic_t pic2;             /* 8259A slave, cascaded on IR2 (A0h/A1h) */
    pit_t pit;              /* 8254 programmable interval timer */
    i8042_t kbc;            /* 8042 keyboard controller, A20 and reset */
    cmos_t cmos;            /* MC146818 CMOS RAM and RTC */
    dma_t dma;              /* 8237 DMA controller (primary, channels 0-3) */
    fdc_t fdc;              /* NEC 765 floppy disk controller */
    hdc_t hdc;              /* AT task-file (ATA) hard disk controller */
    hostfs_t hostfs;        /* host directory redirector (virtual ISA device) */
    uart_t com[2];          /* 8250 UARTs: COM1 (3F8h/IRQ4), COM2 (2F8h/IRQ3) */
    uart_backend_t *com_backend[2]; /* host backends on the COM ports, if any */
    mouse_t mouse;          /* Microsoft serial mouse, attached to COM1 */
    gameport_t gameport;    /* analog joystick / game port (201h) */
    lpt_t lpt[LPT_COUNT];   /* LPT1 378h/IRQ7, LPT2 278h/IRQ5, LPT3 3BCh */
    lptdac_t lptdac;        /* LPT DAC audio: Covox / Disney Sound Source */
    speaker_t speaker;      /* PC speaker audio (PIT channel 2 + port 61h) */
    adlib_t adlib;          /* AdLib OPL2 FM synth (388h/389h), when enabled */
    sbcard_t sb;            /* Sound Blaster (220h, IRQ7, DMA1), when enabled */
    uint8_t port61;         /* system control port B (61h) */
    struct hgc *hgc;        /* Hercules display, owned by idealpc.c */
    struct cga *cga;        /* CGA display, owned by idealpc.c (--cga) */
    struct egacard *ega;    /* EGA display, owned by idealpc.c (--ega) */
    bool use_cga;           /* select the CGA adapter instead of Hercules */
    bool use_mda;           /* run the Hercules module as a plain MDA (--mda) */
    bool use_ega;           /* select the EGA adapter (--ega) */
    uint8_t ega_monitor;    /* EGA monitor-type sense at 3CDh (ATI_MON_*) */
    bool ega_enhanced;      /* ATI enhanced-features strap (switch 8), on by default */
    int mono_phosphor;      /* monochrome monitor phosphor: 0 amber, 1 green, 2 white */

    /*
     * Peripheral subsystems are added here as each is ported. The AT set
     * differs from the XT reference and is not a straight copy:
     *   - cascaded slave 8259A    master + slave give IRQ0-15
     *   - 8254 PIT            system timer, speaker
     *   - two 8237 DMACs      16-bit channels 4-7 added on the AT
     *   - MC146818 CMOS/RTC   AT-only, absent on the XT
     *   - 8042 keyboard ctrl  AT keyboard controller / A20 gate
     *   - video, FDC, serial, parallel, speaker, hostfs
     * Only the members the current sources reference are declared for now.
     */

    /* configuration */
    int ram_kb;             /* conventional RAM in KB (default 640) */
    int ext_kb;             /* extended RAM in KB above 1 MB (default 0) */
    int turbo;              /* 0 = 6 MHz (default), 1 = 8 MHz */
    lptdac_mode_t lptdac_mode; /* LPT DAC: off, Covox, or Disney Sound Source */
    bool adlib_enabled;     /* install the AdLib OPL2 card at 388h/389h */
    bool sb_enabled;        /* install the Sound Blaster card at 220h */

    /* debug */
    uint64_t debug;         /* runtime debug flags (see debug.h) */
    uint64_t total_cycles;

    /* headless key injection (--keys): a set-2 scancode script fed to the
     * 8042 one byte per frame after a short boot delay, for keyboard tests */
    const uint8_t *inject_keys;
    int inject_len;         /* bytes in the script (0 = none) */
    int inject_pos;         /* next byte to feed */
    int inject_delay;       /* frames to wait before feeding the first byte */
} idealpc_t;

/* Construct the machine: bus, CPU, interrupt controller, and timer, with the
 * I/O ports registered. Returns 0 on success, -1 on allocation failure. */
int idealpc_init(idealpc_t *pc, int ram_kb, int ext_kb);
void idealpc_cleanup(idealpc_t *pc);

/* Load the BIOS. An AT BIOS ships as a split even/odd 27256 pair that
 * interleaves into one image; bus-map it at the top of the 1 MB space. The
 * single-file form maps a flat image. Returns 0 or -1. */
int idealpc_load_bios_split(idealpc_t *pc, const char *even, const char *odd);
int idealpc_load_bios(idealpc_t *pc, const char *path);

/* Insert a floppy image into drive 0 (A:) or 1 (B:). Returns 0 or -1. */
int idealpc_load_floppy(idealpc_t *pc, int drive, const char *path);

/* Attach a hard disk image to drive 0 (C:) or 1 (D:). Returns 0 or -1. */
int idealpc_load_hdd(idealpc_t *pc, int drive, const char *path);

/* Map a host directory onto a hostfs endpoint (0-15) for the DOS redirector. */
void idealpc_mount_hostfs(idealpc_t *pc, int endpoint, const char *path);

void idealpc_reset(idealpc_t *pc);
void idealpc_run_frame(idealpc_t *pc);  /* run one frame worth of cycles */

#endif /* IDEALPC_H */
