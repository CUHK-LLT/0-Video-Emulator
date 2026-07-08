#ifndef FRAME_REASM_H
#define FRAME_REASM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct frame_reasm_frame {
    bool complete;
    uint64_t frame_id;
    uint32_t temporal_unit_id;
    uint8_t spatial_id;
    uint8_t temporal_id;
    uint64_t deadline_us;
    uint8_t priority;
    uint16_t dep_frame_diffs;
    uint32_t frame_packet_count;
    uint32_t received_packets;
    size_t frame_size;
    size_t payload_stride;
    uint8_t *data;
};

struct frame_reasm;

int frame_reasm_create(size_t slots, size_t payload_stride, size_t max_frame_bytes, struct frame_reasm **out);
void frame_reasm_destroy(struct frame_reasm *r);
int frame_reasm_insert(struct frame_reasm *r,
                       uint64_t frame_id,
                       uint32_t temporal_unit_id,
                       uint8_t spatial_id,
                       uint8_t temporal_id,
                       uint64_t deadline_us,
                       uint8_t priority,
                       uint16_t dep_frame_diffs,
                       uint32_t packet_id,
                       uint32_t frame_packet_count,
                       size_t payload_len,
                       size_t payload_stride,
                       const uint8_t *payload,
                       struct frame_reasm_frame **out_frame);
void frame_reasm_release_frame(struct frame_reasm *r, struct frame_reasm_frame *frame);
struct frame_reasm_frame *frame_reasm_find_complete(struct frame_reasm *r,
                                                    uint32_t temporal_unit_id,
                                                    int max_spatial_id);

#endif
