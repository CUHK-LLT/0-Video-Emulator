#ifndef AV1_DECODER_H
#define AV1_DECODER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define AV1_MAX_DECODE_LAYERS 4u
#define AV1_IMAGE_PLANE_COUNT 3u

struct av1_decoded_frame_info {
    uint32_t width;
    uint32_t height;
    uint64_t frame_index;
};

struct av1_decoded_layer_info {
    bool decoded;
    uint32_t width;
    uint32_t height;
    uint64_t frame_index;
};

struct av1_decoded_superframe_info {
    uint32_t decoded_layer_count;
    struct av1_decoded_layer_info layers[AV1_MAX_DECODE_LAYERS];
};

struct av1_decoded_image_view {
    uint32_t width;
    uint32_t height;
    bool high_bit_depth;
    unsigned int bit_depth;
    int stride[AV1_IMAGE_PLANE_COUNT];
    const uint8_t *planes[AV1_IMAGE_PLANE_COUNT];
    uint64_t frame_index;
};

struct av1_decoder;
typedef int (*av1_decoded_layer_callback)(size_t layer_idx,
                                          const struct av1_decoded_image_view *view,
                                          void *user);

int av1_decoder_open(unsigned int threads, int operating_point, bool output_all_layers, struct av1_decoder **out);
int av1_decoder_set_operating_point(struct av1_decoder *dec, int operating_point);
int av1_decoder_decode(struct av1_decoder *dec,
                       const uint8_t *data,
                       size_t len,
                       struct av1_decoded_frame_info *info);
int av1_decoder_decode_layers(struct av1_decoder *dec,
                              const uint8_t *data,
                              size_t len,
                              av1_decoded_layer_callback on_layer,
                              void *on_layer_user,
                              struct av1_decoded_superframe_info *info);
void av1_decoder_close(struct av1_decoder *dec);

#endif
