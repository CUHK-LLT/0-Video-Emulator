#include "frame_display.h"

#include <SDL2/SDL.h>
#include <libavutil/pixfmt.h>
#include <libswscale/swscale.h>

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

struct frame_display {
    SDL_Window *window;
    SDL_Renderer *renderer;
    SDL_Texture *texture;
    struct SwsContext *sws;
    uint8_t *rgb_buf;
    size_t rgb_buf_len;
    int rgb_stride;
    uint32_t tex_width;
    uint32_t tex_height;
    bool uv_swap;
    bool quit_requested;
};

static int display_ensure_texture(struct frame_display *disp, uint32_t width, uint32_t height)
{
    if (!disp) {
        return -1;
    }
    if (disp->texture && disp->tex_width == width && disp->tex_height == height) {
        return 0;
    }
    if (disp->texture) {
        SDL_DestroyTexture(disp->texture);
        disp->texture = NULL;
    }
    disp->texture = SDL_CreateTexture(disp->renderer,
                                       SDL_PIXELFORMAT_RGB24,
                                       SDL_TEXTUREACCESS_STREAMING,
                                       (int)width,
                                       (int)height);
    if (!disp->texture) {
        fprintf(stderr, "SDL_CreateTexture failed: %s\n", SDL_GetError());
        return -1;
    }
    disp->tex_width = width;
    disp->tex_height = height;
    return 0;
}

static int display_ensure_rgb_converter(struct frame_display *disp, uint32_t width, uint32_t height)
{
    if (!disp || width == 0u || height == 0u) {
        return -1;
    }

    disp->sws = sws_getCachedContext(disp->sws,
                                     (int)width,
                                     (int)height,
                                     AV_PIX_FMT_YUV420P,
                                     (int)width,
                                     (int)height,
                                     AV_PIX_FMT_RGB24,
                                     SWS_BILINEAR,
                                     NULL,
                                     NULL,
                                     NULL);
    if (!disp->sws) {
        fprintf(stderr, "sws_getCachedContext failed for display conversion\n");
        return -1;
    }

    disp->rgb_stride = (int)width * 3;
    const size_t needed = (size_t)disp->rgb_stride * (size_t)height;
    if (disp->rgb_buf_len < needed) {
        uint8_t *buf = (uint8_t *)realloc(disp->rgb_buf, needed);
        if (!buf) {
            return -1;
        }
        disp->rgb_buf = buf;
        disp->rgb_buf_len = needed;
    }
    return 0;
}

int frame_display_open(const char *title, struct frame_display **out)
{
    if (!out) {
        return -1;
    }

    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return -1;
    }

    struct frame_display *disp = (struct frame_display *)calloc(1, sizeof(*disp));
    if (!disp) {
        SDL_Quit();
        return -1;
    }

    disp->window = SDL_CreateWindow(title ? title : "VSE Receiver",
                                    SDL_WINDOWPOS_CENTERED,
                                    SDL_WINDOWPOS_CENTERED,
                                    1280,
                                    720,
                                    SDL_WINDOW_RESIZABLE | SDL_WINDOW_SHOWN);
    if (!disp->window) {
        fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
        free(disp);
        SDL_Quit();
        return -1;
    }

    disp->renderer = SDL_CreateRenderer(disp->window, -1, SDL_RENDERER_ACCELERATED);
    if (!disp->renderer) {
        fprintf(stderr, "SDL accelerated renderer unavailable, falling back to software: %s\n", SDL_GetError());
        disp->renderer = SDL_CreateRenderer(disp->window, -1, SDL_RENDERER_SOFTWARE);
    }
    if (!disp->renderer) {
        fprintf(stderr, "SDL_CreateRenderer failed: %s\n", SDL_GetError());
        SDL_DestroyWindow(disp->window);
        free(disp);
        SDL_Quit();
        return -1;
    }

    SDL_SetRenderDrawColor(disp->renderer, 0, 0, 0, 255);
    SDL_RenderClear(disp->renderer);
    SDL_RenderPresent(disp->renderer);
    SDL_RaiseWindow(disp->window);
    fprintf(stderr, "SDL display window opened: %ux%u\n", 1280u, 720u);

    *out = disp;
    return 0;
}

void frame_display_close(struct frame_display *disp)
{
    if (!disp) {
        return;
    }
    if (disp->texture) {
        SDL_DestroyTexture(disp->texture);
    }
    sws_freeContext(disp->sws);
    free(disp->rgb_buf);
    if (disp->renderer) {
        SDL_DestroyRenderer(disp->renderer);
    }
    if (disp->window) {
        SDL_DestroyWindow(disp->window);
    }
    free(disp);
    SDL_Quit();
}

void frame_display_set_uv_swap(struct frame_display *disp, bool uv_swap)
{
    if (disp) {
        disp->uv_swap = uv_swap;
    }
}

int frame_display_poll(struct frame_display *disp)
{
    if (!disp || disp->quit_requested) {
        return -1;
    }

    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
        if (ev.type == SDL_QUIT) {
            disp->quit_requested = true;
            return -1;
        }
        if (ev.type == SDL_KEYDOWN && ev.key.keysym.sym == SDLK_ESCAPE) {
            disp->quit_requested = true;
            return -1;
        }
    }
    return 0;
}

int frame_display_show_yuv(struct frame_display *disp, const struct frame_yuv420 *frame)
{
    if (!disp || !frame || !frame->valid || disp->quit_requested) {
        return -1;
    }
    if (!frame->planes[0] || !frame->planes[1] || !frame->planes[2]) {
        return -1;
    }
    if (display_ensure_texture(disp, frame->width, frame->height) != 0) {
        return -1;
    }
    if (display_ensure_rgb_converter(disp, frame->width, frame->height) != 0) {
        return -1;
    }

    const int y_pitch = frame->stride[0] > 0 ? frame->stride[0] : (int)frame->width;
    const int u_pitch = frame->stride[1] > 0 ? frame->stride[1] : (int)((frame->width + 1u) / 2u);
    const int v_pitch = frame->stride[2] > 0 ? frame->stride[2] : (int)((frame->width + 1u) / 2u);

    const uint8_t *src_planes[4] = {
        frame->planes[0],
        disp->uv_swap ? frame->planes[2] : frame->planes[1],
        disp->uv_swap ? frame->planes[1] : frame->planes[2],
        NULL,
    };
    const int src_stride[4] = {
        y_pitch,
        disp->uv_swap ? v_pitch : u_pitch,
        disp->uv_swap ? u_pitch : v_pitch,
        0,
    };
    uint8_t *dst_planes[4] = {disp->rgb_buf, NULL, NULL, NULL};
    int dst_stride[4] = {disp->rgb_stride, 0, 0, 0};
    if (sws_scale(disp->sws, src_planes, src_stride, 0, (int)frame->height, dst_planes, dst_stride) <= 0) {
        fprintf(stderr, "sws_scale failed for display conversion\n");
        return -1;
    }

    if (SDL_UpdateTexture(disp->texture, NULL, disp->rgb_buf, disp->rgb_stride) != 0) {
        fprintf(stderr, "SDL_UpdateTexture failed: %s\n", SDL_GetError());
        return -1;
    }

    SDL_RenderClear(disp->renderer);
    SDL_RenderCopy(disp->renderer, disp->texture, NULL, NULL);
    SDL_RenderPresent(disp->renderer);
    return 0;
}
