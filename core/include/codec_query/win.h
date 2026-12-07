#ifndef GSR_CODEC_QUERY_WIN_H
#define GSR_CODEC_QUERY_WIN_H

#include "codec_query.h"
#include "../encoder/video/souris_win_encode.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Query available hardware and software video encoders on Windows.
   Returns true if at least one encoder (h264/hevc/av1) is available.
   Also outputs the recommended encoder (NVENC if Nvidia GPU, else AMF/QSV/MF/CPU). */
bool gsr_get_supported_video_codecs_win(gsr_supported_video_codecs *video_codecs, souris_win_encoder *out_selected_encoder);

/* Query video codecs available through FFmpeg's Vulkan encoders (h264_vulkan,
   hevc_vulkan, av1_vulkan). Returns true if at least one is compiled in. */
bool gsr_get_supported_video_codecs_vulkan_win(gsr_supported_video_codecs *video_codecs);

/* Log warning if the selected encoder is marked experimental */
void souris_win_encoder_check_experimental(souris_win_encoder encoder);

#ifdef __cplusplus
}
#endif

#endif /* GSR_CODEC_QUERY_WIN_H */

