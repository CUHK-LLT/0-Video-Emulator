#ifndef FRAME_DISPLAY_H
#define FRAME_DISPLAY_H

#include "frame_yuv.h"

#include <stdbool.h>

struct frame_display;

int frame_display_open(const char *title, struct frame_display **out);
void frame_display_close(struct frame_display *disp);
void frame_display_set_uv_swap(struct frame_display *disp, bool uv_swap);
int frame_display_poll(struct frame_display *disp);
int frame_display_show_yuv(struct frame_display *disp, const struct frame_yuv420 *frame);

#endif
