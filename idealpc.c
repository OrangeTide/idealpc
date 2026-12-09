/* idealpc.c - program entry, identity, and machine glue
 *
 * This file owns what makes idealpc a program rather than a library: argument
 * handling, the SDL3 session, the display window, keyboard input, and the main
 * loop that runs the machine and renders it. The emulated subsystems stay in
 * their own modules.
 */
#include "idealpc.h"
#include "hgc.h"
#include "cga.h"
#include "egacard.h"
#include "conf.h"
#include <SDL3/SDL.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>
#include <stdbool.h>

/* The build force-includes _out/version.h, which defines IDEALPC_VER as the
 * full "idealpc <version>" string stamped from version.mk and git. This
 * fallback keeps a plain `cc idealpc.c` compiling without that header. */
#ifndef IDEALPC_VER
#define IDEALPC_VER "idealpc (unknown version)"
#endif

static void usage(const char *prog)
{
    printf("usage: %s [options] <bios-even> <bios-odd>\n"
           "       %s [options] --bios <flat-bios-image>\n"
           "       %s [--version] [--help]\n"
           "\n"
           "Boots a 5170 AT BIOS and shows it on the Hercules display.\n"
           "The AT BIOS is a split even/odd 27256 pair; pass both halves.\n"
           "\n"
           "Options:\n"
           "  --fda <image>   insert a floppy image in drive A:\n"
           "  --fdb <image>   insert a floppy image in drive B:\n"
           "  --fda-geom <g>  drive A: geometry: a name (dmf, 360k, 1.44m),\n"
           "                  C/H/S, or auto (default, infer from size)\n"
           "  --fdb-geom <g>  drive B: geometry (see --fda-geom)\n"
           "  --hda <image>   attach a hard disk image as drive C:\n"
           "  --hdb <image>   attach a hard disk image as drive D:\n"
           "  --hostfs <dir>  share a host directory through the redirector\n"
           "  --lpt <file>    append LPT1 printer output to a host file\n"
           "  --lpt-audio <d> LPT DAC on 378h: covox or disney (Sound Source)\n"
           "  --adlib         install an AdLib OPL2 FM synthesiser at 388h\n"
           "  --sb            install a Sound Blaster at 220h (IRQ7, DMA1)\n"
           "  --cmos <file>   persist CMOS settings and clock to a file\n"
           "  --com1 <spec>   COM1 backend: mouse (default), null, loop,\n"
           "                  file:PATH[,rx=PATH], pipe:PATH[,swap][,lines],\n"
           "                  tty:DEV[,baud=N], tcp:[HOST:]PORT[,listen]\n"
           "  --com2 <spec>   COM2 backend (same specs; default none)\n"
           "  --cga           use a colour CGA display instead of Hercules\n"
           "  --mda           use a plain MDA (monochrome text, no graphics)\n"
           "  --ega           use an EGA display (needs --ega-rom)\n"
           "  --ega-rom <f>   map an EGA option ROM at C0000 (hooks INT 10h)\n"
           "  --ega-monitor <t>  EGA monitor type: ega (default) or multisync\n"
           "  --ega-enhanced <s> ATI enhanced features: on (default) or off\n"
           "                  (multisync unlocks the 132-column modes)\n"
           "  --phosphor <c>  monochrome monitor colour: amber, green, or white\n"
           "  --ext <KB>      extended memory above 1 MB, in KB (for XMS)\n"
           "  --keys <hex>    feed set-2 scancodes to the keyboard (for tests)\n"
           "\n"
           "Options default to ~/.config/idealpc/idealpc.conf (XDG), which the\n"
           "command line overrides. See docs/idealpc.conf.sample for the format.\n",
           prog, prog, prog);
}

/*
 * HGC I/O port trampolines. The bus dispatches port access with a
 * struct idealpc pointer, so these forward to the machine's display. They
 * are registered over the whole monochrome 3B0h-3BFh block; ports the card
 * does not use read back as open bus and ignore writes.
 */
static uint8_t hgc_io_read(struct idealpc *pc, uint16_t port)
{
    struct hgc *h = pc->hgc;
    switch (port) {
    case HGC_PORT_CRTC_DATA:
        return hgc_crtc_read(h);
    case HGC_PORT_STATUS:
        return hgc_status_read(h);
    }
    return 0xFF;
}

static void hgc_io_write(struct idealpc *pc, uint16_t port, uint8_t val)
{
    struct hgc *h = pc->hgc;
    switch (port) {
    case HGC_PORT_CRTC_INDEX:
        hgc_crtc_select(h, val);
        break;
    case HGC_PORT_CRTC_DATA:
        hgc_crtc_write(h, val);
        break;
    case HGC_PORT_MODE:
        hgc_mode_write(h, val);
        break;
    case HGC_PORT_CONFIG:
        hgc_config_write(h, val);
        break;
    }
}

/* CGA I/O port trampolines, registered over the colour 3D0h-3DFh block.
 * Ports the card does not define read back as 0xFF and ignore writes. */
static uint8_t cga_io_read(struct idealpc *pc, uint16_t port)
{
    struct cga *c = pc->cga;
    switch (port) {
    case CGA_PORT_CRTC_DATA:
        return cga_crtc_read(c);
    case CGA_PORT_STATUS:
        return cga_status_read(c);
    }
    return 0xFF;
}

static void cga_io_write(struct idealpc *pc, uint16_t port, uint8_t val)
{
    struct cga *c = pc->cga;
    switch (port) {
    case CGA_PORT_CRTC_INDEX:
        cga_crtc_select(c, val);
        break;
    case CGA_PORT_CRTC_DATA:
        cga_crtc_write(c, val);
        break;
    case CGA_PORT_MODE:
        cga_mode_write(c, val);
        break;
    case CGA_PORT_COLOR:
        cga_color_write(c, val);
        break;
    }
}

/*
 * Map an SDL physical key to its AT scan-code-set-2 make code, the set a real
 * AT keyboard sends. The 8042 translates it to set 1 for the BIOS. Returns 0
 * for keys we do not map yet. For keys the keyboard sends with an e0 prefix
 * (the grey navigation and keypad keys), *ext is set so the caller emits that
 * prefix. The break sequence is the same code led by f0 (after the e0 prefix
 * for extended keys).
 */
