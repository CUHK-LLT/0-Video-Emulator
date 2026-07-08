#include "av1_encoder.h"

#include <aom/aom_encoder.h>
#include <aom/aomcx.h>

#include <stdlib.h>
#include <string.h>

struct av1_encoder {
    aom_codec_ctx_t codec;
    aom_codec_enc_cfg_t cfg;
    uint32_t width;
    uint32_t height;
    uint32_t spatial_layers;
    uint32_t temporal_layers;
    uint32_t keyframe_interval;
    aom_svc_params_t svc;
    int svc_enabled;
};

static uint32_t clamp_u32(uint32_t v, uint32_t lo, uint32_t hi)
{
    if (v < lo) {
        return lo;
    }
    if (v > hi) {
        return hi;
    }
    return v;
}

static int append_bytes(struct av1_encoded_frame *frame, const uint8_t *data, size_t len)
{
    if (len == 0u) {
        return 0;
    }
    if (frame->len + len > frame->cap) {
        size_t next_cap = frame->cap ? frame->cap : 4096u;
        while (next_cap < frame->len + len) {
            next_cap *= 2u;
        }
        uint8_t *next = (uint8_t *)realloc(frame->data, next_cap);
        if (!next) {
            return -1;
        }
        frame->data = next;
        frame->cap = next_cap;
    }
    memcpy(frame->data + frame->len, data, len);
    frame->len += len;
    return 0;
}

static int append_layer_bytes(struct av1_encoded_layer *layer, const uint8_t *data, size_t len)
{
    if (len == 0u) {
        return 0;
    }
    if (layer->len + len > layer->cap) {
        size_t next_cap = layer->cap ? layer->cap : 4096u;
        while (next_cap < layer->len + len) {
            next_cap *= 2u;
        }
        uint8_t *next = (uint8_t *)realloc(layer->data, next_cap);
        if (!next) {
            return -1;
        }
        layer->data = next;
        layer->cap = next_cap;
    }
    memcpy(layer->data + layer->len, data, len);
    layer->len += len;
    return 0;
}

static void fill_svc_params(struct av1_encoder *enc, uint32_t bitrate_kbps)
{
    memset(&enc->svc, 0, sizeof(enc->svc));
    enc->svc.number_spatial_layers = (int)enc->spatial_layers;
    enc->svc.number_temporal_layers = (int)enc->temporal_layers;
    if (enc->svc.number_spatial_layers < 1) {
        enc->svc.number_spatial_layers = 1;
    }
    if (enc->svc.number_temporal_layers < 1) {
        enc->svc.number_temporal_layers = 1;
    }
    if (enc->svc.number_spatial_layers > AOM_MAX_SS_LAYERS) {
        enc->svc.number_spatial_layers = AOM_MAX_SS_LAYERS;
    }
    if (enc->svc.number_temporal_layers > AOM_MAX_TS_LAYERS) {
        enc->svc.number_temporal_layers = AOM_MAX_TS_LAYERS;
    }

    for (int i = 0; i < AOM_MAX_LAYERS; ++i) {
        enc->svc.min_quantizers[i] = 2;
        enc->svc.max_quantizers[i] = 56;
        enc->svc.layer_target_bitrate[i] = 1;
    }

    if (enc->svc.number_spatial_layers == 2 && enc->svc.number_temporal_layers == 1) {
        const uint32_t s0_kbps = clamp_u32(bitrate_kbps / 3u, 1u, bitrate_kbps);
        uint32_t s1_kbps = bitrate_kbps > s0_kbps ? bitrate_kbps - s0_kbps : 1u;
        if (s1_kbps == 0u) {
            s1_kbps = 1u;
        }
        enc->svc.layer_target_bitrate[0] = (int)s0_kbps;
        enc->svc.layer_target_bitrate[1] = (int)s1_kbps;
    } else {
        const uint32_t layers = (uint32_t)(enc->svc.number_spatial_layers * enc->svc.number_temporal_layers);
        const uint32_t per_layer = clamp_u32(bitrate_kbps / (layers ? layers : 1u), 1u, bitrate_kbps);
        for (uint32_t i = 0; i < layers && i < AOM_MAX_LAYERS; ++i) {
            enc->svc.layer_target_bitrate[i] = (int)per_layer;
        }
    }

    for (int i = 0; i < AOM_MAX_SS_LAYERS; ++i) {
        enc->svc.scaling_factor_num[i] = i + 1;
        enc->svc.scaling_factor_den[i] = enc->svc.number_spatial_layers;
    }
    for (int i = 0; i < AOM_MAX_TS_LAYERS; ++i) {
        enc->svc.framerate_factor[i] = 1 << (enc->svc.number_temporal_layers - i - 1);
    }
}

