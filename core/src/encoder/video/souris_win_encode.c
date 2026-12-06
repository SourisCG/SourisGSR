#include "../../../include/encoder/video/souris_win_encode.h"
#include "../../../include/codec_query/win.h"
#include "../../../include/log.h"
#include <string.h>
#include <stdbool.h>

const char* souris_win_ffmpeg_encoder_name(souris_win_encoder enc, const char *codec) {
    const bool hevc = codec && (strcmp(codec, "hevc") == 0 || strcmp(codec, "h265") == 0);
    const bool av1 = codec && strcmp(codec, "av1") == 0;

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
                gsr_log(GSR_LOG_LEVEL_WARNING, "[SourisGSR WARNING] Falling back to CPU encoder (libx264/libx265 - EXPERIMENTAL)");
                if(hevc) return "libx265";
                return "libx264";
            }
    }
}
