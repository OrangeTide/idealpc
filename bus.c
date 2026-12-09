/* bus.c - Memory bus and I/O port dispatch */
#include "bus.h"
#include "idealpc.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

int bus_init(bus_t *bus, size_t ram_kb, size_t ext_kb)
{
    memset(bus, 0, sizeof(*bus));
    bus->ram_size = ram_kb * 1024;
    bus->ext_size = ext_kb * 1024;

    /* RAM reaches the configured extended size above 1 MB; above that is open
     * bus. The HMA is just the first 64 KB of extended memory, so it is real
     * only when extended memory is installed. */
    bus->ram_top = 0x100000 + (uint32_t)bus->ext_size;

    /*
     * Back the whole first megabyte plus the extended memory, with 64 KB of
     * slack at the top so a word or HMA access near the ceiling stays in bounds
     * even when A20 lets an address run just past the installed end.
     */
    bus->ram = calloc(1, 0x100000 + bus->ext_size + 0x10000);
    if (!bus->ram)
        return -1;

    bus->a20_enabled = false; /* A20 disabled at reset (wraps at 1MB) */
    return 0;
}

void bus_cleanup(bus_t *bus)
{
    free(bus->ram);
    free(bus->rom);
    bus->ram = NULL;
    bus->rom = NULL;
}

int bus_map_rom(bus_t *bus, const uint8_t *data, size_t size)
{
    if (size == 0 || size > 0x100000)
        return -1;

    uint8_t *copy = malloc(size);
    if (!copy)
        return -1;
    memcpy(copy, data, size);

    free(bus->rom);
    bus->rom = copy;
    bus->rom_size = size;

    /*
     * Map ROM to the top of the 1 MB address space.
     * 8 KB ROM: maps at FE000-FFFFF
     * 32 KB ROM: maps at F8000-FFFFF
     * 64 KB ROM: maps at F0000-FFFFF
     */
    bus->rom_base = 0x100000 - size;

    /* copy ROM into RAM at its mapped address */
    memcpy(bus->ram + bus->rom_base, bus->rom, size);
    return 0;
}

int bus_load_rom(bus_t *bus, const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "idealpc: cannot open ROM: %s\n", path);
        return -1;
    }

    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0) {
        fclose(f);
        return -1;
    }

    uint8_t *data = malloc(sz);
    if (!data) {
        fclose(f);
        return -1;
    }
    if (fread(data, 1, sz, f) != (size_t)sz) {
        fclose(f);
        free(data);
        return -1;
    }
    fclose(f);

    int rc = bus_map_rom(bus, data, sz);
    if (rc == 0)
        fprintf(stderr, "idealpc: loaded ROM %s (%ld bytes) at %05Xh\n",
            path, sz, bus->rom_base);
    free(data);
    return rc;
}

int bus_load_option_rom(bus_t *bus, const char *path, uint32_t addr)
{
    if (addr < 0xC0000 || addr >= 0xC8000) {
        fprintf(stderr, "idealpc: option ROM address %05Xh outside C0000-C7FFF\n",
            addr);
        return -1;
    }

    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "idealpc: cannot open option ROM: %s\n", path);
        return -1;
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0 || addr + (uint32_t)sz > 0xC8000) {
        fprintf(stderr, "idealpc: option ROM %s does not fit at %05Xh\n",
            path, addr);
        fclose(f);
        return -1;
    }

    /* load straight into the RAM behind the write-protected adapter window */
    if (fread(bus->ram + addr, 1, sz, f) != (size_t)sz) {
        fclose(f);
        return -1;
    }
    fclose(f);
    fprintf(stderr, "idealpc: loaded option ROM %s (%ld bytes) at %05Xh\n",
        path, sz, addr);
    return 0;
}

/*
 * Installed RAM reaches bus->ram_top: 1 MB of base and ROM space plus whatever
 * extended memory is configured above it. Any access at or above that reads
 * back as open bus. With no extended memory ram_top is 1 MB, which also lets
 * POST detect the A20 gate: with A20 on, 100000h is open bus while 000000h is
 * RAM; with A20 off the two alias.
 */

/*
 * Apply A20 masking to a physical address. With A20 disabled, bit 20 is forced
 * to 0 so addresses above 1 MB wrap to the base of memory (the classic 8086
 * wrap). With A20 enabled the full 24-bit 286 address bus is used. The mask
 * must be contiguous; an earlier 0x10FFFF form dropped bits 16-19 and
 * corrupted every F-segment access once A20 was on.
 */
static inline uint32_t a20_mask(bus_t *bus, uint32_t addr)
{
    if (!bus->a20_enabled)
        return addr & 0xFFFFF;      /* bits 0-19, bit 20 forced low */
    return addr & 0xFFFFFF;         /* full 24-bit address */
}

/*
 * The 640 KB of conventional RAM ends at A0000h. From there to B0000h is the
 * video graphics window, which has no system RAM behind it. POST sizes memory
 * by writing a pattern and reading it back, so this region must not behave
 * like RAM or POST counts it and then faults on a CMOS size mismatch. Text
 * video at B0000h and above stays RAM backed so the display and option ROM
 * scan work.
 */
static inline bool is_memory_hole(bus_t *bus, uint32_t addr)
{
    return addr >= bus->ram_size && addr < 0xB0000;
}

/*
 * Find the memory-mapped device that claims a physical address, if any. The
 * table is tiny and almost always empty, so the caller guards the lookup on
 * mem_count to keep the common no-device path a single predictable branch.
 */
