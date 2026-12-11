/* strfault.c : segment-limit fault restart tests for the 286 core */

/*
 * These tests drive cpu286_step() directly, with no BIOS or devices, to check
 * what a memory access that crosses a segment limit leaves behind. On the 286
 * such an access raises a fault (#GP, or #SS on the stack segment), and the
 * fault is restartable: the pushed return address is the faulting instruction's
 * own, and the handler's IRET re-executes it. For the restart to redo the right
 * work, the registers the instruction uses to address memory (SI, DI) and the
 * REP count (CX) must still point at the element that faulted, not past it.
 *
 * MOVSW at the top of a segment is the simplest case that trips the limit: the
 * destination word at offset FFFFh needs bytes FFFFh and 10000h, and the second
 * byte is outside the 64 KB real-mode segment. CMPSW adds the two-operand case
 * (a fault on the source must not have advanced the destination), and INSB adds
 * the port side: INS reads the port before the memory write, so a faulting
 * write makes the restart re-read the port rather than resume.
 *
 * It links cpu286.c against a flat memory bus with its own device stubs, the
 * same approach as loadall.c and the SingleStepTests runner, so no bus, chipset,
 * or SDL is needed. Build and run with `make strfaulttest`.
 */

#include "idealpc.h"
#include "cpu286.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <signal.h>
#include <sys/wait.h>

#define GP_VECTOR	13		/* #GP, raised by a segment-limit violation */
#define MEM_SIZE	0x100000u	/* 1 MB: the real-mode address space */
#define ADDR_MASK	0xFFFFFu

/*
 * Flat memory bus and minimal device stubs, the same self-contained approach as
 * loadall.c and the SingleStepTests runner: the test links cpu286.c alone, with
 * no bus, chipset, or SDL. g_mem stands in for guest RAM; the I/O read counts
 * its calls so the INSB restart can show the port being re-read; pic_acknowledge
 * hands out one queued vector so the protected-mode IRQ test can drive an IRQ.
 */
static uint8_t g_mem[MEM_SIZE];
static int g_port_reads;	/* bus_io_read8 calls, inspected by the INSB test */
static int g_next_vec = -1;	/* vector pic_acknowledge hands out, once */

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

/* Every port read returns the next value in sequence, so a repeated read (a
 * string op restarted after a memory fault) shows up both in the count and in
 * the byte finally stored. */
uint8_t bus_io_read8(idealpc_t *pc, uint16_t port)
{
	(void)pc;
	(void)port;
	return (uint8_t)++g_port_reads;
}
uint16_t bus_io_read16(idealpc_t *pc, uint16_t port) { (void)pc; (void)port; return 0xFFFF; }
void bus_io_write8(idealpc_t *pc, uint16_t port, uint8_t v) { (void)pc; (void)port; (void)v; }
void bus_io_write16(idealpc_t *pc, uint16_t port, uint16_t v) { (void)pc; (void)port; (void)v; }

/* Hand out the queued vector once, then report no interrupt pending. */
int pic_acknowledge(idealpc_t *pc)
{
	(void)pc;
	int v = g_next_vec;
	g_next_vec = -1;
	return v;
}

static int failures;

static void
check(const char *label, unsigned long got, unsigned long want)
{
	int ok = (got == want);
	printf("  %-28s got %#06lx  want %#06lx  %s\n",
		label, got, want, ok ? "ok" : "FAIL");
	if (!ok)
		failures++;
}

/* Point a real-mode segment register at paragraph `sel`. */
static void
set_rmseg(idealpc_t *pc, int seg, uint16_t sel)
{
	pc->cpu.seg[seg].sel = sel;
	pc->cpu.seg[seg].base = (uint32_t)sel << 4;
	pc->cpu.seg[seg].limit = 0xFFFF;
	pc->cpu.seg[seg].access = 0x93;
}

