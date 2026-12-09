/* vout.c - shared SDL3 video output for the display adapters */
#include <SDL3/SDL.h>
#include "vout.h"

int vout_open(struct vout *v, const char *title, int fb_w, int fb_h,
    int win_w, int win_h)
{
    v->fb_w = fb_w;
    v->fb_h = fb_h;

    v->window = SDL_CreateWindow(title, win_w, win_h, 0);
    if (!v->window)
        return -1;

    v->renderer = SDL_CreateRenderer(v->window, NULL);
    if (!v->renderer) {
        vout_close(v);
        return -1;
    }
    /* Keep the display at its native logical size; scale to the window. */
    SDL_SetRenderLogicalPresentation(v->renderer, fb_w, fb_h,
        SDL_LOGICAL_PRESENTATION_LETTERBOX);

    v->texture = SDL_CreateTexture(v->renderer, SDL_PIXELFORMAT_RGBA32,
        SDL_TEXTUREACCESS_STREAMING, fb_w, fb_h);
    if (!v->texture) {
        vout_close(v);
        return -1;
    }
    SDL_SetTextureScaleMode(v->texture, SDL_SCALEMODE_NEAREST);
    return 0;
}

void vout_close(struct vout *v)
{
    if (v->texture) {
        SDL_DestroyTexture(v->texture);
        v->texture = NULL;
    }
    if (v->renderer) {
        SDL_DestroyRenderer(v->renderer);
        v->renderer = NULL;
    }
    if (v->window) {
        SDL_DestroyWindow(v->window);
        v->window = NULL;
    }
}

void vout_present(struct vout *v, const uint32_t *fb)
{
    if (!v->texture)
        return;
    SDL_UpdateTexture(v->texture, NULL, fb, v->fb_w * (int)sizeof(uint32_t));
    SDL_RenderClear(v->renderer);
    SDL_RenderTexture(v->renderer, v->texture, NULL, NULL);
    SDL_RenderPresent(v->renderer);
}
