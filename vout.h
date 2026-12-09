/* vout.h - shared SDL3 video output for the display adapters
 *
 * The window, renderer, and streaming texture, their open/close lifecycle, and
 * the per-frame present path are identical across the display adapters. Only
 * the framebuffer size and the window's pixel aspect differ. Each adapter
 * embeds one of these and owns its own framebuffer; this holds the SDL objects
 * and drives them, so a new adapter does not copy the lifecycle again.
 */
#ifndef VOUT_H
#define VOUT_H

#include <stdint.h>

/*
 * The SDL object types are forward-declared as opaque handles so this header,
 * and the adapter headers that embed a struct vout, stay free of <SDL3/SDL.h>.
 * Only vout.c and the top-level application touch SDL itself, which keeps the
 * adapter cores (hgc.c, cga.c) host-independent and unit-testable without SDL.
 * A C11 typedef may be repeated, so a file that also includes SDL is fine.
 */
typedef struct SDL_Window SDL_Window;
typedef struct SDL_Renderer SDL_Renderer;
typedef struct SDL_Texture SDL_Texture;

struct vout {
    SDL_Window *window;
    SDL_Renderer *renderer;
    SDL_Texture *texture;
    int fb_w;       /* framebuffer and texture width in pixels */
    int fb_h;       /* framebuffer and texture height in pixels */
};

/*
 * Create the window at win_w x win_h, a renderer with letterboxed logical
 * presentation at fb_w x fb_h, and a streaming RGBA texture of fb_w x fb_h
 * scaled nearest-neighbour. Returns 0 on success, -1 on failure (SDL_GetError
 * has the reason and any partial objects are torn down). SDL_Init for the video
 * subsystem is the caller's responsibility.
 */
int vout_open(struct vout *v, const char *title, int fb_w, int fb_h,
    int win_w, int win_h);

/* Tear down the SDL objects. Safe on a zeroed or partly opened vout. */
void vout_close(struct vout *v);

/*
 * Upload the fb_w x fb_h RGBA framebuffer to the texture and present it. A
 * no-op when the texture was never created (headless render).
 */
void vout_present(struct vout *v, const uint32_t *fb);

#endif /* VOUT_H */