static uint8_t sdl_to_set2(SDL_Scancode sc, bool *ext)
{
    *ext = false;
    switch (sc) {
    case SDL_SCANCODE_ESCAPE: return 0x76;
    case SDL_SCANCODE_1: return 0x16;
    case SDL_SCANCODE_2: return 0x1E;
    case SDL_SCANCODE_3: return 0x26;
    case SDL_SCANCODE_4: return 0x25;
    case SDL_SCANCODE_5: return 0x2E;
    case SDL_SCANCODE_6: return 0x36;
    case SDL_SCANCODE_7: return 0x3D;
    case SDL_SCANCODE_8: return 0x3E;
    case SDL_SCANCODE_9: return 0x46;
    case SDL_SCANCODE_0: return 0x45;
    case SDL_SCANCODE_MINUS: return 0x4E;
    case SDL_SCANCODE_EQUALS: return 0x55;
    case SDL_SCANCODE_BACKSPACE: return 0x66;
    case SDL_SCANCODE_TAB: return 0x0D;
    case SDL_SCANCODE_Q: return 0x15;
    case SDL_SCANCODE_W: return 0x1D;
    case SDL_SCANCODE_E: return 0x24;
    case SDL_SCANCODE_R: return 0x2D;
    case SDL_SCANCODE_T: return 0x2C;
    case SDL_SCANCODE_Y: return 0x35;
    case SDL_SCANCODE_U: return 0x3C;
    case SDL_SCANCODE_I: return 0x43;
    case SDL_SCANCODE_O: return 0x44;
    case SDL_SCANCODE_P: return 0x4D;
    case SDL_SCANCODE_LEFTBRACKET: return 0x54;
    case SDL_SCANCODE_RIGHTBRACKET: return 0x5B;
    case SDL_SCANCODE_RETURN: return 0x5A;
    case SDL_SCANCODE_LCTRL: return 0x14;
    case SDL_SCANCODE_A: return 0x1C;
    case SDL_SCANCODE_S: return 0x1B;
    case SDL_SCANCODE_D: return 0x23;
    case SDL_SCANCODE_F: return 0x2B;
    case SDL_SCANCODE_G: return 0x34;
    case SDL_SCANCODE_H: return 0x33;
    case SDL_SCANCODE_J: return 0x3B;
    case SDL_SCANCODE_K: return 0x42;
    case SDL_SCANCODE_L: return 0x4B;
    case SDL_SCANCODE_SEMICOLON: return 0x4C;
    case SDL_SCANCODE_APOSTROPHE: return 0x52;
    case SDL_SCANCODE_GRAVE: return 0x0E;
    case SDL_SCANCODE_LSHIFT: return 0x12;
    case SDL_SCANCODE_BACKSLASH: return 0x5D;
    case SDL_SCANCODE_Z: return 0x1A;
    case SDL_SCANCODE_X: return 0x22;
    case SDL_SCANCODE_C: return 0x21;
    case SDL_SCANCODE_V: return 0x2A;
    case SDL_SCANCODE_B: return 0x32;
    case SDL_SCANCODE_N: return 0x31;
    case SDL_SCANCODE_M: return 0x3A;
    case SDL_SCANCODE_COMMA: return 0x41;
    case SDL_SCANCODE_PERIOD: return 0x49;
    case SDL_SCANCODE_SLASH: return 0x4A;
    case SDL_SCANCODE_RSHIFT: return 0x59;
    case SDL_SCANCODE_LALT: return 0x11;
    case SDL_SCANCODE_SPACE: return 0x29;
    case SDL_SCANCODE_CAPSLOCK: return 0x58;
    case SDL_SCANCODE_F1: return 0x05;
    case SDL_SCANCODE_F2: return 0x06;
    case SDL_SCANCODE_F3: return 0x04;
    case SDL_SCANCODE_F4: return 0x0C;
    case SDL_SCANCODE_F5: return 0x03;
    case SDL_SCANCODE_F6: return 0x0B;
    case SDL_SCANCODE_F7: return 0x83;
    case SDL_SCANCODE_F8: return 0x0A;
    case SDL_SCANCODE_F9: return 0x01;
    case SDL_SCANCODE_F10: return 0x09;
    case SDL_SCANCODE_F11: return 0x78;
    case SDL_SCANCODE_F12: return 0x07;
    /* grey keys: sent with an e0 prefix in set 2 */
    case SDL_SCANCODE_RCTRL: *ext = true; return 0x14;
    case SDL_SCANCODE_RALT: *ext = true; return 0x11;
    case SDL_SCANCODE_UP: *ext = true; return 0x75;
    case SDL_SCANCODE_DOWN: *ext = true; return 0x72;
    case SDL_SCANCODE_LEFT: *ext = true; return 0x6B;
    case SDL_SCANCODE_RIGHT: *ext = true; return 0x74;
    case SDL_SCANCODE_INSERT: *ext = true; return 0x70;
    case SDL_SCANCODE_DELETE: *ext = true; return 0x71;
    case SDL_SCANCODE_HOME: *ext = true; return 0x6C;
    case SDL_SCANCODE_END: *ext = true; return 0x69;
    case SDL_SCANCODE_PAGEUP: *ext = true; return 0x7D;
    case SDL_SCANCODE_PAGEDOWN: *ext = true; return 0x7A;
    case SDL_SCANCODE_KP_DIVIDE: *ext = true; return 0x4A;
    case SDL_SCANCODE_KP_ENTER: *ext = true; return 0x5A;
    default: return 0x00;
    }
}

/* Send a key press: the e0 prefix for a grey key, then the set-2 make code. */
static void kbd_make(idealpc_t *pc, uint8_t code, bool ext)
{
    if (ext)
        i8042_key(&pc->kbc, pc, 0xE0);
    i8042_key(&pc->kbc, pc, code);
}

/* Send a key release: the e0 prefix, the f0 break prefix, then the make code. */
static void kbd_break(idealpc_t *pc, uint8_t code, bool ext)
{
    if (ext)
        i8042_key(&pc->kbc, pc, 0xE0);
    i8042_key(&pc->kbc, pc, 0xF0);
    i8042_key(&pc->kbc, pc, code);
}

