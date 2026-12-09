/* loadall.c : conformance test for the 286 LOADALL (0F 05) instruction */

/*
 * The SingleStepTests 80286 corpus excludes LOADALL from its real-mode set and
 * has not published an unreal-mode set, so there are no reference vectors for
 * it. This test checks LOADALL against the documented iAPX 286 state-table
 * layout instead: it fills the 102-byte table at physical 0x800 with a distinct
 * value in every field, executes one LOADALL, and asserts each CPU field loaded
 * from the correct offset with the correct descriptor-cache format (base,
 * access, limit). A wrong offset or a swapped access/limit shows as a mismatch.
 *
 * It links the CPU core against a flat 16 MB memory with its own bus stubs, the
 * same approach as the SingleStepTests runner.
 */
#include "idealpc.h"
#include "cpu286.h"
#include <stdio.h>
#include <stdlib.h>

#define MEM_SIZE 0x1000000u
#define ADDR_MASK 0xFFFFFFu

static uint8_t *g_mem;

/* flat memory bus: the externs the CPU core links against */
uint8_t bus_read8(bus_t *bus, uint32_t addr)
{
	(void)bus;
	return g_mem[addr & ADDR_MASK];
}

uint16_t bus_read16(bus_t *bus, uint32_t addr)
{
	return (uint16_t)bus_read8(bus, addr) |
		   ((uint16_t)bus_read8(bus, addr + 1) << 8);
}

void bus_write8(bus_t *bus, uint32_t addr, uint8_t val)
{
	(void)bus;
	g_mem[addr & ADDR_MASK] = val;
}

void bus_write16(bus_t *bus, uint32_t addr, uint16_t val)
{
	bus_write8(bus, addr, (uint8_t)val);
	bus_write8(bus, addr + 1, (uint8_t)(val >> 8));
}

uint8_t bus_io_read8(idealpc_t *pc, uint16_t p) { (void)pc; (void)p; return 0xFF; }
uint16_t bus_io_read16(idealpc_t *pc, uint16_t p) { (void)pc; (void)p; return 0xFFFF; }
void bus_io_write8(idealpc_t *pc, uint16_t p, uint8_t v) { (void)pc; (void)p; (void)v; }
void bus_io_write16(idealpc_t *pc, uint16_t p, uint16_t v) { (void)pc; (void)p; (void)v; }
int pic_acknowledge(idealpc_t *pc) { (void)pc; return 0xFF; }

static void w16(uint32_t a, uint16_t v)
{
	g_mem[a] = v & 0xFF;
	g_mem[a + 1] = v >> 8;
}

static void wbase(uint32_t a, uint32_t base24)
{
	g_mem[a] = base24 & 0xFF;
	g_mem[a + 1] = (base24 >> 8) & 0xFF;
	g_mem[a + 2] = (base24 >> 16) & 0xFF;
}

/* one descriptor cache entry: base (3 bytes), access (1), limit (2) */
static void wcache(uint32_t a, uint32_t base, uint8_t access, uint16_t limit)
{
	wbase(a, base);
	g_mem[a + 3] = access;
	w16(a + 4, limit);
}

static int g_fail;

static void chk(const char *name, uint32_t got, uint32_t want)
{
	if (got == want) {
		printf("  OK   %-12s = %06X\n", name, got);
	} else {
		printf("  FAIL %-12s = %06X  (want %06X)\n", name, got, want);
		g_fail++;
	}
}