static int apply_svc_params(struct av1_encoder *enc)
{
    if (!enc || !enc->svc_enabled) {
        return 0;
    }
    return aom_codec_control(&enc->codec, AV1E_SET_SVC_PARAMS, &enc->svc) == AOM_CODEC_OK ? 0 : -1;
}

static void set_l2t1_ref_config(uint32_t spatial_id, int keyframe, aom_svc_ref_frame_config_t *ref)
{
    enum {
        REF_LAST = 0,
    };
    memset(ref, 0, sizeof(*ref));
    for (int i = 0; i < 7; ++i) {
        ref->ref_idx[i] = 0;
    }
    if (!keyframe) {
        ref->reference[REF_LAST] = 1;
        ref->ref_idx[REF_LAST] = spatial_id == 0u ? 0 : 0;
    }
    ref->refresh[spatial_id == 0u ? 0 : 1] = 1;
}

int av1_encoder_open(const struct av1_encoder_config *cfg, struct av1_encoder **out)
{
    if (!cfg || !out || cfg->width == 0u || cfg->height == 0u || cfg->fps == 0u || cfg->bitrate_kbps == 0u) {
        return -1;
    }

    struct av1_encoder *enc = (struct av1_encoder *)calloc(1u, sizeof(*enc));
    if (!enc) {
        return -1;
    }

    if (aom_codec_enc_config_default(aom_codec_av1_cx(), &enc->cfg, AOM_USAGE_REALTIME) != AOM_CODEC_OK) {
        free(enc);
        return -1;
    }

    enc->width = cfg->width;
    enc->height = cfg->height;
    enc->spatial_layers = clamp_u32(cfg->spatial_layers ? cfg->spatial_layers : 1u, 1u, AOM_MAX_SS_LAYERS);
    enc->temporal_layers = clamp_u32(cfg->temporal_layers ? cfg->temporal_layers : 1u, 1u, AOM_MAX_TS_LAYERS);
    enc->keyframe_interval = cfg->keyframe_interval ? cfg->keyframe_interval : cfg->fps;
    enc->svc_enabled = enc->spatial_layers > 1u || enc->temporal_layers > 1u;
    enc->cfg.g_w = cfg->width;
    enc->cfg.g_h = cfg->height;
    enc->cfg.g_timebase.num = 1;
    enc->cfg.g_timebase.den = (int)cfg->fps;
    enc->cfg.g_threads = 4;
    enc->cfg.g_lag_in_frames = 0;
    enc->cfg.rc_target_bitrate = cfg->bitrate_kbps;
    enc->cfg.rc_end_usage = cfg->cq_level >= 0 ? AOM_Q : AOM_CBR;
    if (cfg->cq_level >= 0) {
        unsigned int q = (unsigned int)cfg->cq_level;
        enc->cfg.rc_min_quantizer = q;
        enc->cfg.rc_max_quantizer = q;
    }
    enc->cfg.rc_buf_initial_sz = 300;
    enc->cfg.rc_buf_optimal_sz = 600;
    enc->cfg.rc_buf_sz = 1000;
    enc->cfg.kf_mode = AOM_KF_AUTO;
    enc->cfg.kf_min_dist = 0;
    enc->cfg.kf_max_dist = enc->keyframe_interval;

    if (aom_codec_enc_init(&enc->codec, aom_codec_av1_cx(), &enc->cfg, 0) != AOM_CODEC_OK) {
        free(enc);
        return -1;
    }

    unsigned int cpu_used = cfg->cpu_used ? cfg->cpu_used : 8u;
    if (cpu_used > 10u) {
        cpu_used = 10u;
    }
    aom_codec_control(&enc->codec, AOME_SET_CPUUSED, (int)cpu_used);
    aom_codec_control(&enc->codec, AV1E_SET_ROW_MT, 1);
    aom_codec_control(&enc->codec, AV1E_SET_ENABLE_CDEF, 0);
    aom_codec_control(&enc->codec, AV1E_SET_ENABLE_RESTORATION, 0);

    if (enc->svc_enabled) {
        fill_svc_params(enc, cfg->bitrate_kbps);
        if (apply_svc_params(enc) != 0) {
            aom_codec_destroy(&enc->codec);
            free(enc);
            return -1;
        }
    }

    *out = enc;
    return 0;
}

