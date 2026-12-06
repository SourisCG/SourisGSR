#include "hw_decoder.h"

#include <stdbool.h>

static bool codec_supports_hw(const AVCodec *codec, enum AVHWDeviceType hw_type, enum AVPixelFormat hw_pix_fmt) {
    for (int i = 0;; i++) {
        const AVCodecHWConfig *config = avcodec_get_hw_config(codec, i);
        if (!config)
            return false;
        if ((config->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX)
            && config->device_type == hw_type
            && (hw_pix_fmt == AV_PIX_FMT_NONE || config->pix_fmt == hw_pix_fmt))
            return true;
    }
}

/* avcodec_find_decoder can return a software-only decoder for the codec (e.g. libdav1d for AV1). */
const AVCodec *find_hw_decoder(enum AVCodecID codec_id, enum AVHWDeviceType hw_type, enum AVPixelFormat hw_pix_fmt) {
    void *iterator = NULL;
    const AVCodec *codec;
    while ((codec = av_codec_iterate(&iterator))) {
        if (av_codec_is_decoder(codec) && codec->id == codec_id && codec_supports_hw(codec, hw_type, hw_pix_fmt))
            return codec;
    }
    return NULL;
}
