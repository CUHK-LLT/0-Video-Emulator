#include "av1_decoder.h"

#include <aom/aom_decoder.h>
#include <aom/aomdx.h>

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

struct av1_decoder {
    aom_codec_ctx_t codec;
    uint64_t decoded_frames;
};

int av1_decoder_open(unsigned int threads, int operating_point, bool output_all_layers, struct av1_decoder **out)
{
    if (!out) {
        return -1;
    }
    struct av1_decoder *dec = (struct av1_decoder *)calloc(1u, sizeof(*dec));
    if (!dec) {
        return -1;
    }

    aom_codec_dec_cfg_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.threads = threads ? threads : 2u;

    if (aom_codec_dec_init(&dec->codec, aom_codec_av1_dx(), &cfg, 0) != AOM_CODEC_OK) {
        free(dec);
        return -1;
    }
    if (operating_point >= 0) {
        av1_decoder_set_operating_point(dec, operating_point);
    }
    if (output_all_layers) {
        aom_codec_control(&dec->codec, AV1D_SET_OUTPUT_ALL_LAYERS, 1);
    }
    *out = dec;
    return 0;
}

int av1_decoder_set_operating_point(struct av1_decoder *dec, int operating_point)
{
    if (!dec || operating_point < 0) {
        return -1;
    }
    return aom_codec_control(&dec->codec, AV1D_SET_OPERATING_POINT, operating_point) == AOM_CODEC_OK ? 0 : -1;
}

int av1_decoder_decode(struct av1_decoder *dec,
                       const uint8_t *data,
                       size_t len,
                       struct av1_decoded_frame_info *info)
{
    struct av1_decoded_superframe_info sinfo;
    int decoded = av1_decoder_decode_layers(dec, data, len, NULL, NULL, &sinfo);
    if (decoded > 0 && info) {
        info->width = sinfo.layers[0].width;
        info->height = sinfo.layers[0].height;
        info->frame_index = sinfo.layers[0].frame_index;
    }
    return decoded;
}

int av1_decoder_decode_layers(struct av1_decoder *dec,
                              const uint8_t *data,
                              size_t len,
                              av1_decoded_layer_callback on_layer,
                              void *on_layer_user,
                              struct av1_decoded_superframe_info *info)
{
    if (!dec || !data || len == 0u) {
        return -1;
    }
    if (info) {
        memset(info, 0, sizeof(*info));
    }

    if (aom_codec_decode(&dec->codec, data, len, NULL) != AOM_CODEC_OK) {
        return -1;
    }

    int decoded = 0;
    aom_codec_iter_t iter = NULL;
    aom_image_t *img = NULL;
    while ((img = aom_codec_get_frame(&dec->codec, &iter)) != NULL) {
        const size_t layer_idx = (size_t)decoded;
        struct av1_decoded_image_view view = {
            .width = img->d_w,
            .height = img->d_h,
            .high_bit_depth = (img->fmt & AOM_IMG_FMT_HIGHBITDEPTH) != 0,
            .bit_depth = img->bit_depth,
            .stride = {
                img->stride[AOM_PLANE_Y],
                img->stride[AOM_PLANE_U],
                img->stride[AOM_PLANE_V],
            },
            .planes = {
                img->planes[AOM_PLANE_Y],
                img->planes[AOM_PLANE_U],
                img->planes[AOM_PLANE_V],
            },
            .frame_index = dec->decoded_frames,
        };
        if (on_layer && on_layer(layer_idx, &view, on_layer_user) != 0) {
            return -1;
        }
        if (info && layer_idx < AV1_MAX_DECODE_LAYERS) {
            info->layers[layer_idx].decoded = true;
            info->layers[layer_idx].width = img->d_w;
            info->layers[layer_idx].height = img->d_h;
            info->layers[layer_idx].frame_index = dec->decoded_frames;
            info->decoded_layer_count = (uint32_t)layer_idx + 1u;
        }
        decoded++;
        dec->decoded_frames++;
    }
    return decoded;
}

void av1_decoder_close(struct av1_decoder *dec)
{
    if (!dec) {
        return;
    }
    aom_codec_destroy(&dec->codec);
    free(dec);
}
