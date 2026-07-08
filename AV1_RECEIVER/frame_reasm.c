#include "frame_reasm.h"

#include <stdlib.h>
#include <string.h>

struct frame_reasm_slot {
    bool valid;
    bool *packet_seen;
    size_t packet_seen_cap;
    struct frame_reasm_frame frame;
};

struct frame_reasm {
    size_t slots_count;
    size_t payload_stride;
    size_t max_frame_bytes;
    size_t max_packets;
    struct frame_reasm_slot *slots;
};

static void slot_reset(struct frame_reasm *r, struct frame_reasm_slot *slot)
{
    if (!r || !slot) {
        return;
    }
    bool *seen = slot->packet_seen;
    size_t seen_cap = slot->packet_seen_cap;
    uint8_t *data = slot->frame.data;
    if (seen && seen_cap > 0u) {
        memset(seen, 0, seen_cap * sizeof(bool));
    }
    memset(slot, 0, sizeof(*slot));
    slot->packet_seen = seen;
    slot->packet_seen_cap = seen_cap;
    slot->frame.data = data;
}

static int ensure_packet_seen_cap(struct frame_reasm_slot *slot, size_t packet_count)
{
    if (!slot || packet_count == 0u) {
        return -1;
    }
    if (slot->packet_seen_cap >= packet_count) {
        memset(slot->packet_seen, 0, slot->packet_seen_cap * sizeof(bool));
        return 0;
    }
    bool *next = (bool *)realloc(slot->packet_seen, packet_count * sizeof(bool));
    if (!next) {
        return -1;
    }
    slot->packet_seen = next;
    slot->packet_seen_cap = packet_count;
    memset(slot->packet_seen, 0, slot->packet_seen_cap * sizeof(bool));
    return 0;
}

int frame_reasm_create(size_t slots, size_t payload_stride, size_t max_frame_bytes, struct frame_reasm **out)
{
    if (!out || slots == 0u || payload_stride == 0u || max_frame_bytes < payload_stride) {
        return -1;
    }
    struct frame_reasm *r = (struct frame_reasm *)calloc(1u, sizeof(*r));
    if (!r) {
        return -1;
    }
    r->slots_count = slots;
    r->payload_stride = payload_stride;
    r->max_frame_bytes = max_frame_bytes;
    r->max_packets = (max_frame_bytes + payload_stride - 1u) / payload_stride;
    r->slots = (struct frame_reasm_slot *)calloc(slots, sizeof(*r->slots));
    if (!r->slots) {
        frame_reasm_destroy(r);
        return -1;
    }
    for (size_t i = 0; i < slots; ++i) {
        r->slots[i].packet_seen = (bool *)calloc(r->max_packets, sizeof(bool));
        r->slots[i].packet_seen_cap = r->max_packets;
        r->slots[i].frame.data = (uint8_t *)malloc(max_frame_bytes);
        if (!r->slots[i].packet_seen || !r->slots[i].frame.data) {
            frame_reasm_destroy(r);
            return -1;
        }
    }
    *out = r;
    return 0;
}

void frame_reasm_destroy(struct frame_reasm *r)
{
    if (!r) {
        return;
    }
    if (r->slots) {
        for (size_t i = 0; i < r->slots_count; ++i) {
            free(r->slots[i].packet_seen);
            free(r->slots[i].frame.data);
        }
    }
    free(r->slots);
    free(r);
}

static struct frame_reasm_slot *find_or_create_slot(struct frame_reasm *r,
                                                    uint64_t frame_id,
                                                    uint8_t spatial_id,
                                                    uint32_t frame_packet_count,
                                                    size_t payload_stride)
{
    size_t free_idx = r->slots_count;
    for (size_t i = 0; i < r->slots_count; ++i) {
        if (r->slots[i].valid &&
            r->slots[i].frame.frame_id == frame_id &&
            r->slots[i].frame.spatial_id == spatial_id) {
            return &r->slots[i];
        }
        if (!r->slots[i].valid && free_idx == r->slots_count) {
            free_idx = i;
        }
    }

    size_t idx = free_idx != r->slots_count ? free_idx : (size_t)(frame_id % r->slots_count);
    slot_reset(r, &r->slots[idx]);
    if (ensure_packet_seen_cap(&r->slots[idx], frame_packet_count) != 0) {
        return NULL;
    }
    r->slots[idx].valid = true;
    r->slots[idx].frame.frame_id = frame_id;
    r->slots[idx].frame.spatial_id = spatial_id;
    r->slots[idx].frame.frame_packet_count = frame_packet_count;
    r->slots[idx].frame.payload_stride = payload_stride;
    return &r->slots[idx];
}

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
                       struct frame_reasm_frame **out_frame)
{
    if (out_frame) {
        *out_frame = NULL;
    }
    if (!r || !payload || frame_packet_count == 0u || packet_id >= frame_packet_count) {
        return -1;
    }
    if (payload_stride == 0u) {
        payload_stride = r->payload_stride;
    }
    if (payload_len > payload_stride || payload_stride > r->max_frame_bytes) {
        return -1;
    }
    size_t max_packets = (r->max_frame_bytes + payload_stride - 1u) / payload_stride;
    if ((size_t)frame_packet_count > max_packets) {
        return -1;
    }
    size_t off = (size_t)packet_id * payload_stride;
    if (off + payload_len > r->max_frame_bytes) {
        return -1;
    }

    struct frame_reasm_slot *slot = find_or_create_slot(r, frame_id, spatial_id, frame_packet_count, payload_stride);
    if (!slot) {
        return -1;
    }
    struct frame_reasm_frame *f = &slot->frame;
    f->temporal_unit_id = temporal_unit_id;
    f->temporal_id = temporal_id;
    f->deadline_us = deadline_us;
    f->priority = priority;
    f->dep_frame_diffs = dep_frame_diffs;
    f->frame_packet_count = frame_packet_count;

    if (!slot->packet_seen[packet_id]) {
        memcpy(f->data + off, payload, payload_len);
        slot->packet_seen[packet_id] = true;
        f->received_packets++;
        if (off + payload_len > f->frame_size) {
            f->frame_size = off + payload_len;
        }
    }

    f->complete = f->received_packets >= f->frame_packet_count;
    if (f->complete && out_frame) {
        *out_frame = f;
    }
    return 0;
}

void frame_reasm_release_frame(struct frame_reasm *r, struct frame_reasm_frame *frame)
{
    if (!r || !frame) {
        return;
    }
    for (size_t i = 0; i < r->slots_count; ++i) {
        if (&r->slots[i].frame == frame) {
            slot_reset(r, &r->slots[i]);
            return;
        }
    }
}

struct frame_reasm_frame *frame_reasm_find_complete(struct frame_reasm *r,
                                                    uint32_t temporal_unit_id,
                                                    int max_spatial_id)
{
    if (!r) {
        return NULL;
    }
    struct frame_reasm_frame *best = NULL;
    for (size_t i = 0; i < r->slots_count; ++i) {
        struct frame_reasm_frame *f = &r->slots[i].frame;
        if (!r->slots[i].valid || !f->complete || f->temporal_unit_id != temporal_unit_id) {
            continue;
        }
        if (max_spatial_id >= 0 && f->spatial_id > (uint8_t)max_spatial_id) {
            continue;
        }
        if (!best || f->spatial_id > best->spatial_id ||
            (f->spatial_id == best->spatial_id && f->temporal_id > best->temporal_id)) {
            best = f;
        }
    }
    return best;
}