/* Common real-mode setup: CS/SS, a #GP gate in the IVT, and a clean CPU. */
static void
reset_machine(idealpc_t *pc)
{
	cpu286_init(&pc->cpu);
	pc->cpu.msw = 0;		/* real mode */
	set_rmseg(pc, SEG_CS, 0x1000);
	set_rmseg(pc, SEG_SS, 0x3000);
	pc->cpu.sp = 0x0100;
	pc->cpu.flags = FLAGS_ALWAYS_ON;	/* DF clear, so string ops count up */

	/* IVT entry 13 -> 1000:0080 (never executed; just a valid target). */
	bus_write16(&pc->bus, GP_VECTOR * 4, 0x0080);
	bus_write16(&pc->bus, GP_VECTOR * 4 + 2, 0x1000);
}

/* True once a fault has been delivered through the vector-13 gate. */
static int
took_gp(idealpc_t *pc)
{
	return pc->cpu.seg[SEG_CS].sel == 0x1000 && pc->cpu.ip == 0x0080;
}

/* Return address pushed by the fault (the lowest word of the frame). */
static uint16_t
pushed_ip(idealpc_t *pc)
{
	return bus_read16(&pc->bus, pc->cpu.seg[SEG_SS].base + pc->cpu.sp);
}

/*
 * A single MOVSW whose destination word sits at ES offset FFFFh. The write
 * faults on the segment limit. SI and DI must be unchanged so the restart
 * copies the same element to the same place.
 */
static void
test_single_movsw_boundary(idealpc_t *pc)
{
	printf("single MOVSW with DI=FFFFh (destination crosses the limit)\n");
	reset_machine(pc);

	bus_write8(&pc->bus, 0x10000, 0xA5);	/* MOVSW at CS:0000 */
	pc->cpu.ip = 0x0000;

	set_rmseg(pc, SEG_DS, 0x2000);
	pc->cpu.si = 0x0000;
	bus_write16(&pc->bus, 0x20000, 0x1234);	/* source word DS:SI */

	set_rmseg(pc, SEG_ES, 0x0000);
	pc->cpu.di = 0xFFFF;			/* destination at ES:FFFFh */
	bus_write8(&pc->bus, 0xFFFF, 0xAA);	/* sentinel: a write turns it 34h */

	cpu286_step(pc);

	check("fault delivered (#GP)", took_gp(pc), 1);
	check("pushed return IP", pushed_ip(pc), 0x0000);
	check("SI after fault", pc->cpu.si, 0x0000);
	check("DI after fault", pc->cpu.di, 0xFFFF);
	check("destination untouched", bus_read8(&pc->bus, 0xFFFF), 0xAA);
}

/*
 * REP MOVSW copying three words with the destination starting at FFFDh. The
 * first word fits (FFFDh..FFFEh); the second needs offset FFFFh and faults.
 * One element is done, so CX must read 2 and SI/DI must point at the element
 * that faulted, so the restart retries it rather than skipping to the third.
 */
static void
test_rep_movsw_boundary(idealpc_t *pc)
{
	printf("REP MOVSW, CX=3, DI=FFFDh (2nd word crosses the limit)\n");
	reset_machine(pc);

	bus_write8(&pc->bus, 0x10010, 0xF3);	/* REP */
	bus_write8(&pc->bus, 0x10011, 0xA5);	/* MOVSW */
	pc->cpu.ip = 0x0010;
	pc->cpu.cx = 3;

	set_rmseg(pc, SEG_DS, 0x4000);
	pc->cpu.si = 0x0000;
	bus_write16(&pc->bus, 0x40000, 0x1111);
	bus_write16(&pc->bus, 0x40002, 0x2222);
	bus_write16(&pc->bus, 0x40004, 0x3333);

	set_rmseg(pc, SEG_ES, 0x0000);
	pc->cpu.di = 0xFFFD;

	cpu286_step(pc);

	check("fault delivered (#GP)", took_gp(pc), 1);
	check("pushed return IP", pushed_ip(pc), 0x0010);
	check("first word copied", bus_read16(&pc->bus, 0xFFFD), 0x1111);
	check("CX after fault", pc->cpu.cx, 2);
	check("SI after fault", pc->cpu.si, 0x0002);
	check("DI after fault", pc->cpu.di, 0xFFFF);
}

