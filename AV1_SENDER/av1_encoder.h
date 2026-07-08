#ifndef AV1_ENCODER_H
#define AV1_ENCODER_H

#include <stddef.h>
#include <stdint.h>

#define AV1_MAX_ENC_LAYERS 4u

struct av1_encoder_config {
    uint32_t width;
    uint32_t height;
    uint32_t fps;
    uint32_t bitrate_kbps;
    int cq_level;
    uint32_t cpu_used;
    uint32_t keyframe_interval;
    uint32_t spatial_layers;
    uint32_t temporal_layers;
};

struct av1_encoded_frame {
    uint8_t *data;
    size_t len;
    size_t cap;
    uint64_t frame_index;
    int is_keyframe;
};

struct av1_encoded_layer {
    uint8_t *data;
    size_t len;
    size_t cap;
    uint64_t frame_index;
    uint8_t spatial_id;
    uint8_t temporal_id;
    int is_keyframe;
    uint32_t width;
    uint32_t height;
};

struct av1_encoded_superframe {
    uint64_t frame_index;
    uint32_t layer_count;
    struct av1_encoded_layer layers[AV1_MAX_ENC_LAYERS];
};

struct av1_encoder;

int av1_encoder_open(const struct av1_encoder_config *cfg, struct av1_encoder **out);
int av1_encoder_set_bitrate(struct av1_encoder *enc, uint32_t bitrate_kbps);
int av1_encoder_encode(struct av1_encoder *enc,
                       const uint8_t *i420,
                       uint64_t frame_index,
                       struct av1_encoded_frame *out);
int av1_encoder_encode_svc(struct av1_encoder *enc,
                           const uint8_t *i420,
                           uint64_t frame_index,
                           struct av1_encoded_superframe *out);
void av1_encoded_frame_release(struct av1_encoded_frame *frame);
void av1_encoded_superframe_release(struct av1_encoded_superframe *sf);
void av1_encoder_close(struct av1_encoder *enc);

#endif
