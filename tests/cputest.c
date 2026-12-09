/* cputest.c : run SingleStepTests 80286 vectors against the idealpc CPU core
 *
 * Each MOO test gives an initial CPU and memory state, the instruction bytes,
 * and the expected final state. The runner backs the CPU with a flat 16 MB
 * memory (the stock bus caps RAM at 1 MB with video holes, which these tests do
 * not expect), loads the initial state, single-steps until the instruction
 * under test has run, and compares the final register and memory state.
 *
 * The test methodology appends a HALT after the instruction, so execution is
 * driven until the CPU halts. That lands on the HALT whether the instruction
 * fell through or vectored through an exception handler (whose code the test
 * seeds with a HALT), with IP at the NMI return address the reference captured.
 *
 * The vector corpus is not part of this tree. Point the runner at a directory
 * of .MOO or .MOO.gz files (see the `conformance` Makefile target).
 */
#include "idealpc.h"
#include "cpu286.h"
#include "moo.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>

#define MEM_SIZE 0x1000000u      /* 16 MB, full 286 address space */
#define ADDR_MASK 0xFFFFFFu
#define MAX_STEPS 64

static uint8_t *g_mem;

/* ---- flat memory bus: the externs cpu286.c links against ---- */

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

/* I/O is not exercised by the real-mode suite; reads float high. */
uint8_t bus_io_read8(idealpc_t *pc, uint16_t port) { (void)pc; (void)port; return 0xFF; }
uint16_t bus_io_read16(idealpc_t *pc, uint16_t port) { (void)pc; (void)port; return 0xFFFF; }
void bus_io_write8(idealpc_t *pc, uint16_t port, uint8_t val) { (void)pc; (void)port; (void)val; }
void bus_io_write16(idealpc_t *pc, uint16_t port, uint16_t val) { (void)pc; (void)port; (void)val; }

int pic_acknowledge(idealpc_t *pc) { (void)pc; return 0xFF; }

/* ---- state setup and comparison ---- */

static void set_seg(cpu286_t *cpu, int seg, uint16_t sel, uint8_t access)
{
	cpu->seg[seg].sel = sel;
	cpu->seg[seg].base = (uint32_t)sel << 4;
	cpu->seg[seg].limit = 0xFFFF;
	cpu->seg[seg].access = access;
}

static void load_initial(idealpc_t *pc, const moo_test_t *t)
{
	const moo_state_t *in = &t->initial;
	for (int i = 0; i < in->ram_count; i++)
		g_mem[in->ram[i].addr & ADDR_MASK] = in->ram[i].val;

	cpu286_t *cpu = &pc->cpu;
	cpu286_reset(cpu);

	cpu->ax = in->regs[MOO_AX];
	cpu->bx = in->regs[MOO_BX];
	cpu->cx = in->regs[MOO_CX];
	cpu->dx = in->regs[MOO_DX];
	cpu->sp = in->regs[MOO_SP];
	cpu->bp = in->regs[MOO_BP];
	cpu->si = in->regs[MOO_SI];
	cpu->di = in->regs[MOO_DI];
	cpu->ip = in->regs[MOO_IP];
	cpu->flags = in->regs[MOO_FLAGS] | FLAGS_ALWAYS_ON;

	set_seg(cpu, SEG_CS, in->regs[MOO_CS], 0x9B);
	set_seg(cpu, SEG_SS, in->regs[MOO_SS], 0x93);
	set_seg(cpu, SEG_DS, in->regs[MOO_DS], 0x93);
	set_seg(cpu, SEG_ES, in->regs[MOO_ES], 0x93);

	cpu->halted = false;
	cpu->irq_pending = false;
	cpu->trap_after = 0;
	cpu->seg_override = SEG_NONE;
	cpu->rep_mode = 0;
	cpu->msw = 0;               /* real mode */
}

/* Compare one 16-bit register; append a note on mismatch. Returns 1 on diff. */
static int cmp_reg(char *buf, size_t sz, size_t *len, const char *name,
				   uint16_t got, uint16_t want)
{
	if (got == want)
		return 0;
	*len += snprintf(buf + *len, *len < sz ? sz - *len : 0,
					 " %s=%04X!=%04X", name, got, want);
	return 1;
}

/* The final state is a delta: a register absent from the FINA bitmask is
 * unchanged, so its expected value is the initial one. */
static uint16_t want_reg(const moo_test_t *t, int r)
{
	if (t->final.present & (1u << r))
		return t->final.regs[r];
	return t->initial.regs[r];
}

