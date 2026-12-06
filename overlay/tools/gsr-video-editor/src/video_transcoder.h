#ifndef GSR_VIDEO_TRANSCODER_H
#define GSR_VIDEO_TRANSCODER_H

#include "cut_input.h"
#include "cut_output.h"
#include "gpu_scaler.h"
#include "video_encoder.h"

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    enum AVCodecID codec_id;
    int max_width;
    int max_height;
    double target_size_mib;
    bool force_tonemap;
    bool force_yuv420;
} video_transcode_options;

typedef struct {
    int64_t duration_us;
    AVRational frame_rate;
    int64_t audio_bitrate;
    int64_t source_video_bitrate;
} transcode_output_info;

typedef struct {
    section_window window;
    AVFrame *held;
    bool origin_known;
    bool has_encoded_frame;
    int64_t last_encoded_us;
} video_section;

typedef struct {
    AVCodecContext *codec_ctx;
    enum AVHWDeviceType device_type;
    bool resizes;
} transcoder_decoder;

typedef struct {
    bool has_pts;
    int64_t last_pts;
} output_timestamps;

typedef struct {
    const AVStream *stream;
    bool force_tonemap;
    transcoder_decoder decoder;
    gpu_scaler scaler;
    encoder_choice encoder_choice;
    video_encoder encoder;
    AVFrame *decoded;
    AVPacket *encoded;
    int64_t frame_duration;
    output_timestamps output;
    int output_stream_index;
    video_section section;
} video_transcoder;

bool video_transcode_options_enabled(const video_transcode_options *options, const AVStream *stream);

bool video_transcoder_init(video_transcoder *self, cut_input *input, const video_transcode_options *options, const transcode_output_info *output_info,
                           const AVOutputFormat *output_format, const hardware_gpu *gpu, AVPacket *packet);
void video_transcoder_deinit(video_transcoder *self);

void video_transcoder_start_section(video_transcoder *self, const section_window *window);
bool video_transcoder_handle_packet(video_transcoder *self, cut_output *output, const AVPacket *packet);
bool video_transcoder_drain(video_transcoder *self, cut_output *output);
bool video_transcoder_get_origin(const video_transcoder *self, int64_t *origin);
bool video_transcoder_tonemaps(const video_transcoder *self);
bool video_transcoder_end_section(video_transcoder *self, cut_output *output);
bool video_transcoder_finish(video_transcoder *self, cut_output *output);

bool video_transcoder_uses_two_passes(const video_transcoder *self);
bool video_transcoder_start_second_pass(video_transcoder *self, cut_output *first_pass_output);

#endif
