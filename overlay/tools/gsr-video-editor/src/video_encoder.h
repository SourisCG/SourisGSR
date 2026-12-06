#ifndef GSR_VIDEO_ENCODER_H
#define GSR_VIDEO_ENCODER_H

#include "frame_converter.h"
#include "hardware.h"

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/hwcontext.h>

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    RATE_CONTROL_QP,
    RATE_CONTROL_CBR,
    RATE_CONTROL_AVERAGE_BITRATE,
} rate_control_mode;

typedef struct {
    rate_control_mode mode;
    int qp;
    int64_t bitrate;
} rate_control;

typedef enum {
    ENCODER_PRESET_FAST,
    ENCODER_PRESET_QUALITY,
} encoder_preset;

typedef struct {
    enum AVCodecID codec_id;
    int width;
    int height;
    AVRational frame_rate;
    AVRational time_base;
    encoder_preset preset;
    enum AVPixelFormat preferred_format;
    enum AVPixelFormat fallback_format;
    int gop_size;
    bool global_header;
    bool tonemap;
    bool low_delay;
} encoder_target;

typedef struct {
    const AVCodec *codec;
    enum AVHWDeviceType device_type;
    AVBufferRef *device_ctx;
    enum AVPixelFormat sw_format;
    encoder_target target;
    rate_control rate_control;
} encoder_choice;

typedef enum {
    ENCODER_PASS_ONLY,
    ENCODER_PASS_FIRST,
    ENCODER_PASS_SECOND,
} encoder_pass;

typedef struct {
    AVCodecContext *codec_ctx;
    bool tonemap;
    encoder_pass pass;
    char *first_pass_stats;
    AVBufferRef *upload_frames_ctx;
    AVFrame *uploaded;
    frame_converter converter;
} video_encoder;

int encoder_qp_scale(enum AVCodecID codec_id);
rate_control rate_control_from_metadata(const AVDictionary *metadata, const AVCodecParameters *codecpar);
encoder_target encoder_target_from_stream(const AVStream *stream);

bool encoder_choice_find(encoder_choice *self, const AVStream *stream, const encoder_target *target, rate_control rate_control, const hardware_gpu *gpu);
void encoder_choice_free(encoder_choice *self);
bool encoder_choice_can_encode_frame(const encoder_choice *self, const AVFrame *frame);
bool encoder_choice_supports_low_delay(const encoder_choice *self);
bool encoder_choice_uses_two_passes(const encoder_choice *self);

bool video_encoder_open(video_encoder *self, const encoder_choice *choice, const AVStream *stream, const AVFrame *first_frame);
bool video_encoder_start_second_pass(video_encoder *self, const encoder_choice *choice, const AVStream *stream);
bool video_encoder_accepts_frame(const video_encoder *self, const AVFrame *frame);
bool video_encoder_send_frame(video_encoder *self, AVFrame *frame);
bool video_encoder_send_keyframe(video_encoder *self, AVFrame *frame);
int video_encoder_receive_packet(video_encoder *self, AVPacket *packet);
void video_encoder_close(video_encoder *self);

#endif