/* Put the current CPU speed in the window title bar. */
static void set_speed_title(SDL_Window *win, idealpc_t *pc)
{
    int mhz = (pc->turbo ? IDEALPC_CLOCK_HZ_TURBO : IDEALPC_CLOCK_HZ) / 1000000;
    char title[32];
    snprintf(title, sizeof(title), "idealpc - %d MHz", mhz);
    if (win)
        SDL_SetWindowTitle(win, title);
}

/* Run the constructed machine with the display open. Owns the frame loop. */
/*
 * Map a connected SDL gamepad onto the game port: the left stick drives the
 * two axes and the A/B buttons drive buttons 1 and 2. Called once per frame so
 * the guest sees fresh positions. With no pad, the port reads as empty.
 */
static void poll_gamepad(SDL_Gamepad *pad, idealpc_t *pc)
{
    gameport_t *gp = &pc->gameport;
    gp->connected = (pad != NULL);
    if (!pad)
        return;

    gp->present[0] = gp->present[1] = true;
    gp->axis[0] = (SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX) + 32768.0)
        / 65535.0;
    gp->axis[1] = (SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTY) + 32768.0)
        / 65535.0;
    gp->button[0] = SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_SOUTH);
    gp->button[1] = SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_EAST);
}

/* Open the first attached gamepad, or NULL if none. */
static SDL_Gamepad *open_gamepad(void)
{
    int n = 0;
    SDL_JoystickID *ids = SDL_GetGamepads(&n);
    SDL_Gamepad *pad = (ids && n > 0) ? SDL_OpenGamepad(ids[0]) : NULL;
    SDL_free(ids);
    return pad;
}

static int run_machine(idealpc_t *pc)
{
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        fprintf(stderr, "idealpc: SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }
    /* Audio is optional: a host with no device still runs, just silent. */
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO))
        fprintf(stderr, "idealpc: no audio: %s\n", SDL_GetError());
    /* Gamepad support is optional too; the game port works without one. */
    SDL_InitSubSystem(SDL_INIT_GAMEPAD);

    /* Both adapter structs are declared, but only the selected one is set up
     * and opened. win is the active SDL window for the title bar and mouse. */
    struct hgc hgc;
    struct cga cga;
    egacard_t *ega = NULL;      /* heap-allocated: its planes make it large */
    SDL_Window *win;

    if (pc->use_ega) {
        ega = malloc(sizeof(*ega));
        if (!ega) {
            fprintf(stderr, "idealpc: out of memory for EGA\n");
            SDL_Quit();
            return 1;
        }
        egacard_init(ega, pc);
        pc->ega = ega;
        if (egacard_open(ega, "idealpc") != 0) {
            fprintf(stderr, "idealpc: cannot open display: %s\n", SDL_GetError());
            free(ega);
            SDL_Quit();
            return 1;
        }
        win = ega->out.window;
    } else if (pc->use_cga) {
        memset(&cga, 0, sizeof(cga));
        cga_reset(&cga);
        pc->cga = &cga;
        bus_register_io(&pc->bus, 0x3D0, 16, cga_io_read, cga_io_write);
        /* enable the display in 80-col text; the BIOS reprograms it as it likes */
        cga_mode_write(&cga, CGA_MODE_ENABLE | CGA_MODE_80COL);
        if (cga_open(&cga, "idealpc") != 0) {
            fprintf(stderr, "idealpc: cannot open display: %s\n", SDL_GetError());
            SDL_Quit();
            return 1;
        }
        win = cga.out.window;
    } else {
        memset(&hgc, 0, sizeof(hgc));
        hgc.mda = pc->use_mda;          /* MDA is the Hercules card minus graphics */
        hgc.phosphor = (enum hgc_phosphor)pc->mono_phosphor;
        hgc_reset(&hgc);
        pc->hgc = &hgc;
        bus_register_io(&pc->bus, 0x3B0, 16, hgc_io_read, hgc_io_write);
        /* enable the display in text mode; the BIOS reprograms it as it likes */
        hgc_mode_write(&hgc, HGC_MODE_ENABLE);
        if (hgc_open(&hgc, "idealpc") != 0) {
            fprintf(stderr, "idealpc: cannot open display: %s\n", SDL_GetError());
            SDL_Quit();
            return 1;
        }
        win = hgc.out.window;
    }
    set_speed_title(win, pc);

    /* Start speaker audio. A failure here is not fatal; the machine runs on. */
    speaker_open(&pc->speaker, pc);
    lptdac_open(&pc->lptdac, pc, pc->lptdac_mode);
    /* Install the AdLib card when asked. The ports answer even if the audio
     * device fails to open, so detection still works on a silent host. */
    if (pc->adlib_enabled) {
        adlib_init(&pc->adlib, pc, 0x388);
        adlib_open(&pc->adlib);
    }
    /* Install the Sound Blaster when asked. Like the AdLib, the ports and the
     * DMA/IRQ timing run even if the audio device fails to open. The card is
     * initialised after the AdLib so, if both are present, the AdLib keeps the
     * 388h FM ports and the SB answers its own at 228h. */
    if (pc->sb_enabled) {
        sbcard_init(&pc->sb, pc, 0x220, 7, 1);
        sbcard_open(&pc->sb);
        fprintf(stderr, "idealpc: Sound Blaster at 220h IRQ7 DMA1 "
            "(set BLASTER=A220 I7 D1 T3)\n");
    }

    SDL_Gamepad *pad = open_gamepad();

    /*
     * Pace to a 60 Hz wall-clock deadline. Each pass runs one video frame of
     * CPU time (clock_hz / 60 cycles), draws, then sleeps only the time left
     * until the next 1/60 s boundary. This keeps the emulated clock at the
     * configured speed no matter how long the host spends computing a frame,
     * instead of adding a fixed delay on top of that work and drifting slow.
     * If the host cannot finish a frame in time the deadline is reset rather
     * than letting sleep debt pile into a catch-up burst.
     */
    const uint64_t frame_ns = 1000000000ull / 60;
    uint64_t next_frame = SDL_GetTicksNS() + frame_ns;

    bool mouse_grab = false;    /* F11 captures the pointer for the guest mouse */
    bool mouse_lb = false, mouse_rb = false;

    bool running = true;
    while (running) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            switch (e.type) {
            case SDL_EVENT_QUIT:
                running = false;
                break;
            case SDL_EVENT_KEY_DOWN: {
                if (e.key.scancode == SDL_SCANCODE_ESCAPE && (e.key.mod & SDL_KMOD_CTRL)) {
                    running = false;
                    break;
                }
                /* F12 is a host key: toggle turbo (20 MHz) and 6 MHz. */
                if (e.key.scancode == SDL_SCANCODE_F12) {
                    if (!e.key.repeat) {
                        pc->turbo = !pc->turbo;
                        set_speed_title(win, pc);
                    }
                    break;
                }
                /* F11 is a host key: capture/release the pointer for the mouse. */
                if (e.key.scancode == SDL_SCANCODE_F11) {
                    if (!e.key.repeat) {
                        mouse_grab = !mouse_grab;
                        SDL_SetWindowRelativeMouseMode(win, mouse_grab);
                    }
                    break;
                }
                bool ext;
                uint8_t code = sdl_to_set2(e.key.scancode, &ext);
                if (code && !e.key.repeat)
                    kbd_make(pc, code, ext);
                break;
            }
            case SDL_EVENT_KEY_UP: {
                if (e.key.scancode == SDL_SCANCODE_F12 ||
                    e.key.scancode == SDL_SCANCODE_F11)
                    break;              /* host key, not forwarded */
                bool ext;
                uint8_t code = sdl_to_set2(e.key.scancode, &ext);
                if (code)
                    kbd_break(pc, code, ext);
                break;
            }
            case SDL_EVENT_MOUSE_MOTION:
                mouse_motion(pc, &pc->mouse, (int)e.motion.xrel,
                    (int)e.motion.yrel);
                break;
            case SDL_EVENT_MOUSE_BUTTON_DOWN:
            case SDL_EVENT_MOUSE_BUTTON_UP: {
                bool down = (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN);
                if (e.button.button == SDL_BUTTON_LEFT)
                    mouse_lb = down;
                else if (e.button.button == SDL_BUTTON_RIGHT)
                    mouse_rb = down;
                mouse_buttons(pc, &pc->mouse, mouse_lb, mouse_rb);
                break;
            }
            case SDL_EVENT_GAMEPAD_ADDED:
                if (!pad)
                    pad = SDL_OpenGamepad(e.gdevice.which);
                break;
            case SDL_EVENT_GAMEPAD_REMOVED:
                if (pad && e.gdevice.which ==
                    SDL_GetGamepadID(pad)) {
                    SDL_CloseGamepad(pad);
                    pad = NULL;
                }
                break;
            }
        }

        poll_gamepad(pad, pc);

        /*
         * Headless key injection (--keys): once the boot delay elapses, feed
         * one scripted set-2 scancode per frame to the keyboard controller, as
         * if a key had been pressed. A frame of spacing gives the guest's INT
         * 09h time to translate and enqueue each byte before the next arrives.
         */
        if (pc->inject_pos < pc->inject_len) {
            if (pc->inject_delay > 0)
                pc->inject_delay--;
            else
                i8042_key(&pc->kbc, pc, pc->inject_keys[pc->inject_pos++]);
        }

        idealpc_run_frame(pc);
        mouse_tick(pc, &pc->mouse);
        /*
         * Light the drive LED while a floppy motor spins (DOR bits 4-7) or the
         * hard disk is mid-transfer (status BSY or DRQ asserted).
         */
        bool disk = (pc->fdc.dor & 0xF0) != 0 ||
            (pc->hdc.status & 0x88) != 0;
        if (pc->use_ega) {
            egacard_run(ega);
        } else if (pc->use_cga) {
            cga.disk_active = disk;
            cga_render(&cga, pc->bus.ram + CGA_VRAM_BASE);
        } else {
            hgc.disk_active = disk;
            hgc_render(&hgc, pc->bus.ram + HGC_VRAM_BASE);
        }

        uint64_t now = SDL_GetTicksNS();
        if (now < next_frame) {
            SDL_DelayNS(next_frame - now);
            next_frame += frame_ns;
        } else {
            /* behind schedule: run flat out and realign the deadline */
            next_frame = now + frame_ns;
        }
    }

    if (pad)
        SDL_CloseGamepad(pad);
    /* Tear down every audio stream before SDL_Quit frees the subsystem under
     * us. Each close nulls its handle, so the later idealpc_cleanup is a no-op
     * for these. */
    speaker_close(&pc->speaker);
    adlib_close(&pc->adlib);
    sbcard_close(&pc->sb);
    if (pc->use_ega) {
        egacard_close(ega);
        free(ega);
    } else if (pc->use_cga) {
        cga_close(&cga);
    } else {
        hgc_close(&hgc);
    }
    SDL_Quit();
    return 0;
}

