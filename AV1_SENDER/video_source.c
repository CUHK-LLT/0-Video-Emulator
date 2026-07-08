#include "video_source.h"

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/imgutils.h>
#include <libavutil/rational.h>
#include <libswscale/swscale.h>

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct video_source {
    struct video_source_config cfg;
    AVFormatContext *fmt;
    AVCodecContext *dec;
    AVPacket *pkt;
    AVFrame *decoded;
    struct SwsContext *sws;
    int stream_index;
    AVRational stream_time_base;
    double source_fps;
    uint64_t decoded_frames;
    uint64_t emitted_frames;
    double next_emit_time_s;
    uint8_t *scaled_data[4];
    uint8_t *scaled_buf;
    int scaled_linesize[4];
    size_t scaled_buf_len;
};

static char *copy_string(const char *s)
{
    if (!s) {
        return NULL;
    }
    size_t n = strlen(s) + 1u;
    char *out = (char *)malloc(n);
    if (out) {
        memcpy(out, s, n);
    }
    return out;
}

static double rational_to_double(AVRational r)
{
    if (r.num <= 0 || r.den <= 0) {
        return 0.0;
    }
    return (double)r.num / (double)r.den;
}

static int video_source_open_demuxer(struct video_source *src)
{
    int rc = avformat_open_input(&src->fmt, src->cfg.input_path, NULL, NULL);
    if (rc < 0) {
        return rc;
    }
    rc = avformat_find_stream_info(src->fmt, NULL);
    if (rc < 0) {
        return rc;
    }

    rc = av_find_best_stream(src->fmt, AVMEDIA_TYPE_VIDEO, -1, -1, NULL, 0);
    if (rc < 0) {
        return rc;
    }
    src->stream_index = rc;

    AVStream *st = src->fmt->streams[src->stream_index];
    const AVCodec *codec = avcodec_find_decoder(st->codecpar->codec_id);
    if (!codec) {
        return AVERROR_DECODER_NOT_FOUND;
    }

    src->dec = avcodec_alloc_context3(codec);
    if (!src->dec) {
        return AVERROR(ENOMEM);
    }
    rc = avcodec_parameters_to_context(src->dec, st->codecpar);
    if (rc < 0) {
        return rc;
    }
    rc = avcodec_open2(src->dec, codec, NULL);
    if (rc < 0) {
        return rc;
    }

    src->stream_time_base = st->time_base;
    src->source_fps = rational_to_double(st->avg_frame_rate);
    if (src->source_fps <= 0.0) {
        src->source_fps = rational_to_double(st->r_frame_rate);
    }
    if (src->source_fps <= 0.0) {
        src->source_fps = (double)src->cfg.fps;
    }

    src->sws = sws_getContext(src->dec->width,
                              src->dec->height,
                              src->dec->pix_fmt,
                              (int)src->cfg.width,
                              (int)src->cfg.height,
                              AV_PIX_FMT_YUV420P,
                              SWS_BILINEAR,
                              NULL,
                              NULL,
                              NULL);
    if (!src->sws) {
        return AVERROR(EINVAL);
    }
    return 0;
}

static void video_source_close_demuxer(struct video_source *src)
{
    if (!src) {
        return;
    }
    sws_freeContext(src->sws);
    src->sws = NULL;
    avcodec_free_context(&src->dec);
    avformat_close_input(&src->fmt);
    src->stream_index = -1;
}

static int video_source_rewind(struct video_source *src)
{
    video_source_close_demuxer(src);
    src->decoded_frames = 0;
    src->next_emit_time_s = 0.0;
    return video_source_open_demuxer(src);
}

