/* SourisGSR — Windows hardware encoder low-latency option tables.
   Copyright (C) 2026 SourisGSR Contributors
   License: GPL-3.0-only

   Keeping the option tables free of FFmpeg codec contexts makes them easy to
   assert in headless tests. The recorder still owns rate control and profiles. */

#ifndef GSR_WIN_ENCODER_SETTINGS_H
#define GSR_WIN_ENCODER_SETTINGS_H

#include <stdbool.h>
#include <libavutil/dict.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    GSR_WIN_VENDOR_NVIDIA = 0,
    GSR_WIN_VENDOR_AMD = 1,
    GSR_WIN_VENDOR_INTEL = 2,
    GSR_WIN_VENDOR_OTHER = 3,
} gsr_win_encoder_vendor;

typedef enum {
    GSR_WIN_CODEC_H264 = 0,
    GSR_WIN_CODEC_HEVC = 1,
    GSR_WIN_CODEC_AV1 = 2,
    GSR_WIN_CODEC_OTHER = 3,
} gsr_win_encoder_codec;

/* Adds vendor-specific low-latency options. |low_power| comes from
   -low-power and only makes sense on QSV; on NVENC it selects the p2 preset,
   on AMF a shallower async queue. |quality_tune| is -tune quality.
   |zero_delay| forces synchronous zero-frame delay (for streaming / -low-latency);
   local recording sets |zero_delay|=false to allow shallow async pipelining. */
void gsr_win_encoder_apply_low_latency(AVDictionary **options,
                                       gsr_win_encoder_vendor vendor,
                                       gsr_win_encoder_codec codec,
                                       bool low_power,
                                       bool quality_tune,
                                       bool zero_delay);

#ifdef __cplusplus
}
#endif

#endif /* GSR_WIN_ENCODER_SETTINGS_H */
