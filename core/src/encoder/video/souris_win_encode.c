#include "../../../include/encoder/video/souris_win_encode.h"
#include "../../../include/codec_query/win.h"
#include "../../../include/log.h"
#include <string.h>
#include <stdbool.h>

static bool codec_name_is(const char *codec, const char *name) {
    return codec && strcmp(codec, name) == 0;
}

static bool codec_is_hevc(const char *codec) {
    return codec_name_is(codec, "hevc") ||
           codec_name_is(codec, "h265") ||
           codec_name_is(codec, "hevc_10bit") ||
           codec_name_is(codec, "hevc_hdr");
}

static bool codec_is_av1(const char *codec) {
    return codec_name_is(codec, "av1") ||
           codec_name_is(codec, "av1_10bit") ||
           codec_name_is(codec, "av1_hdr");
}

const char* souris_win_ffmpeg_encoder_name(souris_win_encoder enc, const char *codec) {
    /* Vulkan encoders are vendor independent and are selected by their FFmpeg
       name directly. */
    if(codec_name_is(codec, "h264_vulkan"))
        return "h264_vulkan";
    if(codec_name_is(codec, "hevc_vulkan") || codec_name_is(codec, "hevc_10bit_vulkan") || codec_name_is(codec, "hevc_hdr_vulkan"))
        return "hevc_vulkan";
    if(codec_name_is(codec, "av1_vulkan") || codec_name_is(codec, "av1_10bit_vulkan") || codec_name_is(codec, "av1_hdr_vulkan"))
        return "av1_vulkan";

    /* Explicit software encoder requests. */
    if(codec_name_is(codec, "h264_software") || codec_name_is(codec, "libx264"))
        return "libx264";
    if(codec_name_is(codec, "libx265"))
        return "libx265";
    if(codec_name_is(codec, "libsvtav1"))
        return "libsvtav1";

    /* WebM codecs. VP8 always uses libvpx. VP9 uses QSV when that vendor was
       selected, otherwise the libvpx-vp9 software encoder. */
    if(codec_name_is(codec, "vp8") || codec_name_is(codec, "libvpx"))
        return "libvpx";
    if(codec_name_is(codec, "libvpx-vp9"))
        return "libvpx-vp9";
    if(codec_name_is(codec, "vp9"))
        return enc == SOURIS_WIN_ENCODER_QSV ? "vp9_qsv" : "libvpx-vp9";

    const bool hevc = codec_is_hevc(codec);
    const bool av1 = codec_is_av1(codec);

    switch(enc) {
        case SOURIS_WIN_ENCODER_NVENC:
            if(av1) return "av1_nvenc";
            if(hevc) return "hevc_nvenc";
            return "h264_nvenc";

        case SOURIS_WIN_ENCODER_AMF:
#ifdef _WIN32
            souris_win_encoder_check_experimental(enc);
#endif
            if(av1) return "av1_amf";
            if(hevc) return "hevc_amf";
            return "h264_amf";

        case SOURIS_WIN_ENCODER_QSV:
#ifdef _WIN32
            souris_win_encoder_check_experimental(enc);
#endif
            if(av1) return "av1_qsv";
            if(hevc) return "hevc_qsv";
            return "h264_qsv";

        case SOURIS_WIN_ENCODER_MF:
#ifdef _WIN32
            souris_win_encoder_check_experimental(enc);
#endif
            if(av1) return "av1_mf";
            if(hevc) return "hevc_mf";
            return "h264_mf";

        case SOURIS_WIN_ENCODER_AUTO:
        default:
            // Auto detection based on available system hardware
            {
#ifdef _WIN32
                gsr_supported_video_codecs codecs;
                souris_win_encoder detected = SOURIS_WIN_ENCODER_AUTO;
                if(gsr_get_supported_video_codecs_win(&codecs, &detected) && detected != SOURIS_WIN_ENCODER_AUTO) {
                    return souris_win_ffmpeg_encoder_name(detected, codec);
                }
#endif
                // CPU software fallback
                gsr_log(GSR_LOG_LEVEL_WARNING, "[SourisGSR WARNING] Falling back to CPU encoder (libx264/libx265/libsvtav1 - EXPERIMENTAL)");
                if(av1) return "libsvtav1";
                if(hevc) return "libx265";
                return "libx264";
            }
    }
}
