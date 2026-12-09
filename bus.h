/* bus.h - Memory bus and I/O port dispatch for idealpc */
#ifndef BUS_H
#define BUS_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

struct idealpc;

/* I/O port handler callbacks */
typedef uint8_t (*io_read_fn)(struct idealpc *pc, uint16_t port);
typedef void (*io_write_fn)(struct idealpc *pc, uint16_t port, uint8_t val);

/*
 * Optional 16-bit port callbacks. A handful of ports are genuine 16-bit
 * registers (the ATA data port at 1F0h), where a word access moves two bytes
 * through one register rather than two neighbouring ports. A handler that sets
 * these takes word I/O as a unit; otherwise word access falls back to a pair
 * of byte accesses on consecutive ports.
 */
typedef uint16_t (*io_read16_fn)(struct idealpc *pc, uint16_t port);
typedef void (*io_write16_fn)(struct idealpc *pc, uint16_t port, uint16_t val);

#define IO_MAX_HANDLERS 32

typedef struct {
    uint16_t base;
    uint16_t count;
    io_read_fn read;
    io_write_fn write;
    io_read16_fn read16;    /* optional: NULL falls back to two byte accesses */
    io_write16_fn write16;
} io_handler_t;

/* Optional callback invoked on memory writes to a watched region */
typedef void (*bus_write_hook_fn)(void *ctx, uint32_t addr, uint8_t val);

/*
 * Memory-mapped device handlers. A card can claim a physical address range and
 * take full ownership of reads and writes to it, replacing RAM for that range.
 * This is how a planar card such as EGA is wired: the CPU never touches the
 * planes directly, so every access to the aperture is routed through the card,
 * which transforms the byte on the way in and on the way out. Unlike the
 * observe-only write hook above, these callbacks intercept the access: the
 * write does not reach RAM and the read does not consult it. The shape mirrors
 * the I/O port handler table. ctx is the card instance, not the machine, so the
 * bus stays decoupled from the card type.
 */
typedef uint8_t (*bus_mem_read_fn)(void *ctx, uint32_t addr);
typedef void (*bus_mem_write_fn)(void *ctx, uint32_t addr, uint8_t val);

#define MEM_MAX_HANDLERS 8

typedef struct {
    uint32_t base;          /* first address claimed */
    uint32_t end;           /* one past the last address claimed */
    void *ctx;
    bus_mem_read_fn read8;   /* NULL: reads fall through to RAM */
    bus_mem_write_fn write8; /* NULL: writes fall through to RAM */
} mem_handler_t;

typedef struct bus {
    uint8_t *ram;       /* main RAM */
    size_t ram_size;    /* conventional RAM in bytes (below the video hole) */
    size_t ext_size;    /* extended RAM in bytes (installed above 1 MB) */
    uint32_t ram_top;   /* first address with no RAM behind it (1 MB + ext) */
    uint8_t *rom;       /* BIOS ROM data */
    size_t rom_size;    /* ROM size in bytes */
    uint32_t rom_base;  /* physical address where ROM is mapped */
    bool a20_enabled;   /* A20 gate state */

    /* I/O port handlers */
    io_handler_t io[IO_MAX_HANDLERS];
    int io_count;

    /* memory write hook (for CGA snow, etc.) */
    bus_write_hook_fn write_hook;
    void *write_hook_ctx;
    uint32_t write_hook_base;   /* start of watched range */
    uint32_t write_hook_end;    /* end of watched range (exclusive) */

    /* memory-mapped device handlers (for planar cards such as EGA) */
    mem_handler_t mem[MEM_MAX_HANDLERS];
    int mem_count;
} bus_t;

int bus_init(bus_t *bus, size_t ram_kb, size_t ext_kb);
void bus_cleanup(bus_t *bus);
int bus_load_rom(bus_t *bus, const char *path);

/* Map a ROM image already in memory to the top of the 1 MB space. The data is
 * copied, so the caller keeps ownership of its buffer. Returns 0 or -1. */
int bus_map_rom(bus_t *bus, const uint8_t *data, size_t size);

/*
 * Load an option ROM image from a file into the C0000-C7FFF adapter-ROM window,
 * which the motherboard BIOS scans for the 0x55AA signature during POST. addr
 * must sit in that window and the image must fit. The bytes land in the
 * write-protected RAM there. Returns 0 or -1.
 */
int bus_load_option_rom(bus_t *bus, const char *path, uint32_t addr);

/* physical address memory access */
uint8_t bus_read8(bus_t *bus, uint32_t addr);
uint16_t bus_read16(bus_t *bus, uint32_t addr);
void bus_write8(bus_t *bus, uint32_t addr, uint8_t val);
void bus_write16(bus_t *bus, uint32_t addr, uint16_t val);

/* I/O port access */
uint8_t bus_io_read8(struct idealpc *pc, uint16_t port);
uint16_t bus_io_read16(struct idealpc *pc, uint16_t port);
void bus_io_write8(struct idealpc *pc, uint16_t port, uint8_t val);
void bus_io_write16(struct idealpc *pc, uint16_t port, uint16_t val);

/* I/O handler registration */
void bus_register_io(bus_t *bus, uint16_t base, uint16_t count,
    io_read_fn read, io_write_fn write);

/* Register a handler that also takes 16-bit (word) access as a unit. */
void bus_register_io16(bus_t *bus, uint16_t base, uint16_t count,
    io_read_fn read, io_write_fn write,
    io_read16_fn read16, io_write16_fn write16);

/*
 * Claim the physical range [base, end) for a memory-mapped device. Reads and
 * writes to any address in the range are routed to the given callbacks and do
 * not touch RAM. A NULL callback leaves that direction falling through to the
 * normal RAM path. ctx is passed back to the callbacks unchanged.
 */
void bus_register_mem(bus_t *bus, uint32_t base, uint32_t end, void *ctx,
    bus_mem_read_fn read8, bus_mem_write_fn write8);

#endif /* BUS_H */
