/* chipset.h - 8259A PIC (and later PIT, DMA) for idealpc */
#ifndef CHIPSET_H
#define CHIPSET_H

#include <stdint.h>
#include <stdbool.h>

struct idealpc;

/*
 * 8259A Programmable Interrupt Controller.
 *
 * A PC/AT cascades two 8259As, a master and a slave, for 15 usable IRQs: the
 * slave feeds the master on IR2. idealpc models both. The AT IRQ layout:
 *   IRQ0 = timer (PIT ch0)    IRQ8  = RTC periodic
 *   IRQ1 = keyboard           IRQ9  = redirected IRQ2
 *   IRQ2 = slave cascade      IRQ10-12 = free
 *   IRQ3 = COM2 (serial)      IRQ13 = coprocessor
 *   IRQ4 = COM1 (serial)      IRQ14 = hard disk
 *   IRQ5 = LPT2               IRQ15 = free
 *   IRQ6 = floppy disk        IRQ7 = LPT1
 */
typedef struct pic {
    uint8_t irr;        /* interrupt request register */
    uint8_t isr;        /* in-service register */
    uint8_t imr;        /* interrupt mask register */
    uint8_t icw[4];     /* initialization command words */
    uint8_t vector_base;    /* base interrupt vector (ICW2) */
    int icw_step;       /* ICW init sequence step */
    bool init_mode;     /* in ICW initialization sequence */
    bool read_isr;      /* OCW3: read ISR vs IRR */
    int priority;       /* lowest priority level */
} pic_t;

void pic_init(pic_t *pic, struct idealpc *pc);
void pic_raise_irq(pic_t *pic, int irq);
void pic_lower_irq(pic_t *pic, int irq);
int pic_get_interrupt(pic_t *pic);  /* returns vector or -1 */
void pic_tick(pic_t *pic, struct idealpc *pc);

/*
 * Raise or lower an AT IRQ by global number 0-15. Lines 8-15 are on the slave
 * and drive the master's IR2 cascade. pic_acknowledge resolves the cascade and
 * returns the vector of the interrupt to deliver (or -1), chaining to the slave
 * when the master selects IR2.
 */
void pic_raise(struct idealpc *pc, int irq);
void pic_lower(struct idealpc *pc, int irq);
int pic_acknowledge(struct idealpc *pc);

/*
 * 8254 Programmable Interval Timer, three channels, 1.193182 MHz input.
 *   Channel 0: system timer, drives IRQ0
 *   Channel 1: DRAM refresh (ticked, no effect here)
 *   Channel 2: PC speaker gate
 */
typedef struct {
    uint16_t count;         /* current count */
    uint16_t reload;        /* reload value */
    uint16_t latch;         /* latched count for reading */
    uint8_t mode;           /* operating mode (0-5) */
    uint8_t rw_mode;        /* 1=LSB, 2=MSB, 3=LSB then MSB */
    uint8_t bcd;            /* BCD mode flag */
    bool latched;           /* count has been latched */
    uint8_t status_latch;   /* latched status byte (read-back command) */
    bool status_latched;    /* a status byte is waiting to be read */
    bool null_count;        /* count written but not yet loaded into the counter */
    bool gate;              /* gate input */
    bool out;               /* output state */
    bool msb_next;          /* next read/write is MSB (for rw_mode 3) */
    bool reload_pending;    /* reload value written, pending load */
    bool counting;          /* actively counting */
} pit_channel_t;

typedef struct pit {
    pit_channel_t ch[3];
    uint64_t last_tick;     /* last CPU cycle we ticked */
} pit_t;

void pit_init(pit_t *pit, struct idealpc *pc);
void pit_tick(pit_t *pit, struct idealpc *pc, uint64_t cpu_cycles);

/*
 * System control port B (61h). Holds the speaker and timer-2 gate control
 * bits the CPU writes, and reads back a toggling DRAM-refresh bit and the
 * timer-2 output that POST polls to confirm the timer is alive.
 */
void sysctl_init(struct idealpc *pc);

/*
 * 8237 DMA controller. idealpc models the primary controller (channels 0-3,
 * 8-bit, ports 00h-0Fh) and its page registers. Channel 2 carries floppy
 * transfers, which is what the boot path needs. A real PC/AT adds a second
 * 8237 for the 16-bit channels 4-7 at ports C0h-DFh; that secondary controller
 * is deferred until a device needs it.
 *   Channel 0: DRAM refresh      Channel 2: floppy disk
 *   Channel 1: spare / cascade   Channel 3: spare
 */
typedef struct {
    uint16_t base_addr;     /* base address */
    uint16_t base_count;    /* base word count */
    uint16_t curr_addr;     /* current address */
    uint16_t curr_count;    /* current word count */
    uint8_t page;           /* page register (high bits of address) */
    uint8_t mode;           /* channel mode register */
    bool masked;            /* channel mask */
} dma_channel_t;

typedef struct dma {
    dma_channel_t ch[8];    /* 0-3 on controller 1, 4-7 on controller 2 */
    uint8_t status;         /* controller 1 status register */
    uint8_t command;        /* controller 1 command register */
    bool flipflop;          /* controller 1 byte pointer flip-flop */
    uint8_t status2;        /* controller 2 status register */
    uint8_t command2;       /* controller 2 command register */
    bool flipflop2;         /* controller 2 byte pointer flip-flop */
    uint8_t page_reg[16];   /* page-register latches at ports 80h-8Fh */
} dma_t;

void dma_init(dma_t *dma, struct idealpc *pc);

/* Run a DMA transfer for the given channel. With to_memory the bytes in buf
 * are written to the channel's memory region; otherwise buf is filled from it.
 * Returns the number of bytes transferred. If reached_tc is non-NULL it is set
 * to whether the channel hit terminal count during the transfer, which tells a
 * device whether the request was fully satisfied or cut short. */
int dma_transfer(dma_t *dma, struct idealpc *pc, int channel,
    uint8_t *buf, int count, bool to_memory, bool *reached_tc);

#endif /* CHIPSET_H */
