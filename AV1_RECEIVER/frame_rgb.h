#ifndef FRAME_RGB_H
#define FRAME_RGB_H

#include "frame_yuv.h"

#include <stddef.h>
#include <stdint.h>

struct frame_rgb_converter;

int frame_rgb_converter_create(struct frame_rgb_converter **out);
void frame_rgb_converter_destroy(struct frame_rgb_converter *conv);

int frame_rgb_convert(struct frame_rgb_converter *conv,
                      const struct frame_yuv420 *frame,
                      const uint8_t **rgb_out,
                      size_t *rgb_size_out,
                      uint32_t *stride_out);

#endif