/*
 * A single CMPSW whose destination word (ES:DI, read first on the 286) sits at
 * offset FFFFh. That first read faults, so neither pointer may move and no
 * compare may have run.
 */
static void
test_cmpsw_dest_boundary(idealpc_t *pc)
{
	printf("single CMPSW with DI=FFFFh (destination read crosses the limit)\n");
	reset_machine(pc);

	bus_write8(&pc->bus, 0x10000, 0xA7);	/* CMPSW at CS:0000 */
	pc->cpu.ip = 0x0000;

	set_rmseg(pc, SEG_DS, 0x2000);
	pc->cpu.si = 0x0004;			/* a safe source offset */
	bus_write16(&pc->bus, 0x20004, 0x1234);

	set_rmseg(pc, SEG_ES, 0x0000);
	pc->cpu.di = 0xFFFF;			/* destination at ES:FFFFh */

	cpu286_step(pc);

	check("fault delivered (#GP)", took_gp(pc), 1);
	check("pushed return IP", pushed_ip(pc), 0x0000);
	check("SI after fault", pc->cpu.si, 0x0004);
	check("DI after fault", pc->cpu.di, 0xFFFF);
	check("flags untouched", pc->cpu.flags, FLAGS_ALWAYS_ON);
}

/*
 * A single CMPSW whose destination (ES:DI) is in range but whose source word
 * (DS:SI) sits at offset FFFFh. The 286 reads the destination first, so that
 * read succeeds; then the source read faults. The successful destination read
 * must NOT advance DI: a fault on the second operand has to leave both pointers
 * on the element so the restart redoes the whole compare. This is the case that
 * would break if a pointer were committed right after its own read.
 */
static void
test_cmpsw_source_boundary(idealpc_t *pc)
{
	printf("single CMPSW with SI=FFFFh (source read crosses the limit, "
		"destination in range)\n");
	reset_machine(pc);

	bus_write8(&pc->bus, 0x10000, 0xA7);	/* CMPSW at CS:0000 */
	pc->cpu.ip = 0x0000;

	set_rmseg(pc, SEG_DS, 0x2000);
	pc->cpu.si = 0xFFFF;			/* source at DS:FFFFh -> faults */

	set_rmseg(pc, SEG_ES, 0x0000);
	pc->cpu.di = 0x0010;			/* destination in range */
	bus_write16(&pc->bus, 0x0010, 0x55AA);	/* read first, successfully */

	cpu286_step(pc);

	check("fault delivered (#GP)", took_gp(pc), 1);
	check("pushed return IP", pushed_ip(pc), 0x0000);
	check("SI after fault", pc->cpu.si, 0xFFFF);
	check("DI after fault (not advanced)", pc->cpu.di, 0x0010);
	check("flags untouched", pc->cpu.flags, FLAGS_ALWAYS_ON);
}

/*
 * REPE CMPSW, CX=3, comparing equal words with the destination starting at
 * FFFDh. Element 0 (dest FFFDh..FFFEh) fits and compares equal, so REPE keeps
 * going; element 1 reads the destination at FFFFh and faults. One element is
 * done, so CX must read 2 and SI/DI point at the faulting element, and ZF must
 * still carry the equal result from element 0.
 */
static void
test_rep_cmpsw_boundary(idealpc_t *pc)
{
	printf("REPE CMPSW, CX=3, DI=FFFDh (2nd dest read crosses the limit)\n");
	reset_machine(pc);

	bus_write8(&pc->bus, 0x10000, 0xF3);	/* REP(E) */
	bus_write8(&pc->bus, 0x10001, 0xA7);	/* CMPSW */
	pc->cpu.ip = 0x0000;
	pc->cpu.cx = 3;

	set_rmseg(pc, SEG_DS, 0x2000);
	pc->cpu.si = 0x0000;
	bus_write16(&pc->bus, 0x20000, 0x1111);	/* source word 0 */

	set_rmseg(pc, SEG_ES, 0x0000);
	pc->cpu.di = 0xFFFD;
	bus_write16(&pc->bus, 0xFFFD, 0x1111);	/* dest word 0: equal -> ZF=1 */

	cpu286_step(pc);

	check("fault delivered (#GP)", took_gp(pc), 1);
	check("pushed return IP", pushed_ip(pc), 0x0000);
	check("CX after fault", pc->cpu.cx, 2);
	check("SI after fault", pc->cpu.si, 0x0002);
	check("DI after fault", pc->cpu.di, 0xFFFF);
	check("ZF set from element 0", (pc->cpu.flags & FLAG_ZF) != 0, 1);
}