int av1_encoder_set_bitrate(struct av1_encoder *enc, uint32_t bitrate_kbps)
{
    if (!enc || bitrate_kbps == 0u) {
        return -1;
    }
    enc->cfg.rc_target_bitrate = bitrate_kbps;
    if (aom_codec_enc_config_set(&enc->codec, &enc->cfg) != AOM_CODEC_OK) {
        return -1;
    }
    if (enc->svc_enabled) {
        fill_svc_params(enc, bitrate_kbps);
        return apply_svc_params(enc);
    }
    return 0;
}

int av1_encoder_encode(struct av1_encoder *enc,
                       const uint8_t *i420,
                       uint64_t frame_index,
                       struct av1_encoded_frame *out)
{
    if (!enc || !i420 || !out) {
        return -1;
    }

    memset(out, 0, sizeof(*out));
    out->frame_index = frame_index;

    aom_image_t img;
    memset(&img, 0, sizeof(img));
    if (!aom_img_wrap(&img, AOM_IMG_FMT_I420, enc->width, enc->height, 1, (unsigned char *)i420)) {
        return -1;
    }

    if (enc->spatial_layers > 1u || enc->temporal_layers > 1u) {
        aom_svc_layer_id_t layer_id;
        memset(&layer_id, 0, sizeof(layer_id));
        layer_id.spatial_layer_id = 0;
        if (enc->temporal_layers >= 3u) {
            layer_id.temporal_layer_id = (frame_index % 4u) == 0u ? 0 : (((frame_index % 2u) == 0u) ? 1 : 2);
        } else if (enc->temporal_layers == 2u) {
            layer_id.temporal_layer_id = (frame_index % 2u) == 0u ? 0 : 1;
        }
        aom_codec_control(&enc->codec, AV1E_SET_SVC_LAYER_ID, &layer_id);
    }

    if (aom_codec_encode(&enc->codec, &img, (aom_codec_pts_t)frame_index, 1, 0) != AOM_CODEC_OK) {
        return -1;
    }

    aom_codec_iter_t iter = NULL;
    const aom_codec_cx_pkt_t *pkt = NULL;
    while ((pkt = aom_codec_get_cx_data(&enc->codec, &iter)) != NULL) {
        if (pkt->kind != AOM_CODEC_CX_FRAME_PKT) {
            continue;
        }
        if (append_bytes(out, (const uint8_t *)pkt->data.frame.buf, pkt->data.frame.sz) != 0) {
            av1_encoded_frame_release(out);
            return -1;
        }
        if ((pkt->data.frame.flags & AOM_FRAME_IS_KEY) != 0) {
            out->is_keyframe = 1;
        }
    }

    return out->len > 0u ? 1 : 0;
}

int av1_encoder_encode_svc(struct av1_encoder *enc,
                           const uint8_t *i420,
                           uint64_t frame_index,
                           struct av1_encoded_superframe *out)
{
    if (!enc || !i420 || !out || !enc->svc_enabled || enc->spatial_layers < 2u || enc->temporal_layers != 1u) {
        return -1;
    }