/*
 * The config file and the command line set the same options. Both write
 * through this one struct of pointers to main()'s locals, so a config file is
 * applied first and any command-line option then overrides it. String values
 * from the config file are copied (the parser frees its own buffer) and kept
 * in owned[] until the program exits.
 */
#define CFG_MAX_OWNED 16
struct cfg_sink {
    const char **bios_even, **bios_odd, **bios_flat;
    const char **fda, **fdb, **hda, **hdb;
    const char **fda_geom, **fdb_geom;
    const char **hostfs_dir, **lpt_path, **cmos_path, **debug_str;
    const char **com1, **com2;
    lptdac_mode_t *lptdac_mode;
    bool *use_cga, *use_mda, *use_ega, *adlib_enabled, *sb_enabled;
    bool *ega_enhanced;
    const char **ega_rom;
    uint8_t *ega_monitor;
    int *mono_phosphor, *ext_kb;
    char *owned[CFG_MAX_OWNED];
    int nowned;
};

/* Copy a config string value and keep it alive for the program's lifetime. */
static const char *cfg_keep(struct cfg_sink *o, const char *v)
{
    char *dup = strdup(v);
    if (dup && o->nowned < CFG_MAX_OWNED)
        o->owned[o->nowned++] = dup;
    return dup;
}

static void cfg_free(struct cfg_sink *o)
{
    for (int i = 0; i < o->nowned; i++)
        free(o->owned[i]);
    o->nowned = 0;
}

/* Match "section.key" against a literal, case-sensitively. */
static int cfg_is(const char *section, const char *key,
                  const char *sec, const char *k)
{
    return strcmp(section, sec) == 0 && strcmp(key, k) == 0;
}

/* Apply one "[section] key = value" setting. Returns 0, or -1 for an unknown
 * key or a value that does not parse (the parser reports it and goes on). */