/*
 * INSB in protected mode whose destination byte (ES:DI) lies past the ES limit.
 * INS reads the port first, then writes memory; the write faults on the limit.
 * The 286 restarts the whole instruction, so the port is read AGAIN on the
 * retry and the first byte read is lost. This checks two things:
 *   - the fault leaves DI unchanged and writes nothing, so the instruction is
 *     restartable at the register level; and
 *   - re-executing it (as the handler's IRET would) reads the port a second
 *     time, the documented INS/OUTS replay rather than a resumed copy.
 * A byte write never trips a real-mode limit, so this case needs protected mode
 * with a short ES limit.
 */
static void
test_insb_pm_fault_replay(idealpc_t *pc)
{
	printf("INSB in PM with DI past the ES limit "
		"(memory write faults; port is re-read on restart)\n");
	cpu286_init(&pc->cpu);
	g_port_reads = 0;

	pc->cpu.msw = MSW_PE;
	pc->cpu.flags = FLAGS_ALWAYS_ON;	/* DF clear; CPL 0 <= IOPL 0 */
	pc->cpu.dx = 0x0300;			/* port to read */

	/* CS: ring-0 code at 10000h via GDT selector 0008h. */
	pc->cpu.seg[SEG_CS].sel = 0x0008;
	pc->cpu.seg[SEG_CS].base = 0x10000;
	pc->cpu.seg[SEG_CS].limit = 0xFFFF;
	pc->cpu.seg[SEG_CS].access = 0x9A;
	pc->cpu.ip = 0x0000;
	bus_write8(&pc->bus, 0x10000, 0x6C);	/* INSB */

	/* SS: writable stack RAM for the fault frame. */
	pc->cpu.seg[SEG_SS].base = 0x50000;
	pc->cpu.seg[SEG_SS].limit = 0xFFFF;
	pc->cpu.seg[SEG_SS].access = 0x92;
	pc->cpu.sp = 0x0100;

	/* ES: writable data, limit 0 -> only offset 0 is valid, so DI=1 faults. */
	pc->cpu.seg[SEG_ES].base = 0x60000;
	pc->cpu.seg[SEG_ES].limit = 0x0000;
	pc->cpu.seg[SEG_ES].access = 0x92;
	pc->cpu.di = 0x0001;

	/* GDT[1] (sel 0008h): present ring-0 code, base 10000h. */
	pc->cpu.gdtr.base = 0x2000;
	pc->cpu.gdtr.limit = 0x000F;
	bus_write16(&pc->bus, 0x2008, 0xFFFF);		/* limit */
	bus_write16(&pc->bus, 0x200A, 0x0000);		/* base 15:0 */
	bus_write8(&pc->bus, 0x200C, 0x01);		/* base 23:16 */
	bus_write8(&pc->bus, 0x200D, 0x9A);		/* P, code, exec/read */

	/* IDT with a valid #GP gate (INT 0Dh) through sel 0008h. */
	pc->cpu.idtr.base = 0x3000;
	pc->cpu.idtr.limit = 0x00FF;
	bus_write16(&pc->bus, 0x3000 + 13 * 8, 0x0100);		/* offset */
	bus_write16(&pc->bus, 0x3000 + 13 * 8 + 2, 0x0008);	/* good sel */
	bus_write8(&pc->bus, 0x3000 + 13 * 8 + 5, 0x8E);	/* P, int gate */

	cpu286_step(pc);	/* port read #1, then the write faults */

	int faulted = pc->cpu.seg[SEG_CS].sel == 0x0008 && pc->cpu.ip == 0x0100;
	check("fault delivered (#GP)", faulted, 1);
	check("port read once so far", g_port_reads, 1);
	check("DI after fault (unchanged)", pc->cpu.di, 0x0001);
	check("nothing written yet", bus_read8(&pc->bus, 0x60001), 0x00);

	/* The handler fixes the fault (widen ES) and returns to the instruction. */
	pc->cpu.seg[SEG_ES].limit = 0xFFFF;
	pc->cpu.seg[SEG_CS].sel = 0x0008;
	pc->cpu.seg[SEG_CS].base = 0x10000;
	pc->cpu.seg[SEG_CS].limit = 0xFFFF;
	pc->cpu.seg[SEG_CS].access = 0x9A;
	pc->cpu.ip = 0x0000;

	cpu286_step(pc);	/* port read #2, then the write succeeds */

	check("port re-read on restart", g_port_reads, 2);
	check("stored byte is the 2nd read", bus_read8(&pc->bus, 0x60001), 0x02);
	check("DI advanced after success", pc->cpu.di, 0x0002);
}

