#ifndef VIDEO_SOURCE_H
#define VIDEO_SOURCE_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

struct video_source_config {
    const char *input_path;
    uint32_t width;
    uint32_t height;
    uint32_t fps;
    bool loop;
};

struct video_source_frame {
    uint8_t *data;
    size_t data_len;
    uint32_t width;
    uint32_t height;
    uint64_t frame_index;
    int64_t pts_us;
};

struct video_source;

int video_source_open(const struct video_source_config *cfg, struct video_source **out);
int video_source_next_frame(struct video_source *src, struct video_source_frame *out);
void video_source_close(struct video_source *src);

#endif