static int cfg_handler(void *ud, const char *section, const char *key,
                       const char *value)
{
    struct cfg_sink *o = ud;

    if (cfg_is(section, key, "bios", "rom"))
        *o->bios_flat = cfg_keep(o, value);
    else if (cfg_is(section, key, "bios", "even"))
        *o->bios_even = cfg_keep(o, value);
    else if (cfg_is(section, key, "bios", "odd"))
        *o->bios_odd = cfg_keep(o, value);
    else if (cfg_is(section, key, "floppy", "a"))
        *o->fda = cfg_keep(o, value);
    else if (cfg_is(section, key, "floppy", "b"))
        *o->fdb = cfg_keep(o, value);
    else if (cfg_is(section, key, "floppy", "a-geom"))
        *o->fda_geom = cfg_keep(o, value);
    else if (cfg_is(section, key, "floppy", "b-geom"))
        *o->fdb_geom = cfg_keep(o, value);
    else if (cfg_is(section, key, "disk", "c"))
        *o->hda = cfg_keep(o, value);
    else if (cfg_is(section, key, "disk", "d"))
        *o->hdb = cfg_keep(o, value);
    else if (cfg_is(section, key, "hostfs", "dir"))
        *o->hostfs_dir = cfg_keep(o, value);
    else if (cfg_is(section, key, "parallel", "printer"))
        *o->lpt_path = cfg_keep(o, value);
    else if (cfg_is(section, key, "cmos", "file"))
        *o->cmos_path = cfg_keep(o, value);
    else if (cfg_is(section, key, "debug", "flags"))
        *o->debug_str = cfg_keep(o, value);
    else if (cfg_is(section, key, "serial", "com1"))
        *o->com1 = cfg_keep(o, value);
    else if (cfg_is(section, key, "serial", "com2"))
        *o->com2 = cfg_keep(o, value);
    else if (cfg_is(section, key, "parallel", "audio")) {
        if (strcmp(value, "covox") == 0)
            *o->lptdac_mode = LPTDAC_COVOX;
        else if (strcmp(value, "disney") == 0)
            *o->lptdac_mode = LPTDAC_DISNEY;
        else if (strcmp(value, "none") == 0 || strcmp(value, "off") == 0)
            *o->lptdac_mode = LPTDAC_OFF;
        else
            return -1;
    } else if (cfg_is(section, key, "video", "adapter")) {
        if (strcmp(value, "cga") == 0) {
            *o->use_cga = true;
            *o->use_mda = false;
        } else if (strcmp(value, "mda") == 0) {
            *o->use_cga = false;
            *o->use_mda = true;
        } else if (strcmp(value, "hercules") == 0 ||
                   strcmp(value, "hgc") == 0) {
            *o->use_cga = false;
            *o->use_mda = false;
        } else if (strcmp(value, "ega") == 0) {
            *o->use_ega = true;
            *o->use_cga = false;
            *o->use_mda = false;
        } else {
            return -1;
        }
    } else if (cfg_is(section, key, "video", "egarom")) {
        *o->ega_rom = cfg_keep(o, value);
    } else if (cfg_is(section, key, "video", "egamonitor")) {
        if (strcmp(value, "ega") == 0)
            *o->ega_monitor = ATI_MON_EGA;
        else if (strcmp(value, "multisync") == 0)
            *o->ega_monitor = ATI_MON_MULTISYNC;
        else
            return -1;
    } else if (cfg_is(section, key, "video", "egaenhanced")) {
        if (strcmp(value, "on") == 0 || strcmp(value, "true") == 0 ||
            strcmp(value, "yes") == 0 || strcmp(value, "1") == 0)
            *o->ega_enhanced = true;
        else if (strcmp(value, "off") == 0 || strcmp(value, "false") == 0 ||
                 strcmp(value, "no") == 0 || strcmp(value, "0") == 0)
            *o->ega_enhanced = false;
        else
            return -1;
    } else if (cfg_is(section, key, "video", "phosphor")) {
        if (strcmp(value, "amber") == 0)
            *o->mono_phosphor = 0;
        else if (strcmp(value, "green") == 0)
            *o->mono_phosphor = 1;
        else if (strcmp(value, "white") == 0)
            *o->mono_phosphor = 2;
        else
            return -1;
    } else if (cfg_is(section, key, "memory", "ext")) {
        char *end;
        long kb = strtol(value, &end, 10);
        if (*end != '\0' || kb < 0)
            return -1;
        *o->ext_kb = (int)kb;
    } else if (cfg_is(section, key, "adlib", "enable")) {
        if (strcmp(value, "on") == 0 || strcmp(value, "true") == 0 ||
            strcmp(value, "yes") == 0 || strcmp(value, "1") == 0)
            *o->adlib_enabled = true;
        else if (strcmp(value, "off") == 0 || strcmp(value, "false") == 0 ||
                 strcmp(value, "no") == 0 || strcmp(value, "0") == 0)
            *o->adlib_enabled = false;
        else
            return -1;
    } else if (cfg_is(section, key, "soundblaster", "enable")) {
        if (strcmp(value, "on") == 0 || strcmp(value, "true") == 0 ||
            strcmp(value, "yes") == 0 || strcmp(value, "1") == 0)
            *o->sb_enabled = true;
        else if (strcmp(value, "off") == 0 || strcmp(value, "false") == 0 ||
                 strcmp(value, "no") == 0 || strcmp(value, "0") == 0)
            *o->sb_enabled = false;
        else
            return -1;
    } else {
        return -1;              /* unknown key */
    }
    return 0;
}

/*
 * Attach the host backend named by spec to COM[idx] (0 = COM1, 1 = COM2).
 * Recognised specs: mouse, null (also off/disabled), loop, file:PATH[,rx=PATH],
 * and tty:DEV[,baud=N]. "mouse" keeps the default COM1 mouse; any other spec
 * replaces it. Returns false and prints an error on a bad spec or a backend
 * that fails to open.
 */
/*
 * Apply a floppy geometry spec to a loaded drive. The spec is "auto" (keep the
 * size-inferred geometry), a named format ("dmf", "360k", "1.44m", ...), or a
 * raw "C/H/S" (or "CxHxS") triple. Returns false on a malformed spec or a
 * rejected geometry.
 */
