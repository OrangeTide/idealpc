/* machine.c - construct and run the idealpc machine */
#include "idealpc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int idealpc_init(idealpc_t *pc, int ram_kb, int ext_kb)
{
    memset(pc, 0, sizeof(*pc));
    pc->ram_kb = ram_kb;
    pc->ext_kb = ext_kb;
    pc->turbo = 1;              /* default to 20 MHz; turbo key drops to 6 MHz */

    if (bus_init(&pc->bus, ram_kb, ext_kb) != 0)
        return -1;

    cpu286_init(&pc->cpu);
    pic_init(&pc->pic, pc);
    pit_init(&pc->pit, pc);
    i8042_init(&pc->kbc, pc);
    sysctl_init(pc);
    cmos_init(&pc->cmos, pc);
    dma_init(&pc->dma, pc);
    fdc_init(&pc->fdc, pc);
    hdc_init(&pc->hdc, pc);
    hostfs_init(&pc->hostfs, pc);
    uart_init(&pc->com[0], pc, 0x3F8, 4);   /* COM1, IRQ4 */
    uart_init(&pc->com[1], pc, 0x2F8, 3);   /* COM2, IRQ3 */
    mouse_init(&pc->mouse, pc, &pc->com[0]);
    gameport_init(&pc->gameport, pc, 0x201);
    /* LPT3 at 3BCh lives inside the mono adapter's 3B0h-3BFh block; it is
     * registered here, before the display claims that block, so its three
     * printer registers take precedence over the card for those ports. */
    lpt_init(&pc->lpt[0], pc, 0x378, 7);    /* LPT1, IRQ7 */
    lpt_init(&pc->lpt[1], pc, 0x278, 5);    /* LPT2, IRQ5 */
    lpt_init(&pc->lpt[2], pc, 0x3BC, 7);    /* LPT3 (mono card printer port) */
    pc->lpt[0].dac_host = true;             /* the Covox/Disney DAC sits on LPT1 */
    return 0;
}

void idealpc_cleanup(idealpc_t *pc)
{
    for (int i = 0; i < FDC_MAX_DRIVES; i++)
        free(pc->fdc.drive[i].data);
    cmos_flush(&pc->cmos);
    uart_backend_free(pc->com_backend[0]);
    uart_backend_free(pc->com_backend[1]);
    adlib_close(&pc->adlib);
    sbcard_close(&pc->sb);
    lptdac_close(&pc->lptdac);
    for (int i = 0; i < LPT_COUNT; i++)
        lpt_close(&pc->lpt[i]);
    hdc_cleanup(&pc->hdc);
    hostfs_cleanup(&pc->hostfs);
    bus_cleanup(&pc->bus);
}

int idealpc_load_floppy(idealpc_t *pc, int drive, const char *path)
{
    return fdc_load_image(&pc->fdc, drive, path);
}

int idealpc_load_hdd(idealpc_t *pc, int drive, const char *path)
{
    int rc = hdc_attach(&pc->hdc, drive, path);
    if (rc == 0) {
        hdc_drive_t *d = &pc->hdc.drive[drive];
        cmos_set_hdd(&pc->cmos, drive, d->cylinders, d->heads, d->sectors);
    }
    return rc;
}

void idealpc_mount_hostfs(idealpc_t *pc, int endpoint, const char *path)
{
    hostfs_mount(&pc->hostfs, endpoint, path);
}

/*
 * An AT system ROM is a 16-bit device built from two byte-wide 27256 chips:
 * one holds the even addresses, the other the odd. Interleave them back into
 * one image and map it. The even half is the low byte of each 16-bit word.
 */
int idealpc_load_bios_split(idealpc_t *pc, const char *even, const char *odd)
{
    FILE *fe = fopen(even, "rb");
    if (!fe) {
        fprintf(stderr, "idealpc: cannot open BIOS even half: %s\n", even);
        return -1;
    }
    FILE *fo = fopen(odd, "rb");
    if (!fo) {
        fprintf(stderr, "idealpc: cannot open BIOS odd half: %s\n", odd);
        fclose(fe);
        return -1;
    }

    fseek(fe, 0, SEEK_END);
    long esz = ftell(fe);
    fseek(fe, 0, SEEK_SET);
    fseek(fo, 0, SEEK_END);
    long osz = ftell(fo);
    fseek(fo, 0, SEEK_SET);

    int rc = -1;
    if (esz <= 0 || esz != osz) {
        fprintf(stderr, "idealpc: BIOS halves must be equal nonzero size "
            "(%ld vs %ld)\n", esz, osz);
        goto done;
    }

    long total = esz + osz;
    uint8_t *e = malloc(esz), *o = malloc(osz), *img = malloc(total);
    if (!e || !o || !img) {
        free(e);
        free(o);
        free(img);
        goto done;
    }
    if (fread(e, 1, esz, fe) != (size_t)esz ||
        fread(o, 1, osz, fo) != (size_t)osz) {
        fprintf(stderr, "idealpc: short read on BIOS halves\n");
        free(e);
        free(o);
        free(img);
        goto done;
    }
    for (long i = 0; i < esz; i++) {
        img[2 * i] = e[i];
        img[2 * i + 1] = o[i];
    }
    rc = bus_map_rom(&pc->bus, img, total);
    if (rc == 0)
        fprintf(stderr, "idealpc: loaded split BIOS (%ld bytes) at %05Xh\n",
            total, pc->bus.rom_base);
    free(e);
    free(o);
    free(img);

done:
    fclose(fe);
    fclose(fo);
    return rc;
}

