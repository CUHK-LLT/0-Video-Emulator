#include "frame_rgb.h"

#include <libavutil/imgutils.h>
#include <libavutil/pixfmt.h>
#include <libswscale/swscale.h>

#include <stdlib.h>
#include <string.h>

struct frame_rgb_converter {
    struct SwsContext *sws;
    uint32_t width;
    uint32_t height;
    uint8_t *rgb_buf;
    size_t rgb_buf_len;
    int rgb_stride;
};

int frame_rgb_converter_create(struct frame_rgb_converter **out)
{
    if (!out) {
        return -1;
    }
    struct frame_rgb_converter *conv = (struct frame_rgb_converter *)calloc(1, sizeof(*conv));
    if (!conv) {
        return -1;
    }
    *out = conv;
    return 0;
}

void frame_rgb_converter_destroy(struct frame_rgb_converter *conv)
{
    if (!conv) {
        return;
    }
    sws_freeContext(conv->sws);
    free(conv->rgb_buf);
    free(conv);
}

static int frame_rgb_ensure_context(struct frame_rgb_converter *conv, uint32_t width, uint32_t height)
{
    if (!conv || width == 0u || height == 0u) {
        return -1;
    }
    if (conv->sws && conv->width == width && conv->height == height) {
        return 0;
    }

    sws_freeContext(conv->sws);
    conv->sws = sws_getContext((int)width,
                               (int)height,
                               AV_PIX_FMT_YUV420P,
                               (int)width,
                               (int)height,
                               AV_PIX_FMT_RGB24,
                               SWS_BILINEAR,
                               NULL,
                               NULL,
                               NULL);
    if (!conv->sws) {
        return -1;
    }

    const size_t needed = (size_t)width * (size_t)height * 3u;
    if (conv->rgb_buf_len < needed) {
        uint8_t *buf = (uint8_t *)realloc(conv->rgb_buf, needed);
        if (!buf) {
            return -1;
        }
        conv->rgb_buf = buf;
        conv->rgb_buf_len = needed;
    }

    conv->width = width;
    conv->height = height;
    conv->rgb_stride = (int)width * 3;
    return 0;
}

int frame_rgb_convert(struct frame_rgb_converter *conv,
                      const struct frame_yuv420 *frame,
                      const uint8_t **rgb_out,
                      size_t *rgb_size_out,
                      uint32_t *stride_out)
{
    if (!conv || !frame || !frame->valid || !rgb_out || !rgb_size_out || !stride_out) {
        return -1;
    }
    if (frame_rgb_ensure_context(conv, frame->width, frame->height) != 0) {
        return -1;
    }

    const uint8_t *src_planes[AV1_IMAGE_PLANE_COUNT];
    int src_stride[AV1_IMAGE_PLANE_COUNT];
    for (size_t plane = 0; plane < AV1_IMAGE_PLANE_COUNT; ++plane) {
        if (!frame->planes[plane]) {
            return -1;
        }
        src_planes[plane] = frame->planes[plane];
        src_stride[plane] = frame->stride[plane] > 0 ? frame->stride[plane] :
            (int)(plane == 0u ? frame->width : (frame->width + 1u) / 2u);
    }

    uint8_t *dst_planes[4] = {conv->rgb_buf, NULL, NULL, NULL};
    int dst_stride[4] = {conv->rgb_stride, 0, 0, 0};
    if (sws_scale(conv->sws, src_planes, src_stride, 0, (int)frame->height, dst_planes, dst_stride) <= 0) {
        return -1;
    }

    *rgb_out = conv->rgb_buf;
    *rgb_size_out = (size_t)conv->rgb_stride * (size_t)frame->height;
    *stride_out = (uint32_t)conv->rgb_stride;
    return 0;
}