/* When g_ignore_flags is set, the flags register and the two memory bytes of a
 * flags word pushed by an exception are excluded from comparison. This isolates
 * real result bugs from undefined-flag mismatches (DIV/MUL leave flags
 * officially undefined). */
static int g_ignore_flags;

/* Returns number of mismatches; fills detail with a short description. */
static int compare_final(idealpc_t *pc, const moo_test_t *t,
						 char *detail, size_t sz)
{
	const moo_state_t *f = &t->final;
	cpu286_t *cpu = &pc->cpu;
	size_t len = 0;
	int diffs = 0;
	detail[0] = 0;

	diffs += cmp_reg(detail, sz, &len, "ax", cpu->ax, want_reg(t, MOO_AX));
	diffs += cmp_reg(detail, sz, &len, "bx", cpu->bx, want_reg(t, MOO_BX));
	diffs += cmp_reg(detail, sz, &len, "cx", cpu->cx, want_reg(t, MOO_CX));
	diffs += cmp_reg(detail, sz, &len, "dx", cpu->dx, want_reg(t, MOO_DX));
	diffs += cmp_reg(detail, sz, &len, "sp", cpu->sp, want_reg(t, MOO_SP));
	diffs += cmp_reg(detail, sz, &len, "bp", cpu->bp, want_reg(t, MOO_BP));
	diffs += cmp_reg(detail, sz, &len, "si", cpu->si, want_reg(t, MOO_SI));
	diffs += cmp_reg(detail, sz, &len, "di", cpu->di, want_reg(t, MOO_DI));
	diffs += cmp_reg(detail, sz, &len, "ip", cpu->ip, want_reg(t, MOO_IP));
	diffs += cmp_reg(detail, sz, &len, "cs", cpu->seg[SEG_CS].sel, want_reg(t, MOO_CS));
	diffs += cmp_reg(detail, sz, &len, "ss", cpu->seg[SEG_SS].sel, want_reg(t, MOO_SS));
	diffs += cmp_reg(detail, sz, &len, "ds", cpu->seg[SEG_DS].sel, want_reg(t, MOO_DS));
	diffs += cmp_reg(detail, sz, &len, "es", cpu->seg[SEG_ES].sel, want_reg(t, MOO_ES));
	if (!g_ignore_flags)
		diffs += cmp_reg(detail, sz, &len, "fl", cpu->flags,
						 want_reg(t, MOO_FLAGS) | FLAGS_ALWAYS_ON);

	for (int i = 0; i < f->ram_count; i++) {
		uint32_t a = f->ram[i].addr;
		if (g_ignore_flags && t->has_exc &&
			(a == t->exc_flag_addr || a == t->exc_flag_addr + 1))
			continue;               /* pushed flags word */
		uint8_t got = g_mem[a & ADDR_MASK];
		if (got != f->ram[i].val) {
			len += snprintf(detail + len, len < sz ? sz - len : 0,
							" m[%06X]=%02X!=%02X", a, got, f->ram[i].val);
			diffs++;
		}
	}
	return diffs;
}

static const char *regname[MOO_NREGS] = {
	"ax","bx","cx","dx","cs","ss","ds","es","sp","bp","si","di","ip","fl"
};

static void dump_state(const char *tag, const moo_state_t *s)
{
	printf("  %s regs:", tag);
	for (int i = 0; i < MOO_NREGS; i++)
		if (s->present & (1u << i))
			printf(" %s=%04X", regname[i], s->regs[i]);
	printf("\n  %s ram:", tag);
	for (int i = 0; i < s->ram_count; i++)
		printf(" [%06X]=%02X", s->ram[i].addr, s->ram[i].val);
	printf("\n");
}

static void dump_test(const moo_test_t *t)
{
	printf("test %d: %s  bytes=", t->idx, t->name);
	for (int b = 0; b < t->nbytes; b++)
		printf("%02X", t->bytes[b]);
	printf("\n");
	if (t->has_exc)
		printf("  EXC #%d flag_addr=%06X\n", t->exc_num, t->exc_flag_addr);
	dump_state("init ", &t->initial);
	dump_state("final", &t->final);
}

static bool is_io_opcode(uint8_t op)
{
	return (op >= 0xE4 && op <= 0xE7) || (op >= 0xEC && op <= 0xEF);
}

/* ---- per-file run ---- */

typedef struct {
	int total, pass, fail, io_skip;
} stats_t;