int video_source_open(const struct video_source_config *cfg, struct video_source **out)
{
    if (!cfg || !out || !cfg->input_path || cfg->width == 0u || cfg->height == 0u || cfg->fps == 0u) {
        return -1;
    }

    struct video_source *src = (struct video_source *)calloc(1u, sizeof(*src));
    if (!src) {
        return -1;
    }
    src->cfg = *cfg;
    src->cfg.input_path = copy_string(cfg->input_path);
    src->stream_index = -1;
    src->pkt = av_packet_alloc();
    src->decoded = av_frame_alloc();
    if (!src->cfg.input_path || !src->pkt || !src->decoded) {
        video_source_close(src);
        return -1;
    }

    int buf_len = av_image_alloc(src->scaled_data,
                                 src->scaled_linesize,
                                 (int)cfg->width,
                                 (int)cfg->height,
                                 AV_PIX_FMT_YUV420P,
                                 1);
    if (buf_len < 0) {
        video_source_close(src);
        return -1;
    }
    src->scaled_buf = src->scaled_data[0];
    src->scaled_buf_len = (size_t)buf_len;

    if (video_source_open_demuxer(src) < 0) {
        video_source_close(src);
        return -1;
    }
    *out = src;
    return 0;
}

static double decoded_frame_time_s(const struct video_source *src)
{
    int64_t ts = src->decoded->best_effort_timestamp;
    if (ts != AV_NOPTS_VALUE && src->stream_time_base.den != 0) {
        return (double)ts * rational_to_double(src->stream_time_base);
    }
    return (double)src->decoded_frames / src->source_fps;
}

static int emit_scaled_frame(struct video_source *src, struct video_source_frame *out)
{
    sws_scale(src->sws,
              (const uint8_t *const *)src->decoded->data,
              src->decoded->linesize,
              0,
              src->dec->height,
              src->scaled_data,
              src->scaled_linesize);

    memset(out, 0, sizeof(*out));
    out->data = src->scaled_buf;
    out->data_len = src->scaled_buf_len;
    out->width = src->cfg.width;
    out->height = src->cfg.height;
    out->frame_index = src->emitted_frames++;
    out->pts_us = (int64_t)(src->next_emit_time_s * 1000000.0);
    src->next_emit_time_s += 1.0 / (double)src->cfg.fps;
    return 1;
}

static int should_emit_decoded_frame(struct video_source *src)
{
    double t = decoded_frame_time_s(src);
    if ((double)src->cfg.fps >= src->source_fps) {
        return 1;
    }
    return t + 0.000001 >= src->next_emit_time_s;
}

int video_source_next_frame(struct video_source *src, struct video_source_frame *out)
{
    if (!src || !out) {
        return -1;
    }

    for (;;) {
        int rc = av_read_frame(src->fmt, src->pkt);
        if (rc == AVERROR_EOF) {
            avcodec_send_packet(src->dec, NULL);
        } else if (rc < 0) {
            return -1;
        } else if (src->pkt->stream_index != src->stream_index) {
            av_packet_unref(src->pkt);
            continue;
        } else {
            rc = avcodec_send_packet(src->dec, src->pkt);
            av_packet_unref(src->pkt);
            if (rc < 0 && rc != AVERROR(EAGAIN)) {
                return -1;
            }
        }

        while ((rc = avcodec_receive_frame(src->dec, src->decoded)) == 0) {
            src->decoded_frames++;
            if (should_emit_decoded_frame(src)) {
                return emit_scaled_frame(src, out);
            }
            av_frame_unref(src->decoded);
        }

        if (rc == AVERROR_EOF) {
            if (src->cfg.loop && video_source_rewind(src) == 0) {
                continue;
            }
            return 0;
        }
        if (rc != AVERROR(EAGAIN)) {
            return -1;
        }
    }
}

void video_source_close(struct video_source *src)
{
    if (!src) {
        return;
    }
    video_source_close_demuxer(src);
    if (src->scaled_buf) {
        av_freep(&src->scaled_buf);
    }
    av_frame_free(&src->decoded);
    av_packet_free(&src->pkt);
    free((char *)src->cfg.input_path);
    free(src);
}