int idealpc_load_bios(idealpc_t *pc, const char *path)
{
    return bus_load_rom(&pc->bus, path);
}

void idealpc_reset(idealpc_t *pc)
{
    cpu286_reset(&pc->cpu);
}

/*
 * Run roughly one 60 Hz frame of CPU time, ticking the timer and delivering
 * interrupts. Ported from the reference, single master PIC for now.
 */
void idealpc_run_frame(idealpc_t *pc)
{
    int clock_hz = pc->turbo ? IDEALPC_CLOCK_HZ_TURBO : IDEALPC_CLOCK_HZ;
    uint64_t frame_cycles = clock_hz / 60;
    uint64_t start = pc->cpu.cycles;

    while (pc->cpu.cycles - start < frame_cycles) {
        /*
         * The 286 has no instruction to leave protected mode, so the BIOS
         * returns to real mode by pulsing the CPU reset line through the
         * keyboard controller. This is a warm reset: the CPU returns to the
         * reset vector in real mode, but RAM and the CMOS shutdown byte
         * survive, so the BIOS resumes POST where it left off.
         */
        if (pc->kbc.reset_requested) {
            pc->kbc.reset_requested = false;
            cpu286_reset(&pc->cpu);
            continue;
        }

        /* deliver a pending hardware interrupt when enabled */
        if (pc->cpu.irq_pending && (pc->cpu.flags & FLAG_IF) &&
            !pc->cpu.halted) {
            int vec = pic_acknowledge(pc);
            if (vec >= 0) {
                cpu286_interrupt(pc, vec);
                pc->cpu.irq_pending = false;
            }
        }

        if (pc->cpu.halted) {
            /* fast-forward HLT to the next timer tick */
            pc->cpu.cycles += 16;
            pit_tick(&pc->pit, pc, pc->cpu.cycles);
            cmos_tick(&pc->cmos, pc, pc->cpu.cycles);
            uart_tick(&pc->com[0], pc, pc->cpu.cycles);
            uart_tick(&pc->com[1], pc, pc->cpu.cycles);
            pic_tick(&pc->pic, pc);
            /*
             * HLT wakes on an interrupt, but a maskable IRQ only wakes the CPU
             * when interrupts are enabled; with IF clear it is ignored and the
             * CPU stays halted. No NMI is modeled, so a maskable IRQ is the only
             * wake source here, and a deliberate "cli; hlt" stays halted until a
             * reset (the warm-reset path above still breaks out). Waking on a
             * pending IRQ regardless of IF would let such a halt resume wrongly.
             */
            if (pc->cpu.irq_pending && (pc->cpu.flags & FLAG_IF))
                pc->cpu.halted = false;
            continue;
        }

        cpu286_step(pc);

        if (pc->cpu.cycles - pc->pit.last_tick >= 64) {
            pit_tick(&pc->pit, pc, pc->cpu.cycles);
            cmos_tick(&pc->cmos, pc, pc->cpu.cycles);
            /* Meter staged serial receive bytes into the holding register at
             * the line rate, on the same cadence as the timers. */
            uart_tick(&pc->com[0], pc, pc->cpu.cycles);
            uart_tick(&pc->com[1], pc, pc->cpu.cycles);
            /* Pump the Sound Blaster DMA in step with the timers so a block's
             * interrupt fires and is acknowledged before the next completes,
             * rather than several collapsing across a whole video frame. */
            sbcard_run(&pc->sb, pc->cpu.cycles);
            pic_tick(&pc->pic, pc);
        }
    }

    pc->total_cycles = pc->cpu.cycles;

    /* Service the serial backends once per frame: drain received bytes and
     * sample the modem status lines. Ports with no backend are skipped. */
    uart_poll(&pc->com[0], pc);
    uart_poll(&pc->com[1], pc);

    /* Render the tail of the frame at the current level and hand the frame's
     * samples to the audio device. */
    speaker_run(&pc->speaker, pc->cpu.cycles);
    speaker_flush(&pc->speaker);
    lptdac_run(&pc->lptdac, pc->cpu.cycles);
    lptdac_flush(&pc->lptdac);
    adlib_run(&pc->adlib, pc->cpu.cycles);
    adlib_flush(&pc->adlib);
    sbcard_run(&pc->sb, pc->cpu.cycles);
    sbcard_flush(&pc->sb);
}