/*
 * Run one harmless step buried in a deep recursion, so the setjmp frame it
 * arms inside cpu286_step() sits far below the stack where the faulting step
 * will run, then unwind fully. This frame is a trap for a regression: if the
 * interrupt delivery ever moves back above the step's own setjmp arm, a fault
 * during it would longjmp into this returned frame, and its epilogue would read
 * a clobbered return address and canary and abort. With the delivery inside the
 * armed window the frame is never revisited.
 */
static void
arm_stale_env(idealpc_t *pc, int depth)
{
	volatile char pad[256];	/* keep a real frame; block tail-call folding */
	pad[0] = (char)depth;
	if (depth > 0) {
		arm_stale_env(pc, depth - 1);
		return;
	}
	pc->cpu.msw = 0;
	set_rmseg(pc, SEG_CS, 0x1000);
	bus_write8(&pc->bus, 0x10000, 0x90);	/* NOP */
	pc->cpu.ip = 0x0000;
	cpu286_step(pc);
	(void)pad;
}

/*
 * A pending hardware IRQ is delivered near the top of cpu286_step(). In
 * protected mode the delivery walks the IDT gate, and a gate whose target
 * selector is not a valid code segment makes the core raise a nested #GP
 * through raise_pm_fault, which longjmps to g_fault_env. The regression this
 * guards against is delivering the interrupt before the step arms its own
 * setjmp: then g_fault_env still holds the previous step's frame, which has
 * already returned, and the jump lands in dead stack (undefined behavior).
 *
 * The scenario runs in a child process with a watchdog alarm. The #GP (vector
 * 13) gate here is valid, so a core that delivers the fault on a live frame
 * runs the nested #GP to its handler and the child exits cleanly. If the
 * delivery regresses above the setjmp arm, the longjmp into the returned frame
 * (armed deep by arm_stale_env) trips a stack canary or a sanitizer and the
 * child aborts; the crash stays contained in the child.
 */
