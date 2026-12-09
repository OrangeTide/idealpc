/* parallel.c - LPT parallel port (Centronics printer interface) */
#include "parallel.h"
#include "idealpc.h"
#include <string.h>

/*
 * Standard (SPP) parallel port, three I/O registers relative to the base:
 *   +0  Data register (read/write latch)
 *   +1  Status register (read only)
 *         bit 3  nFault   1 = no error
 *         bit 4  Select   1 = printer selected / online
 *         bit 5  PaperEnd 1 = out of paper
 *         bit 6  nAck     0 = acknowledge pulse, 1 = idle
 *         bit 7  nBusy    1 = ready (this line is inverted in hardware)
 *   +2  Control register (read/write)
 *         bit 0  Strobe    latches the data byte on a 0->1 edge
 *         bit 1  AutoLF
 *         bit 2  nInit     0 = reset the printer
 *         bit 3  SelectIn
 *         bit 4  IRQ enable (an acknowledge raises the port's IRQ)
 *
 * A printed byte is latched on the rising edge of Strobe (the Centronics
 * handshake) and written to the attached host file. The strobe then runs the
 * handshake the other end would: the printer asserts BUSY while it takes the
 * byte, then pulses the acknowledge line as it goes ready again. A guest that
 * polls the busy line (BIOS INT 17h, DOS printing) or waits on the acknowledge
 * sees a real sequence rather than a permanently-ready port, and when the IRQ
 * is enabled the acknowledge raises the port's interrupt. The windows are short
 * so throughput stays high. nInit resets the handshake, as pulsing it resets a
 * real printer.
 */

/* Status register bits (base+1). */
#define LPT_ST_NFAULT   0x08
#define LPT_ST_SELECT   0x10
#define LPT_ST_PAPEREND 0x20
#define LPT_ST_NACK     0x40
#define LPT_ST_NBUSY    0x80

/* A ready, online printer with paper, not busy, acknowledge idle. */
#define LPT_STATUS_READY \
    (LPT_ST_NFAULT | LPT_ST_SELECT | LPT_ST_NACK | LPT_ST_NBUSY)

/* Control register bits (base+2). */
#define LPT_CT_STROBE   0x01
#define LPT_CT_NINIT    0x04
#define LPT_CT_IRQEN    0x10

/*
 * Handshake windows in CPU cycles after a strobe: BUSY is asserted for the
 * first span, then the acknowledge line pulses low for the second. At the 6 MHz
 * AT clock these are a few microseconds, long enough for a status-polling loop
 * to observe but short enough not to throttle printing.
 */
#define LPT_BUSY_CYCLES 32
#define LPT_ACK_CYCLES  8

/* Locate the port whose three-register window contains this I/O address. */
static lpt_t *lpt_for_port(idealpc_t *pc, uint16_t port)
{
    for (int i = 0; i < LPT_COUNT; i++) {
        lpt_t *lpt = &pc->lpt[i];
        if (port >= lpt->base_port && port < lpt->base_port + 3)
            return lpt;
    }
    return NULL;
}

static uint8_t lpt_read(idealpc_t *pc, uint16_t port)
{
    lpt_t *lpt = lpt_for_port(pc, port);
    if (!lpt)
        return 0xFF;

    int reg = port - lpt->base_port;
    switch (reg) {
    case 0: return lpt->data;
    case 1: {
        uint8_t st = LPT_STATUS_READY;
        /* A Disney Sound Source with a full FIFO pulls the busy line, which its
         * driver polls before pushing the next sample. When a DAC owns the
         * port, its FIFO state drives busy and the printer handshake does not
         * apply. */
        if (lpt->dac_host && pc->lptdac.mode != LPTDAC_OFF) {
            if (lptdac_busy(&pc->lptdac))
                st &= ~LPT_ST_NBUSY;
            return st;
        }
        /* Printer Centronics handshake: busy while taking the byte, then a
         * brief acknowledge pulse, then ready again. */
        uint64_t now = pc->cpu.cycles;
        if (now < lpt->busy_until)
            st &= ~LPT_ST_NBUSY;
        else if (now < lpt->ack_until)
            st &= ~LPT_ST_NACK;
        return st;
    }
    case 2: return lpt->control | 0xC0; /* upper bits read high */
    }
    return 0xFF;
}

static void lpt_write(idealpc_t *pc, uint16_t port, uint8_t val)
{
    lpt_t *lpt = lpt_for_port(pc, port);
    if (!lpt)
        return;

    int reg = port - lpt->base_port;
    switch (reg) {
    case 0:
        lpt->data = val;
        /* Covox Speech Thing: the DAC follows the data lines directly. */
        if (lpt->dac_host)
            lptdac_data_write(&pc->lptdac, pc->cpu.cycles, val);
        break;
    case 1:
        break;                  /* status is read only */
    case 2: {
        uint8_t old = lpt->control;
        lpt->control = val;
        /* nInit (active low) resets the printer: drop any pending handshake. */
        if (!(val & LPT_CT_NINIT) && (old & LPT_CT_NINIT)) {
            lpt->busy_until = 0;
            lpt->ack_until = 0;
        }
        /* Rising edge of Strobe latches the data byte to the printer. */
        if ((val & LPT_CT_STROBE) && !(old & LPT_CT_STROBE)) {
            bool dac = lpt->dac_host && pc->lptdac.mode != LPTDAC_OFF;
            if (lpt->sink) {
                fputc(lpt->data, lpt->sink);
                fflush(lpt->sink);
            }
            /* Disney Sound Source: the strobe clocks the byte into its FIFO. */
            if (lpt->dac_host)
                lptdac_strobe(&pc->lptdac, pc->cpu.cycles, lpt->data);
            /* Run the printer handshake unless a DAC owns the port's timing. */
            if (!dac) {
                lpt->busy_until = pc->cpu.cycles + LPT_BUSY_CYCLES;
                lpt->ack_until = lpt->busy_until + LPT_ACK_CYCLES;
            }
            if (val & LPT_CT_IRQEN)
                pic_raise(pc, lpt->irq);
        }
        break;
    }
    }
}

void lpt_init(lpt_t *lpt, idealpc_t *pc, uint16_t base_port, int irq)
{
    memset(lpt, 0, sizeof(*lpt));
    lpt->base_port = base_port;
    lpt->irq = irq;
    bus_register_io(&pc->bus, base_port, 3, lpt_read, lpt_write);
}

int lpt_attach_sink(lpt_t *lpt, const char *path)
{
    FILE *f = fopen(path, "ab");
    if (!f)
        return -1;
    lpt->sink = f;
    return 0;
}

void lpt_close(lpt_t *lpt)
{
    if (lpt->sink) {
        fclose(lpt->sink);
        lpt->sink = NULL;
    }
}