static void run_file(idealpc_t *pc, const char *path, stats_t *st, int verbose)
{
	moo_file_t mf;
	if (moo_load(path, &mf) != 0) {
		fprintf(stderr, "cputest: cannot load %s\n", path);
		return;
	}

	int fail = 0, pass = 0, ioskip = 0, shown = 0;
	for (int i = 0; i < mf.count; i++) {
		moo_test_t *t = &mf.tests[i];
		if (t->nbytes > 0 && is_io_opcode(t->bytes[0])) {
			ioskip++;
			continue;
		}

		load_initial(pc, t);
		cpu286_t *cpu = &pc->cpu;
		for (int s = 0; s < MAX_STEPS && !cpu->halted; s++)
			cpu286_step(pc);

		char detail[256];
		int diffs = compare_final(pc, t, detail, sizeof(detail));
		if (diffs == 0) {
			pass++;
		} else {
			fail++;
			if (verbose && shown < 4) {
				printf("    FAIL [%d] %-24s bytes=", t->idx, t->name);
				for (int b = 0; b < t->nbytes; b++)
					printf("%02X", t->bytes[b]);
				printf("%s\n", detail);
				shown++;
			}
		}
	}

	const char *base = strrchr(path, '/');
	base = base ? base + 1 : path;
	if (fail || verbose)
		printf("  %-14s %d/%d pass\n", base, pass, pass + fail);
	st->total += pass + fail;
	st->pass += pass;
	st->fail += fail;
	st->io_skip += ioskip;
	moo_free(&mf);
}

static int has_suffix(const char *s, const char *suf)
{
	size_t ls = strlen(s), lf = strlen(suf);
	return ls >= lf && strcmp(s + ls - lf, suf) == 0;
}

int main(int argc, char **argv)
{
	int verbose = 0, dump_idx = -1;
	const char *target = NULL;
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "-v") == 0)
			verbose = 1;
		else if (strcmp(argv[i], "-F") == 0)
			g_ignore_flags = 1;     /* ignore flags: show result-only bugs */
		else if (strcmp(argv[i], "-d") == 0 && i + 1 < argc)
			dump_idx = atoi(argv[++i]);
		else
			target = argv[i];
	}
	if (!target) {
		fprintf(stderr, "usage: %s [-v] [-F] [-d idx] <file.MOO.gz | dir>\n",
				argv[0]);
		return 2;
	}

	if (dump_idx >= 0) {
		moo_file_t mf;
		if (moo_load(target, &mf) != 0)
			return 1;
		for (int i = 0; i < mf.count; i++)
			if (mf.tests[i].idx == dump_idx)
				dump_test(&mf.tests[i]);
		moo_free(&mf);
		return 0;
	}

	g_mem = malloc(MEM_SIZE);
	if (!g_mem) {
		fprintf(stderr, "cputest: out of memory\n");
		return 1;
	}

	idealpc_t *pc = calloc(1, sizeof(*pc));
	if (!pc) {
		fprintf(stderr, "cputest: out of memory\n");
		return 1;
	}

	stats_t st = {0};

	DIR *d = opendir(target);
	if (d) {
		/* collect and sort entries for stable hex order */
		char **names = NULL;
		int n = 0, cap = 0;
		struct dirent *de;
		while ((de = readdir(d))) {
			if (!has_suffix(de->d_name, ".MOO.gz") &&
				!has_suffix(de->d_name, ".MOO"))
				continue;
			if (n == cap) {
				cap = cap ? cap * 2 : 64;
				names = realloc(names, cap * sizeof(*names));
			}
			names[n++] = strdup(de->d_name);
		}
		closedir(d);
		for (int i = 0; i < n; i++)
			for (int j = i + 1; j < n; j++)
				if (strcmp(names[i], names[j]) > 0) {
					char *tmp = names[i];
					names[i] = names[j];
					names[j] = tmp;
				}
		for (int i = 0; i < n; i++) {
			char path[1024];
			snprintf(path, sizeof(path), "%s/%s", target, names[i]);
			run_file(pc, path, &st, verbose);
			free(names[i]);
		}
		free(names);
	} else {
		run_file(pc, target, &st, verbose);
	}

	printf("\nTOTAL %d/%d pass, %d fail, %d io-skipped\n",
		   st.pass, st.total, st.fail, st.io_skip);

	free(pc);
	free(g_mem);
	return st.fail ? 1 : 0;
}