static void
test_pm_irq_bad_gate(idealpc_t *pc)
{
	printf("PM hardware IRQ through a bad IDT gate "
		"(fault during delivery must stay on a live frame)\n");

	fflush(NULL);
	pid_t pid = fork();
	if (pid < 0) {
		perror("fork");
		failures++;
		return;
	}

	if (pid == 0) {
		alarm(5);		/* bound an infinite fault loop */

		cpu286_init(&pc->cpu);

		/* Leave g_fault_env pointing at a cpu286_step frame that has since
		 * returned, armed deep below the stack the faulting step uses. */
		arm_stale_env(pc, 64);

		/*
		 * Protected mode. GDT selector 0008h is a valid ring-0 code
		 * segment. The IDT's IRQ0 gate (INT 08h) names selector 0010h,
		 * which lies outside the GDT, so delivering the IRQ raises a
		 * nested #GP. Vector 13 (#GP) has a valid gate through 0008h, and
		 * SS points at writable RAM, so the nested #GP is itself
		 * deliverable: correct handling ends at the #GP handler and the
		 * child exits cleanly. Only a jump through the dead setjmp frame
		 * misbehaves.
		 */
		pc->cpu.msw = MSW_PE;
		pc->cpu.seg[SEG_CS].sel = 0x0008;	/* CPL 0 */
		pc->cpu.seg[SEG_CS].base = 0x10000;
		pc->cpu.seg[SEG_CS].limit = 0xFFFF;
		pc->cpu.seg[SEG_CS].access = 0x9A;
		pc->cpu.seg[SEG_SS].base = 0x50000;	/* writable stack RAM */
		pc->cpu.seg[SEG_SS].limit = 0xFFFF;
		pc->cpu.seg[SEG_SS].access = 0x92;
		pc->cpu.sp = 0x0100;

		pc->cpu.gdtr.base = 0x2000;
		pc->cpu.gdtr.limit = 0x000F;		/* room for 2 descriptors */
		/* GDT[1] (sel 0008h): present ring-0 code, base 10000h. */
		bus_write16(&pc->bus, 0x2008, 0xFFFF);		/* limit */
		bus_write16(&pc->bus, 0x200A, 0x0000);		/* base 15:0 */
		bus_write8(&pc->bus, 0x200C, 0x01);		/* base 23:16 */
		bus_write8(&pc->bus, 0x200D, 0x9A);		/* P, code, exec/read */

		pc->cpu.idtr.base = 0x3000;
		pc->cpu.idtr.limit = 0x00FF;
		/* IRQ0 gate (INT 08h): present interrupt gate, target outside GDT. */
		bus_write16(&pc->bus, 0x3000 + 8 * 8, 0x0000);		/* offset */
		bus_write16(&pc->bus, 0x3000 + 8 * 8 + 2, 0x0010);	/* bad sel */
		bus_write8(&pc->bus, 0x3000 + 8 * 8 + 5, 0x86);		/* P,int gate */
		/* #GP gate (INT 0Dh): present interrupt gate through sel 0008h. */
		bus_write16(&pc->bus, 0x3000 + 13 * 8, 0x0100);		/* offset */
		bus_write16(&pc->bus, 0x3000 + 13 * 8 + 2, 0x0008);	/* good sel */
		bus_write8(&pc->bus, 0x3000 + 13 * 8 + 5, 0x8E);	/* P,int gate */

		/* Queue vector 08h (IRQ0) for pic_acknowledge and arm the IRQ. */
		pc->cpu.flags |= FLAG_IF;
		g_next_vec = 0x08;
		pc->cpu.irq_pending = true;

		cpu286_step(pc);	/* delivers the IRQ inside the armed window */

		_exit(0);		/* reached only without a dead-frame jump */
	}

	int status = 0;
	waitpid(pid, &status, 0);

	if (WIFSIGNALED(status))
		printf("  child killed by signal %d (%s)\n", WTERMSIG(status),
			WTERMSIG(status) == SIGALRM ? "hang" : "crash");
	int clean = WIFEXITED(status) && WEXITSTATUS(status) == 0;
	check("IRQ delivery stays on a live frame", clean, 1);
}

int
main(void)
{
	static idealpc_t pc;

	memset(&pc, 0, sizeof pc);

	test_single_movsw_boundary(&pc);
	printf("\n");
	test_rep_movsw_boundary(&pc);
	printf("\n");
	test_cmpsw_dest_boundary(&pc);
	printf("\n");
	test_cmpsw_source_boundary(&pc);
	printf("\n");
	test_rep_cmpsw_boundary(&pc);
	printf("\n");
	test_insb_pm_fault_replay(&pc);
	printf("\n");
	test_pm_irq_bad_gate(&pc);

	if (failures) {
		printf("\n%d check(s) FAILED\n", failures);
		return 1;
	}
	printf("\nall string-op segment-fault restart checks passed\n");
	return 0;
}