int main(void)
{
	g_mem = calloc(MEM_SIZE, 1);
	idealpc_t *pc = calloc(1, sizeof(*pc));
	if (!g_mem || !pc) {
		fprintf(stderr, "loadall: out of memory\n");
		return 2;
	}

	/* build the LOADALL state table at physical 0x800 */
	w16(0x806, 0xFFF0);                     /* MSW */
	w16(0x816, 0x1111);                     /* TR selector */
	w16(0x818, 0x0202);                     /* FLAGS */
	w16(0x81A, 0x3333);                     /* IP */
	w16(0x81C, 0x4444);                     /* LDT selector */
	w16(0x81E, 0x5555);                     /* DS selector */
	w16(0x820, 0x6666);                     /* SS selector */
	w16(0x822, 0x7777);                     /* CS selector */
	w16(0x824, 0x8888);                     /* ES selector */
	w16(0x826, 0x9999);                     /* DI */
	w16(0x828, 0xAAAA);                     /* SI */
	w16(0x82A, 0xBBBB);                     /* BP */
	w16(0x82C, 0xCCCC);                     /* SP */
	w16(0x82E, 0xDDDD);                     /* BX */
	w16(0x830, 0xEEEE);                     /* DX */
	w16(0x832, 0xFFFF);                     /* CX */
	w16(0x834, 0x0101);                     /* AX */
	wcache(0x836, 0x112233, 0x92, 0x4455);  /* ES descriptor cache */
	wcache(0x83C, 0x223344, 0x9B, 0x5566);  /* CS descriptor cache */
	wcache(0x842, 0x334455, 0x93, 0x6677);  /* SS descriptor cache */
	wcache(0x848, 0x445566, 0x93, 0x7788);  /* DS descriptor cache */
	wbase(0x84E, 0x556677);                 /* GDTR: base, byte 3 zero, limit */
	g_mem[0x851] = 0;
	w16(0x852, 0x8899);
	wcache(0x854, 0x667788, 0x82, 0x99AA);  /* LDT descriptor cache */
	wbase(0x85A, 0x778899);                 /* IDTR: base, byte 3 zero, limit */
	g_mem[0x85D] = 0;
	w16(0x85E, 0xAABB);
	wcache(0x860, 0x8899AA, 0x8B, 0xBBCC);  /* TSS descriptor cache */

	/* place LOADALL (0F 05) at 0000:0100 and point CS:IP at it */
	cpu286_t *cpu = &pc->cpu;
	cpu286_reset(cpu);
	cpu->msw = 0;                           /* real mode, CPL 0 */
	cpu->seg[SEG_CS].sel = 0x0000;
	cpu->seg[SEG_CS].base = 0x0000;
	cpu->seg[SEG_CS].limit = 0xFFFF;
	cpu->ip = 0x0100;
	cpu->halted = false;
	g_mem[0x100] = 0x0F;
	g_mem[0x101] = 0x05;

	cpu286_step(pc);                        /* execute the LOADALL */

	printf("286 LOADALL conformance (field offsets + descriptor cache format)\n");
	chk("MSW",       cpu->msw, 0xFFF0);
	chk("FLAGS",     cpu->flags, (uint16_t)(0x0202 | FLAGS_ALWAYS_ON));
	chk("IP",        cpu->ip, 0x3333);
	chk("AX",        cpu->ax, 0x0101);
	chk("CX",        cpu->cx, 0xFFFF);
	chk("DX",        cpu->dx, 0xEEEE);
	chk("BX",        cpu->bx, 0xDDDD);
	chk("SP",        cpu->sp, 0xCCCC);
	chk("BP",        cpu->bp, 0xBBBB);
	chk("SI",        cpu->si, 0xAAAA);
	chk("DI",        cpu->di, 0x9999);
	chk("CS.sel",    cpu->seg[SEG_CS].sel, 0x7777);
	chk("SS.sel",    cpu->seg[SEG_SS].sel, 0x6666);
	chk("DS.sel",    cpu->seg[SEG_DS].sel, 0x5555);
	chk("ES.sel",    cpu->seg[SEG_ES].sel, 0x8888);
	chk("TR.sel",    cpu->tr.sel, 0x1111);
	chk("LDT.sel",   cpu->ldtr.sel, 0x4444);
	chk("ES.base",   cpu->seg[SEG_ES].base, 0x112233);
	chk("ES.access", cpu->seg[SEG_ES].access, 0x92);
	chk("ES.limit",  cpu->seg[SEG_ES].limit, 0x4455);
	chk("CS.base",   cpu->seg[SEG_CS].base, 0x223344);
	chk("CS.access", cpu->seg[SEG_CS].access, 0x9B);
	chk("CS.limit",  cpu->seg[SEG_CS].limit, 0x5566);
	chk("SS.base",   cpu->seg[SEG_SS].base, 0x334455);
	chk("SS.access", cpu->seg[SEG_SS].access, 0x93);
	chk("SS.limit",  cpu->seg[SEG_SS].limit, 0x6677);
	chk("DS.base",   cpu->seg[SEG_DS].base, 0x445566);
	chk("DS.access", cpu->seg[SEG_DS].access, 0x93);
	chk("DS.limit",  cpu->seg[SEG_DS].limit, 0x7788);
	chk("GDTR.base", cpu->gdtr.base, 0x556677);
	chk("GDTR.limit",cpu->gdtr.limit, 0x8899);
	chk("LDT.base",  cpu->ldtr.base, 0x667788);
	chk("LDT.access",cpu->ldtr.access, 0x82);
	chk("LDT.limit", cpu->ldtr.limit, 0x99AA);
	chk("IDTR.base", cpu->idtr.base, 0x778899);
	chk("IDTR.limit",cpu->idtr.limit, 0xAABB);
	chk("TR.base",   cpu->tr.base, 0x8899AA);
	chk("TR.access", cpu->tr.access, 0x8B);
	chk("TR.limit",  cpu->tr.limit, 0xBBCC);

	printf("\n%s (%d field mismatches)\n", g_fail ? "FAIL" : "PASS", g_fail);
	free(pc);
	free(g_mem);
	return g_fail ? 1 : 0;
}
