/* egacard.h - EGA card: the planar core wired to the bus and an SDL window */
#ifndef EGACARD_H
#define EGACARD_H

#include <stdint.h>
#include <stdbool.h>

#include "ega.h"
#include "atiega.h"
#include "vout.h"

struct idealpc;

/*
 * The host side of the EGA: it owns the planar core (ega_t), claims the video
 * aperture and the EGA I/O ports on the bus, and drives an SDL window. The
 * core is pure; this wires it to the machine and renders a frame. The struct is
 * large (the four planes live in ega_t), so the caller heap-allocates it.
 */
typedef struct egacard {
    ega_t ega;
    atiega_t ati;               /* ATI Wonder 800 extension registers */
    ega_t scratch;              /* frame-start register snapshot for the replay */
    ega_journal_t journal;      /* register writes recorded during the frame */
    uint64_t frame_start_cycle; /* CPU cycle at the start of the current frame */
    bool frame_primed;          /* a frame-start snapshot has been taken */
    struct idealpc *pc;
    struct vout out;
    int fb_w;                   /* current window geometry */
    int fb_h;
    uint8_t herc_mode;          /* Hercules mode-control latch (port 3B8h) */
    uint8_t cga_mode;           /* CGA mode-control latch (port 3D8h) */
    uint32_t *fb;               /* RGBA framebuffer, EGA_MAX_W x EGA_MAX_H */
    ega_frame_t frame;
    bool present;
} egacard_t;

/* Wire the card to the machine: register the aperture and the I/O ports. */
void egacard_init(egacard_t *ec, struct idealpc *pc);

/* Open the display window. Returns 0, or -1 on SDL failure. */
int egacard_open(egacard_t *ec, const char *title);

/* Build and present one frame from the current register and plane state. */
void egacard_run(egacard_t *ec);

/* Tear down the window and free the framebuffer. */
void egacard_close(egacard_t *ec);

#endif /* EGACARD_H */
