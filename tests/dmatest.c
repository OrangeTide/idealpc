/* dmatest.c - unit checks for 8237 DMA transfer types */

/*
 * These exercise dma_transfer directly, with a flat array standing in for
 * guest memory. The point of interest is the mode register's transfer type:
 * a write transfer stores into memory, a read transfer fetches from it, and a
 * verify transfer advances the address and count but moves nothing on the bus.
 * The 5170 AT uses a verify transfer with an ordinary FDC READ to serve INT
 * 13h AH=04h, so verify must reach terminal count and report a full transfer
 * while leaving memory untouched.
 */
#include "idealpc.h"
#include "chipset.h"

#include <stdio.h>
#include <string.h>

static int failures;

static void check(int cond, const char *msg)
{
    printf("%s: %s\n", cond ? "ok" : "FAIL", msg);
    if (!cond)
        failures++;
}

/* a flat 1 MB stand-in for guest memory; the DMA addresses index straight in */
static uint8_t mem[1 << 20];

uint8_t bus_read8(bus_t *bus, uint32_t addr) { (void)bus; return mem[addr & 0xFFFFF]; }
void bus_write8(bus_t *bus, uint32_t addr, uint8_t val) { (void)bus; mem[addr & 0xFFFFF] = val; }
void bus_register_io(bus_t *bus, uint16_t base, uint16_t count,
    io_read_fn r, io_write_fn w) { (void)bus; (void)base; (void)count; (void)r; (void)w; }
void speaker_level_changed(speaker_t *spkr, uint64_t cycle) { (void)spkr; (void)cycle; }

static idealpc_t pc;

/* set channel 2 for a transfer of n bytes from base 0x2000, page 0, with the
 * given transfer-type bits (0 verify, 1 write to memory, 2 read from memory) */
static void program_ch2(int type, int n)
{
    dma_channel_t *ch = &pc.dma.ch[2];
    ch->base_addr = ch->curr_addr = 0x2000;
    ch->base_count = ch->curr_count = n - 1;    /* DMA count is bytes minus one */
    ch->page = 0;
    ch->masked = false;
    ch->mode = (uint8_t)(0x40 | (type << 2) | 2); /* single mode, channel 2 */
}

int main(void)
{
    const int N = 512;
    const uint32_t ADDR = 0x2000;
    uint8_t buf[512];

    /* write transfer: buf -> memory */
    memset(mem, 0xAA, sizeof(mem));
    for (int i = 0; i < N; i++)
        buf[i] = (uint8_t)i;
    program_ch2(1, N);
    bool tc = false;
    int moved = dma_transfer(&pc.dma, &pc, 2, buf, N, true, &tc);
    check(moved == N, "write transfer moves the whole request");
    check(tc, "write transfer reaches terminal count");
    int ok = 1;
    for (int i = 0; i < N; i++)
        if (mem[ADDR + i] != (uint8_t)i)
            ok = 0;
    check(ok, "write transfer stores the bytes into memory");

    /* verify transfer: no bus traffic, memory must be untouched */
    memset(mem, 0xAA, sizeof(mem));
    for (int i = 0; i < N; i++)
        buf[i] = (uint8_t)i;
    program_ch2(0, N);
    tc = false;
    moved = dma_transfer(&pc.dma, &pc, 2, buf, N, true, &tc);
    check(moved == N, "verify transfer counts the whole request");
    check(tc, "verify transfer reaches terminal count");
    ok = 1;
    for (int i = 0; i < N; i++)
        if (mem[ADDR + i] != 0xAA)
            ok = 0;
    check(ok, "verify transfer writes nothing into memory");

    /* read transfer: memory -> buf */
    for (int i = 0; i < N; i++)
        mem[ADDR + i] = (uint8_t)(i ^ 0x5A);
    memset(buf, 0, sizeof(buf));
    program_ch2(2, N);
    tc = false;
    moved = dma_transfer(&pc.dma, &pc, 2, buf, N, false, &tc);
    check(moved == N, "read transfer moves the whole request");
    check(tc, "read transfer reaches terminal count");
    ok = 1;
    for (int i = 0; i < N; i++)
        if (buf[i] != (uint8_t)(i ^ 0x5A))
            ok = 0;
    check(ok, "read transfer fetches the bytes from memory");

    if (failures) {
        printf("\n%d check(s) FAILED\n", failures);
        return 1;
    }
    printf("\nall DMA transfer-type checks passed\n");
    return 0;
}