static bool floppy_geom_apply(idealpc_t *pc, int drive, const char *spec)
{
    if (strcasecmp(spec, "auto") == 0)
        return true;            /* keep the inferred geometry */

    int c = 0, h = 0, s = 0;
    if (fdc_format_geometry(spec, &c, &h, &s) != 0) {
        char sep1 = 0, sep2 = 0;
        if (sscanf(spec, "%d %c %d %c %d", &c, &sep1, &h, &sep2, &s) != 5 ||
            (sep1 != '/' && sep1 != 'x' && sep1 != 'X') ||
            (sep2 != '/' && sep2 != 'x' && sep2 != 'X')) {
            fprintf(stderr, "idealpc: bad floppy geometry '%s' (want a name "
                "like dmf or 360k, C/H/S, or auto)\n", spec);
            return false;
        }
    }
    if (fdc_set_geometry(&pc->fdc, drive, c, h, s) != 0) {
        fprintf(stderr, "idealpc: rejected floppy geometry %d/%d/%d\n", c, h, s);
        return false;
    }
    return true;
}

static bool serial_apply(idealpc_t *pc, int idx, const char *spec)
{
    uart_t *u = &pc->com[idx];

    if (strcmp(spec, "mouse") == 0) {
        if (idx != 0) {
            fprintf(stderr, "idealpc: a mouse is only supported on COM1\n");
            return false;
        }
        return true;            /* COM1 already carries the mouse */
    }

    /* every other backend takes the port, so drop the default COM1 mouse */
    if (idx == 0) {
        u->mcr_hook = NULL;
        u->device = NULL;
    }

    /* copy the spec so the optional ",key=val" tail can be split off */
    char buf[4096];
    snprintf(buf, sizeof(buf), "%s", spec);
    char *comma = strchr(buf, ',');
    const char *opt = NULL;
    if (comma) {
        *comma = '\0';
        opt = comma + 1;
    }

    uart_backend_t *be = NULL;
    if (strcmp(buf, "null") == 0 || strcmp(buf, "off") == 0 ||
        strcmp(buf, "disabled") == 0) {
        be = uart_null_open();
    } else if (strcmp(buf, "loop") == 0) {
        be = uart_loop_open();
    } else if (strncmp(buf, "file:", 5) == 0) {
        const char *tx = buf + 5;
        const char *rx = NULL;
        if (opt && strncmp(opt, "rx=", 3) == 0)
            rx = opt + 3;
        be = uart_file_open(tx[0] ? tx : NULL, rx);
    } else if (strncmp(buf, "pipe:", 5) == 0) {
        /* the option tail may carry both keywords, e.g. pipe:PATH,swap,lines */
        bool swap = (opt && strstr(opt, "swap") != NULL);
        bool lines = (opt && strstr(opt, "lines") != NULL);
        be = uart_pipe_open(buf + 5, swap, lines);
    } else if (strncmp(buf, "tty:", 4) == 0) {
        const char *dev = buf + 4;
        uint32_t baud = 0;
        if (opt && strncmp(opt, "baud=", 5) == 0)
            baud = (uint32_t)strtoul(opt + 5, NULL, 10);
        be = uart_tty_open(dev, baud);
    } else if (strncmp(buf, "tcp:", 4) == 0) {
        /* tcp:[HOST:]PORT, with ,listen for the server end. The last colon
         * splits an optional host from the port, so a bare port is allowed.
         * buf is mutable and the ,opt tail was already split off above. */
        bool server = (opt && strcmp(opt, "listen") == 0);
        char *addr = buf + 4;
        char *colon = strrchr(addr, ':');
        const char *host = NULL;
        const char *port = addr;
        if (colon) {
            *colon = '\0';
            host = addr;
            port = colon + 1;
        }
        be = uart_tcp_open(host, port, server);
    } else {
        fprintf(stderr, "idealpc: unknown serial spec '%s' for COM%d\n",
            spec, idx + 1);
        return false;
    }

    if (!be) {
        fprintf(stderr, "idealpc: cannot open serial backend '%s' for COM%d\n",
            spec, idx + 1);
        return false;
    }

    pc->com_backend[idx] = be;
    uart_set_backend(u, be);
    return true;
}

