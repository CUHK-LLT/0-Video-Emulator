#ifndef FRAME_YUV_H
#define FRAME_YUV_H

#include "av1_decoder.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct frame_yuv420 {
    bool valid;
    uint32_t width;
    uint32_t height;
    int stride[AV1_IMAGE_PLANE_COUNT];
    size_t plane_size[AV1_IMAGE_PLANE_COUNT];
    uint8_t *planes[AV1_IMAGE_PLANE_COUNT];
    uint64_t frame_index;
    uint64_t temporal_unit_id;
    uint64_t available_ts_us;
    uint64_t generation;
    uint64_t last_written_generation;
};

#endif