static mem_handler_t *find_mem_handler(bus_t *bus, uint32_t addr)
{
    for (int i = 0; i < bus->mem_count; i++) {
        mem_handler_t *h = &bus->mem[i];
        if (addr >= h->base && addr < h->end)
            return h;
    }
    return NULL;
}

uint8_t bus_read8(bus_t *bus, uint32_t addr)
{
    addr = a20_mask(bus, addr);
    if (bus->mem_count) {
        mem_handler_t *h = find_mem_handler(bus, addr);
        if (h && h->read8)
            return h->read8(h->ctx, addr);
    }
    if (addr >= bus->ram_top)
        return 0xFF;                /* above installed memory: open bus */
    if (is_memory_hole(bus, addr))
        return 0xFF;                /* video graphics window, no RAM */
    return bus->ram[addr];
}

uint16_t bus_read16(bus_t *bus, uint32_t addr)
{
    return bus_read8(bus, addr) | ((uint16_t)bus_read8(bus, addr + 1) << 8);
}

void bus_write8(bus_t *bus, uint32_t addr, uint8_t val)
{
    addr = a20_mask(bus, addr);
    if (bus->mem_count) {
        mem_handler_t *h = find_mem_handler(bus, addr);
        if (h && h->write8) {
            h->write8(h->ctx, addr, val);
            return;                 /* device owns the range; RAM untouched */
        }
    }
    if (addr >= bus->ram_top)
        return;                     /* above installed memory */
    if (is_memory_hole(bus, addr))
        return;                     /* video graphics window, no RAM */

    /* protect ROM region from writes */
    if (addr >= bus->rom_base && addr < bus->rom_base + bus->rom_size)
        return;

    /* protect video ROM region C0000-C7FFF */
    if (addr >= 0xC0000 && addr < 0xC8000)
        return;

    bus->ram[addr] = val;

    if (bus->write_hook &&
        addr >= bus->write_hook_base && addr < bus->write_hook_end)
        bus->write_hook(bus->write_hook_ctx, addr, val);
}

void bus_write16(bus_t *bus, uint32_t addr, uint16_t val)
{
    bus_write8(bus, addr, val & 0xFF);
    bus_write8(bus, addr + 1, val >> 8);
}

/*
 * I/O port handler registration
 */
void bus_register_io(bus_t *bus, uint16_t base, uint16_t count,
    io_read_fn read, io_write_fn write)
{
    if (bus->io_count >= IO_MAX_HANDLERS) {
        fprintf(stderr, "idealpc: too many I/O handlers\n");
        return;
    }
    io_handler_t *h = &bus->io[bus->io_count++];
    h->base = base;
    h->count = count;
    h->read = read;
    h->write = write;
    h->read16 = NULL;
    h->write16 = NULL;
}

void bus_register_io16(bus_t *bus, uint16_t base, uint16_t count,
    io_read_fn read, io_write_fn write,
    io_read16_fn read16, io_write16_fn write16)
{
    bus_register_io(bus, base, count, read, write);
    if (bus->io_count > 0 && bus->io_count <= IO_MAX_HANDLERS) {
        io_handler_t *h = &bus->io[bus->io_count - 1];
        h->read16 = read16;
        h->write16 = write16;
    }
}

void bus_register_mem(bus_t *bus, uint32_t base, uint32_t end, void *ctx,
    bus_mem_read_fn read8, bus_mem_write_fn write8)
{
    if (bus->mem_count >= MEM_MAX_HANDLERS) {
        fprintf(stderr, "idealpc: too many memory handlers\n");
        return;
    }
    mem_handler_t *h = &bus->mem[bus->mem_count++];
    h->base = base;
    h->end = end;
    h->ctx = ctx;
    h->read8 = read8;
    h->write8 = write8;
}

static io_handler_t *find_io_handler(bus_t *bus, uint16_t port)
{
    for (int i = 0; i < bus->io_count; i++) {
        io_handler_t *h = &bus->io[i];
        if (port >= h->base && port < h->base + h->count)
            return h;
    }
    return NULL;
}

uint8_t bus_io_read8(idealpc_t *pc, uint16_t port)
{
    /* Bochs E9 port hack: reading returns 0xE9 to detect presence */
    if (port == 0xE9)
        return 0xE9;

    io_handler_t *h = find_io_handler(&pc->bus, port);
    if (h && h->read)
        return h->read(pc, port);
    return 0xFF; /* open bus */
}

uint16_t bus_io_read16(idealpc_t *pc, uint16_t port)
{
    io_handler_t *h = find_io_handler(&pc->bus, port);
    if (h && h->read16)
        return h->read16(pc, port);
    return bus_io_read8(pc, port) |
        ((uint16_t)bus_io_read8(pc, port + 1) << 8);
}

void bus_io_write8(idealpc_t *pc, uint16_t port, uint8_t val)
{
    /* Bochs E9 port hack: output character to debug console */
    if (port == 0xE9) {
        fputc(val, stderr);
        return;
    }

    io_handler_t *h = find_io_handler(&pc->bus, port);
    if (h && h->write)
        h->write(pc, port, val);
}

void bus_io_write16(idealpc_t *pc, uint16_t port, uint16_t val)
{
    io_handler_t *h = find_io_handler(&pc->bus, port);
    if (h && h->write16) {
        h->write16(pc, port, val);
        return;
    }
    bus_io_write8(pc, port, val & 0xFF);
    bus_io_write8(pc, port + 1, val >> 8);
}