int main(int argc, char *argv[])
{
    const char *bios_even = NULL, *bios_odd = NULL, *bios_flat = NULL;
    const char *fda = NULL, *fdb = NULL;
    const char *fda_geom = NULL, *fdb_geom = NULL;
    const char *hda = NULL, *hdb = NULL;
    const char *hostfs_dir = NULL;
    const char *lpt_path = NULL;
    lptdac_mode_t lptdac_mode = LPTDAC_OFF;
    const char *cmos_path = NULL;
    const char *debug_str = NULL;
    const char *keys_hex = NULL;
    const char *com1_spec = NULL;
    const char *com2_spec = NULL;
    bool use_cga = false;
    bool use_mda = false;
    bool use_ega = false;
    const char *ega_rom = NULL;
    uint8_t ega_monitor = ATI_MON_EGA;  /* plain EGA colour monitor by default */
    bool ega_enhanced = true;   /* ATI enhanced features strapped on by default */
    bool adlib_enabled = false;
    bool sb_enabled = false;
    int mono_phosphor = 0;      /* amber by default */
    int ext_kb = 0;             /* no extended memory by default */
    int positional = 0;

    /* Load ~/.config/idealpc/idealpc.conf (via the XDG base dirs) first, so a
     * command-line option given below overrides the file. A malformed line is
     * warned about by the parser and skipped, rather than refusing to start. */
    struct cfg_sink sink = {
        .bios_even = &bios_even, .bios_odd = &bios_odd, .bios_flat = &bios_flat,
        .fda = &fda, .fdb = &fdb, .hda = &hda, .hdb = &hdb,
        .fda_geom = &fda_geom, .fdb_geom = &fdb_geom,
        .hostfs_dir = &hostfs_dir, .lpt_path = &lpt_path,
        .cmos_path = &cmos_path, .debug_str = &debug_str,
        .com1 = &com1_spec, .com2 = &com2_spec,
        .lptdac_mode = &lptdac_mode, .use_cga = &use_cga, .use_mda = &use_mda,
        .use_ega = &use_ega, .ega_rom = &ega_rom, .ega_monitor = &ega_monitor,
        .ega_enhanced = &ega_enhanced,
        .adlib_enabled = &adlib_enabled, .sb_enabled = &sb_enabled,
        .mono_phosphor = &mono_phosphor, .ext_kb = &ext_kb,
    };
    char cfgpath[4096];
    if (conf_xdg_path("idealpc", "idealpc.conf", cfgpath, sizeof(cfgpath)))
        conf_parse(cfgpath, cfg_handler, &sink);

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--version") == 0 || strcmp(argv[i], "-V") == 0) {
            puts(IDEALPC_VER);
            return 0;
        }
        if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            usage(argv[0]);
            return 0;
        }
        if (strcmp(argv[i], "--bios") == 0) {
            if (++i >= argc) {
                usage(argv[0]);
                return 1;
            }
            bios_flat = argv[i];
            continue;
        }
        if (strcmp(argv[i], "--fda") == 0) {
            if (++i >= argc) {
                usage(argv[0]);
                return 1;
            }
            fda = argv[i];
            continue;
        }
        if (strcmp(argv[i], "--fdb") == 0) {
            if (++i >= argc) {
                usage(argv[0]);
                return 1;
            }
            fdb = argv[i];
            continue;
        }
        if (strcmp(argv[i], "--fda-geom") == 0) {
            if (++i >= argc) {
                usage(argv[0]);
                return 1;
            }
            fda_geom = argv[i];
            continue;
        }
        if (strcmp(argv[i], "--fdb-geom") == 0) {
            if (++i >= argc) {
                usage(argv[0]);
                return 1;
            }
            fdb_geom = argv[i];
            continue;
        }
        if (strcmp(argv[i], "--hda") == 0) {
            if (++i >= argc) {
                usage(argv[0]);
                return 1;
            }
            hda = argv[i];
            continue;
        }
        if (strcmp(argv[i], "--hdb") == 0) {
            if (++i >= argc) {
                usage(argv[0]);
                return 1;
            }
            hdb = argv[i];
            continue;
        }
        if (strcmp(argv[i], "--hostfs") == 0) {
            if (++i >= argc) {
                usage(argv[0]);
                return 1;
            }
            hostfs_dir = argv[i];
            continue;
        }
        if (strcmp(argv[i], "--lpt") == 0) {
            if (++i >= argc) {
                usage(argv[0]);
                return 1;
            }
            lpt_path = argv[i];
            continue;
        }
        if (strcmp(argv[i], "--lpt-audio") == 0) {
            if (++i >= argc) {
                usage(argv[0]);
                return 1;
            }
            if (strcmp(argv[i], "covox") == 0)
                lptdac_mode = LPTDAC_COVOX;
            else if (strcmp(argv[i], "disney") == 0)
                lptdac_mode = LPTDAC_DISNEY;
            else {
                fprintf(stderr, "idealpc: --lpt-audio must be covox or disney\n");
                return 1;
            }
            continue;
        }
        if (strcmp(argv[i], "--adlib") == 0) {
            adlib_enabled = true;
            continue;
        }
        if (strcmp(argv[i], "--sb") == 0) {
            sb_enabled = true;
            continue;
        }
        if (strcmp(argv[i], "--cmos") == 0) {
            if (++i >= argc) {
                usage(argv[0]);
                return 1;
            }
            cmos_path = argv[i];
            continue;
        }
        if (strcmp(argv[i], "--com1") == 0) {
            if (++i >= argc) {
                usage(argv[0]);
                return 1;
            }
            com1_spec = argv[i];
            continue;
        }
        if (strcmp(argv[i], "--com2") == 0) {
            if (++i >= argc) {
                usage(argv[0]);
                return 1;
            }
            com2_spec = argv[i];
            continue;
        }
        if (strcmp(argv[i], "--cga") == 0) {
            use_cga = true;
            use_mda = false;    /* override any adapter set in the config */
            continue;
        }
        if (strcmp(argv[i], "--mda") == 0) {
            use_mda = true;
            use_cga = false;
            continue;
        }
        if (strcmp(argv[i], "--ega") == 0) {
            use_ega = true;
            use_cga = false;
            use_mda = false;
            continue;
        }
        if (strcmp(argv[i], "--ega-rom") == 0) {
            if (++i >= argc) {
                usage(argv[0]);
                return 1;
            }
            ega_rom = argv[i];
            continue;
        }
        if (strcmp(argv[i], "--ega-monitor") == 0) {
            if (++i >= argc) {
                usage(argv[0]);
                return 1;
            }
            if (strcmp(argv[i], "ega") == 0)
                ega_monitor = ATI_MON_EGA;
            else if (strcmp(argv[i], "multisync") == 0)
                ega_monitor = ATI_MON_MULTISYNC;
            else {
                fprintf(stderr, "idealpc: --ega-monitor expects ega or "
                    "multisync\n");
                return 1;
            }
            continue;
        }
        if (strcmp(argv[i], "--ega-enhanced") == 0) {
            if (++i >= argc) {
                usage(argv[0]);
                return 1;
            }
            if (strcmp(argv[i], "on") == 0)
                ega_enhanced = true;
            else if (strcmp(argv[i], "off") == 0)
                ega_enhanced = false;
            else {
                fprintf(stderr, "idealpc: --ega-enhanced expects on or off\n");
                return 1;
            }
            continue;
        }
        if (strcmp(argv[i], "--phosphor") == 0) {
            if (++i >= argc) {
                usage(argv[0]);
                return 1;
            }
            if (strcmp(argv[i], "amber") == 0)
                mono_phosphor = 0;
            else if (strcmp(argv[i], "green") == 0)
                mono_phosphor = 1;
            else if (strcmp(argv[i], "white") == 0)
                mono_phosphor = 2;
            else {
                fprintf(stderr, "idealpc: --phosphor expects amber, green, or white\n");
                return 1;
            }
            continue;
        }
        if (strcmp(argv[i], "--ext") == 0) {
            if (++i >= argc) {
                usage(argv[0]);
                return 1;
            }
            char *end;
            long kb = strtol(argv[i], &end, 10);
            if (*end != '\0' || kb < 0) {
                fprintf(stderr, "idealpc: --ext expects extended memory in KB\n");
                return 1;
            }
            ext_kb = (int)kb;
            continue;
        }
        if (strncmp(argv[i], "--debug=", 8) == 0) {
            debug_str = argv[i] + 8;
            continue;
        }
        if (strcmp(argv[i], "--keys") == 0) {
            if (++i >= argc) {
                fprintf(stderr, "idealpc: --keys expects a scancode script\n");
                return 1;
            }
            keys_hex = argv[i];
            continue;
        }
        if (argv[i][0] == '-') {
            fprintf(stderr, "idealpc: unknown argument: %s\n", argv[i]);
            usage(argv[0]);
            return 1;
        }
        if (positional == 0)
            bios_even = argv[i];
        else if (positional == 1)
            bios_odd = argv[i];
        positional++;
    }

    if (!bios_flat && !(bios_even && bios_odd)) {
        usage(argv[0]);
        return 1;
    }

    idealpc_t pc;
    if (idealpc_init(&pc, 640, ext_kb) != 0) {
        fprintf(stderr, "idealpc: out of memory\n");
        return 1;
    }

    /* debug flags: --debug=<chars> overrides the IDEALPC_DEBUG environment */
    if (!debug_str)
        debug_str = getenv("IDEALPC_DEBUG");
    pc.debug = dbg_parse(debug_str);

    /* --keys: decode the hex scancode script (set-2 bytes, whitespace and
     * ':' ignored) into a buffer the run loop feeds one byte per frame. */
    static uint8_t keybuf[256];
    if (keys_hex) {
        int n = 0, hi = -1;
        for (const char *p = keys_hex; *p && n < (int)sizeof(keybuf); p++) {
            int d;
            if (*p == ' ' || *p == ':' || *p == ',')
                continue;
            if (*p >= '0' && *p <= '9') d = *p - '0';
            else if (*p >= 'a' && *p <= 'f') d = *p - 'a' + 10;
            else if (*p >= 'A' && *p <= 'F') d = *p - 'A' + 10;
            else {
                fprintf(stderr, "idealpc: --keys: bad hex digit '%c'\n", *p);
                return 1;
            }
            if (hi < 0) hi = d;
            else { keybuf[n++] = (uint8_t)((hi << 4) | d); hi = -1; }
        }
        if (hi >= 0) {
            fprintf(stderr, "idealpc: --keys: odd number of hex digits\n");
            return 1;
        }
        pc.inject_keys = keybuf;
        pc.inject_len = n;
        pc.inject_pos = 0;
        pc.inject_delay = 300;  /* ~5 s: clear POST and the Setup prompt window */
    }

    /* back the CMOS with a file before any geometry is recorded, so saved
     * settings load first and the attached images still set their own */
    if (cmos_path)
        cmos_attach_backing(&pc.cmos, cmos_path);

    int rc;
    if (bios_flat)
        rc = idealpc_load_bios(&pc, bios_flat);
    else
        rc = idealpc_load_bios_split(&pc, bios_even, bios_odd);
    if (rc != 0) {
        idealpc_cleanup(&pc);
        return 1;
    }

    /* pick the equipment-byte convention the loaded BIOS expects */
    cmos_detect_equip(&pc.cmos, pc.bus.rom, pc.bus.rom_size);

    if (fda && idealpc_load_floppy(&pc, 0, fda) != 0) {
        idealpc_cleanup(&pc);
        return 1;
    }
    if (fdb && idealpc_load_floppy(&pc, 1, fdb) != 0) {
        idealpc_cleanup(&pc);
        return 1;
    }
    if (fda_geom && !floppy_geom_apply(&pc, 0, fda_geom)) {
        idealpc_cleanup(&pc);
        return 1;
    }
    if (fdb_geom && !floppy_geom_apply(&pc, 1, fdb_geom)) {
        idealpc_cleanup(&pc);
        return 1;
    }
    if (hda && idealpc_load_hdd(&pc, 0, hda) != 0) {
        idealpc_cleanup(&pc);
        return 1;
    }
    if (hdb && idealpc_load_hdd(&pc, 1, hdb) != 0) {
        idealpc_cleanup(&pc);
        return 1;
    }

    /* match the CMOS floppy configuration to the inserted images, so a run
     * with only a hard disk boots from C: instead of stalling on an empty A: */
    cmos_set_floppy(&pc.cmos, pc.fdc.drive[0].inserted,
        pc.fdc.drive[1].inserted);

    /* select the display adapter and tell the BIOS its type through CMOS. MDA
     * and Hercules are both 80x25 monochrome as far as the equipment byte is
     * concerned. */
    pc.use_cga = use_cga;
    pc.use_mda = use_mda;
    pc.use_ega = use_ega;
    pc.ega_monitor = ega_monitor;
    pc.ega_enhanced = ega_enhanced;
    pc.mono_phosphor = mono_phosphor;
    if (use_ega)
        cmos_set_video_ega(&pc.cmos);
    else
        cmos_set_video(&pc.cmos, use_cga);

    /* map the EGA option ROM so the BIOS scan finds it and it hooks INT 10h */
    if (use_ega) {
        if (!ega_rom)
            fprintf(stderr, "idealpc: --ega needs --ega-rom to be reachable "
                "from DOS\n");
        else if (bus_load_option_rom(&pc.bus, ega_rom, 0xC0000) != 0) {
            idealpc_cleanup(&pc);
            return 1;
        }
    }

    /* advertise the installed extended memory so POST sizes it and INT 15h
     * AH=88h reports it; the bus already backs it with real RAM */
    cmos_set_ext_mem(&pc.cmos, ext_kb);

    if (hostfs_dir)
        idealpc_mount_hostfs(&pc, 0, hostfs_dir);

    if (lpt_path && lpt_attach_sink(&pc.lpt[0], lpt_path) != 0)
        fprintf(stderr, "idealpc: cannot open LPT sink %s\n", lpt_path);

    pc.lptdac_mode = lptdac_mode;
    pc.adlib_enabled = adlib_enabled;
    pc.sb_enabled = sb_enabled;

    /* attach the serial backends; COM1 keeps its mouse unless overridden */
    if (com1_spec && !serial_apply(&pc, 0, com1_spec)) {
        idealpc_cleanup(&pc);
        return 1;
    }
    if (com2_spec && !serial_apply(&pc, 1, com2_spec)) {
        idealpc_cleanup(&pc);
        return 1;
    }

    idealpc_reset(&pc);
    rc = run_machine(&pc);
    idealpc_cleanup(&pc);
    cfg_free(&sink);
    return rc;
}