    memset(out, 0, sizeof(*out));
    out->frame_index = frame_index;
    out->layer_count = enc->spatial_layers;

    aom_image_t img;
    memset(&img, 0, sizeof(img));
    if (!aom_img_wrap(&img, AOM_IMG_FMT_I420, enc->width, enc->height, 1, (unsigned char *)i420)) {
        return -1;
    }

    const int periodic_keyframe =
        frame_index == 0u || (enc->keyframe_interval > 0u && (frame_index % enc->keyframe_interval) == 0u);

    for (uint32_t slx = 0; slx < enc->spatial_layers && slx < AV1_MAX_ENC_LAYERS; ++slx) {
        struct av1_encoded_layer *layer = &out->layers[slx];
        layer->frame_index = frame_index;
        layer->spatial_id = (uint8_t)slx;
        layer->temporal_id = 0u;
        layer->width = (enc->width * (slx + 1u)) / enc->spatial_layers;
        layer->height = (enc->height * (slx + 1u)) / enc->spatial_layers;

        aom_svc_layer_id_t layer_id;
        memset(&layer_id, 0, sizeof(layer_id));
        layer_id.spatial_layer_id = (int)slx;
        layer_id.temporal_layer_id = 0;
        if (aom_codec_control(&enc->codec, AV1E_SET_SVC_LAYER_ID, &layer_id) != AOM_CODEC_OK) {
            av1_encoded_superframe_release(out);
            return -1;
        }

        aom_svc_ref_frame_config_t ref_cfg;
        /*
         * Research-prototype choice: make every S0 frame a recovery point so
         * base-only decoding remains continuous when a relay drops S1. This is
         * lower compression efficiency than an inter-predicted S0 chain, but it
         * keeps deadline-aware enhancement dropping easy to isolate.
         */
        const int layer_keyframe = slx == 0u ? 1 : periodic_keyframe;
        set_l2t1_ref_config(slx, layer_keyframe, &ref_cfg);
        if (aom_codec_control(&enc->codec, AV1E_SET_SVC_REF_FRAME_CONFIG, &ref_cfg) != AOM_CODEC_OK) {
            av1_encoded_superframe_release(out);
            return -1;
        }

        const aom_enc_frame_flags_t flags = layer_keyframe ? AOM_EFLAG_FORCE_KF : 0;
        if (aom_codec_encode(&enc->codec, &img, (aom_codec_pts_t)frame_index, 1, flags) != AOM_CODEC_OK) {
            av1_encoded_superframe_release(out);
            return -1;
        }

        aom_codec_iter_t iter = NULL;
        const aom_codec_cx_pkt_t *pkt = NULL;
        while ((pkt = aom_codec_get_cx_data(&enc->codec, &iter)) != NULL) {
            if (pkt->kind != AOM_CODEC_CX_FRAME_PKT) {
                continue;
            }
            if (append_layer_bytes(layer, (const uint8_t *)pkt->data.frame.buf, pkt->data.frame.sz) != 0) {
                av1_encoded_superframe_release(out);
                return -1;
            }
            if ((pkt->data.frame.flags & AOM_FRAME_IS_KEY) != 0) {
                layer->is_keyframe = 1;
            }
        }

        if (layer->len == 0u) {
            av1_encoded_superframe_release(out);
            return 0;
        }
    }

    return 1;
}

void av1_encoded_frame_release(struct av1_encoded_frame *frame)
{
    if (!frame) {
        return;
    }
    free(frame->data);
    memset(frame, 0, sizeof(*frame));
}

void av1_encoded_superframe_release(struct av1_encoded_superframe *sf)
{
    if (!sf) {
        return;
    }
    for (uint32_t i = 0; i < sf->layer_count && i < AV1_MAX_ENC_LAYERS; ++i) {
        free(sf->layers[i].data);
    }
    memset(sf, 0, sizeof(*sf));
}

void av1_encoder_close(struct av1_encoder *enc)
{
    if (!enc) {
        return;
    }
    aom_codec_destroy(&enc->codec);
    free(enc);
}
