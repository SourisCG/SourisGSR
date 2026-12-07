#include "video_transcoder.h"
#include "video_decoder.h"
#include "hardware.h"
#include "pixel_format.h"
#include "frame_color.h"

#include <libavutil/hwcontext.h>

#include <limits.h>
#include <math.h>
#include <stdio.h>

#define TARGET_SIZE_MARGIN 0.98
#define MIN_VIDEO_BITRATE 100000
#define GOP_SECONDS 2.0
//#define TARGET_SIZE_GOP_SECONDS 2.0
#define DEFAULT_GOP_SIZE 120
#define FRAME_TIME_TOLERANCE_US 1000
#define MAX_FIRST_FRAME_PACKETS 1024
#define MAX_TIME_BASE_TICKS_PER_SECOND 499
#define MAX_TIME_BASE_DENOMINATOR 1000000

static bool is_hdr_transfer(enum AVColorTransferCharacteristic transfer) {
    return transfer == AVCOL_TRC_SMPTE2084 || transfer == AVCOL_TRC_ARIB_STD_B67;
}

bool video_transcode_options_enabled(const video_transcode_options *options, const AVStream *stream) {
    const AVCodecParameters *codecpar = stream->codecpar;
    const bool tonemaps = options->force_tonemap && is_hdr_transfer(codecpar->color_trc);
    const bool converts_to_yuv420 = options->force_yuv420 && pixel_format_is_yuv444(codecpar->format);
    return options->codec_id != AV_CODEC_ID_NONE || options->max_width > 0 || options->target_size_mib > 0.0 || tonemaps || converts_to_yuv420;
}

static enum AVPixelFormat get_yuv420_format(bool high_bit_depth) {
    return high_bit_depth ? AV_PIX_FMT_YUV420P10 : AV_PIX_FMT_YUV420P;
}

static bool keeps_high_bit_depth(const AVCodecParameters *codecpar, enum AVCodecID codec_id) {
    const bool supports_high_bit_depth = codec_id == AV_CODEC_ID_HEVC || codec_id == AV_CODEC_ID_AV1 || codec_id == AV_CODEC_ID_VP9;
    return supports_high_bit_depth && pixel_format_depth(codecpar->format) > 8;
}

static bool keeps_yuv444(const AVCodecParameters *codecpar, enum AVCodecID codec_id, const video_transcode_options *options) {
    return !options->force_yuv420 && codec_id != AV_CODEC_ID_VP8 && pixel_format_is_yuv444(codecpar->format);
}

static int round_down_to_even(double value) {
    return FFMAX(2, (int)(value / 2.0) * 2);
}

static bool is_valid_frame_rate(AVRational frame_rate) {
    return frame_rate.num > 0 && frame_rate.den > 0;
}

static AVRational get_frame_rate(const AVStream *stream, AVRational measured_frame_rate) {
    if (is_valid_frame_rate(measured_frame_rate))
        return measured_frame_rate;
    if (is_valid_frame_rate(stream->avg_frame_rate))
        return stream->avg_frame_rate;
    return stream->r_frame_rate;
}

/* Keyframes are expensive, and libvpx cbr overshoots the target size a lot when it has to fit them in a small bitrate */
static int get_gop_size(AVRational frame_rate, const video_transcode_options *options) {
    if (!is_valid_frame_rate(frame_rate))
        return DEFAULT_GOP_SIZE;

    const double gop_seconds = GOP_SECONDS;//options->target_size_mib > 0.0 ? TARGET_SIZE_GOP_SECONDS : GOP_SECONDS;
    return FFMAX(1, (int)lround(av_q2d(frame_rate) * gop_seconds));
}

/* libvpx compresses a lot worse when the frame times jitter, like the millisecond timestamps in matroska do. The frame times relative to
   the first frame are off by up to a millisecond, so ticks longer than two milliseconds that evenly divide the frames keep them even.
   libvpx and libaom fail to open with a time base denominator above 1000000000, which precise frame rates like 368900000/6148337 give */
static AVRational get_time_base(const AVStream *stream, AVRational frame_rate) {
    if (!is_valid_frame_rate(frame_rate))
        return stream->time_base;

    const double frames_per_second = av_q2d(frame_rate);
    const int ticks_per_frame = FFMAX(1, (int)(MAX_TIME_BASE_TICKS_PER_SECOND / frames_per_second));
    return av_inv_q(av_d2q(frames_per_second * ticks_per_frame, MAX_TIME_BASE_DENOMINATOR));
}

static void set_target_formats(encoder_target *target, const AVCodecParameters *codecpar, const video_transcode_options *options) {
    const bool high_bit_depth = keeps_high_bit_depth(codecpar, target->codec_id);
    target->preferred_format = get_yuv420_format(high_bit_depth);
    target->fallback_format = AV_PIX_FMT_NONE;
    if (keeps_yuv444(codecpar, target->codec_id, options)) {
        target->preferred_format = high_bit_depth ? AV_PIX_FMT_YUV444P10 : AV_PIX_FMT_YUV444P;
        target->fallback_format = get_yuv420_format(high_bit_depth);
    }
}

static void get_resolution(const AVStream *stream, const video_transcode_options *options, int *width, int *height) {
    const AVCodecParameters *codecpar = stream->codecpar;
    *width = codecpar->width;
    *height = codecpar->height;
    if (options->max_width > 0 && options->max_height > 0) {
        const double scale = FFMIN(1.0, FFMIN((double)options->max_width / codecpar->width, (double)options->max_height / codecpar->height));
        *width = round_down_to_even(codecpar->width * scale);
        *height = round_down_to_even(codecpar->height * scale);
    }
}

static encoder_target get_encoder_target(const AVStream *stream, const video_transcode_options *options, const transcode_output_info *output_info,
                                         const AVOutputFormat *output_format)
{
    const AVCodecParameters *codecpar = stream->codecpar;
    const AVRational frame_rate = get_frame_rate(stream, output_info->frame_rate);
    encoder_target target = {
        .codec_id = options->codec_id != AV_CODEC_ID_NONE ? options->codec_id : codecpar->codec_id,
        .frame_rate = frame_rate,
        .time_base = get_time_base(stream, frame_rate),
        .preset = options->target_size_mib > 0.0 ? ENCODER_PRESET_QUALITY : ENCODER_PRESET_FAST,
        .gop_size = get_gop_size(frame_rate, options),
        .global_header = output_format->flags & AVFMT_GLOBALHEADER,
    };
    set_target_formats(&target, codecpar, options);
    get_resolution(stream, options, &target.width, &target.height);
    return target;
}

static int64_t get_target_bitrate(const video_transcode_options *options, const transcode_output_info *output_info) {
    const double duration_seconds = FFMAX(output_info->duration_us, 1) / (double)AV_TIME_BASE;
    const double total_bitrate = options->target_size_mib * 1024.0 * 1024.0 * 8.0 * TARGET_SIZE_MARGIN / duration_seconds;
    int64_t video_bitrate = (int64_t)FFMIN(total_bitrate - output_info->audio_bitrate, (double)INT_MAX);
    if (output_info->source_video_bitrate > 0)
        video_bitrate = FFMIN(video_bitrate, output_info->source_video_bitrate);
    return FFMAX(MIN_VIDEO_BITRATE, video_bitrate);
}

static rate_control get_rate_control(const cut_input *input, const AVStream *stream, const video_transcode_options *options, const encoder_target *target,
                                     const transcode_output_info *output_info)
{
    if (options->target_size_mib > 0.0)
        return (rate_control){ .mode = RATE_CONTROL_AVERAGE_BITRATE, .bitrate = get_target_bitrate(options, output_info) };

    const AVCodecParameters *codecpar = stream->codecpar;
    rate_control rate_control = rate_control_from_metadata(input->format_ctx->metadata, codecpar);
    if (rate_control.mode == RATE_CONTROL_CBR) {
        const double pixel_ratio = (double)target->width * target->height / ((double)codecpar->width * codecpar->height);
        rate_control.bitrate = FFMAX(MIN_VIDEO_BITRATE, (int64_t)(rate_control.bitrate * pixel_ratio));
    } else {
        rate_control.qp = rate_control.qp * encoder_qp_scale(target->codec_id) / encoder_qp_scale(codecpar->codec_id);
    }
    return rate_control;
}

static bool decode_first_frame(video_transcoder *self, cut_input *input, AVPacket *packet) {
    if (!cut_input_seek(input, av_rescale_q(input->start_time_us, AV_TIME_BASE_Q, self->stream->time_base)))
        return false;

    for (int i = 0; i < MAX_FIRST_FRAME_PACKETS; ++i) {
        const read_result result = cut_input_read_packet(input, packet);
        if (result == READ_ERROR)
            return false;

        const bool reached_end = result == READ_END;
        if (!reached_end && packet->stream_index != self->stream->index) {
            av_packet_unref(packet);
            continue;
        }

        avcodec_send_packet(self->decoder.codec_ctx, reached_end ? NULL : packet);
        av_packet_unref(packet);

        const int received = avcodec_receive_frame(self->decoder.codec_ctx, self->decoded);
        if (received >= 0)
            return true;
        if (reached_end || received != AVERROR(EAGAIN))
            return false;
    }
    return false;
}

static bool tonemaps_transfer(const video_transcoder *self, enum AVColorTransferCharacteristic transfer) {
    return is_hdr_transfer(transfer) && (self->force_tonemap || pixel_format_depth(self->encoder_choice.target.preferred_format) == 8);
}

static bool needs_resizing(const AVFrame *frame, const encoder_target *target) {
    return frame->width != target->width || frame->height != target->height;
}

static enum AVPixelFormat get_frame_sw_format(const AVFrame *frame) {
    return frame->hw_frames_ctx ? ((const AVHWFramesContext*)frame->hw_frames_ctx->data)->sw_format : frame->format;
}

static bool is_vaapi_frame(const AVFrame *frame) {
    return frame->format == AV_PIX_FMT_VAAPI && frame->hw_frames_ctx;
}

static bool should_scale_on_gpu(const video_transcoder *self, const AVFrame *frame) {
    const encoder_choice *choice = &self->encoder_choice;
    const bool encodes_with_vaapi = choice->device_type == AV_HWDEVICE_TYPE_VAAPI;
    if (choice->target.tonemap || (!encodes_with_vaapi && pixel_format_is_yuv444(choice->sw_format)))
        return false;

    if (is_vaapi_frame(frame)) {
        const enum AVPixelFormat frame_sw_format = get_frame_sw_format(frame);
        const bool changes_format = pixel_format_depth(frame_sw_format) != pixel_format_depth(choice->sw_format) || !pixel_formats_have_same_chroma(frame_sw_format, choice->sw_format);
        return needs_resizing(frame, &choice->target) || changes_format;
    }
    return !frame->hw_frames_ctx && choice->device_type == AV_HWDEVICE_TYPE_VAAPI && needs_resizing(frame, &choice->target);
}

static gpu_scaler_target get_gpu_scaler_target(const encoder_choice *choice) {
    const bool high_bit_depth = pixel_format_depth(choice->sw_format) > 8;
    return (gpu_scaler_target){
        .width = choice->target.width,
        .height = choice->target.height,
        .format = choice->device_type == AV_HWDEVICE_TYPE_VAAPI ? choice->sw_format : (high_bit_depth ? AV_PIX_FMT_P010 : AV_PIX_FMT_NV12),
        .upload_device_ctx = choice->device_type == AV_HWDEVICE_TYPE_VAAPI ? choice->device_ctx : NULL,
    };
}

static AVFrame *scale_first_frame_on_gpu(video_transcoder *self, AVFrame *first_frame) {
    if (!should_scale_on_gpu(self, first_frame))
        return first_frame;

    const gpu_scaler_target target = get_gpu_scaler_target(&self->encoder_choice);
    AVFrame *scaled = gpu_scaler_init(&self->scaler, first_frame, self->stream->time_base, &target) ? gpu_scaler_scale(&self->scaler, first_frame) : NULL;
    if (scaled)
        return scaled;

    gpu_scaler_deinit(&self->scaler);
    return first_frame;
}

static bool open_encoder_with_first_frame(video_transcoder *self) {
    encoder_choice *choice = &self->encoder_choice;
    choice->target.tonemap = tonemaps_transfer(self, self->decoded->color_trc);
    AVFrame *first_frame = scale_first_frame_on_gpu(self, self->decoded);
    return video_encoder_open(&self->encoder, choice, self->stream, first_frame);
}

static bool open_codecs_with_decoder(video_transcoder *self, cut_input *input, AVPacket *packet, AVCodecContext *decoder, AVBufferRef *device_ctx) {
    self->decoder.codec_ctx = decoder;
    if (decoder && decode_first_frame(self, input, packet) && open_encoder_with_first_frame(self)) {
        self->decoder.device_type = self->decoded->hw_frames_ctx ? hardware_device_type(device_ctx) : AV_HWDEVICE_TYPE_NONE;
        av_frame_unref(self->decoded);
        avcodec_flush_buffers(decoder);
        return true;
    }

    av_frame_unref(self->decoded);
    gpu_scaler_deinit(&self->scaler);
    video_encoder_close(&self->encoder);
    avcodec_free_context(&self->decoder.codec_ctx);
    return false;
}

static bool can_resize_while_decoding(const video_transcoder *self) {
    const AVCodecParameters *codecpar = self->stream->codecpar;
    const encoder_target *target = &self->encoder_choice.target;
    const bool resizes = codecpar->width != target->width || codecpar->height != target->height;
    const bool keeps_depth = (pixel_format_depth(codecpar->format) > 8) == (pixel_format_depth(target->preferred_format) > 8);
    const bool keeps_chroma = pixel_formats_have_same_chroma(codecpar->format, target->preferred_format);
    return resizes && keeps_depth && keeps_chroma && !tonemaps_transfer(self, codecpar->color_trc);
}

static bool open_codecs_with_decoder_device(video_transcoder *self, cut_input *input, AVPacket *packet, AVBufferRef *device_ctx) {
    if (hardware_device_type(device_ctx) == AV_HWDEVICE_TYPE_CUDA && can_resize_while_decoding(self)) {
        const encoder_target *target = &self->encoder_choice.target;
        AVCodecContext *decoder = video_decoder_open_cuvid_resized(self->stream, device_ctx, target->width, target->height);
        if (open_codecs_with_decoder(self, input, packet, decoder, device_ctx)) {
            self->decoder.resizes = true;
            return true;
        }
    }
    return open_codecs_with_decoder(self, input, packet, video_decoder_open(self->stream, device_ctx), device_ctx);
}

static bool open_codecs(video_transcoder *self, cut_input *input, AVPacket *packet, const hardware_gpu *gpu) {
    const enum AVHWDeviceType encoder_device_type = self->encoder_choice.device_type;
    if (encoder_device_type != AV_HWDEVICE_TYPE_NONE && open_codecs_with_decoder_device(self, input, packet, self->encoder_choice.device_ctx))
        return true;

#ifdef _WIN32
    static const enum AVHWDeviceType decoder_device_types[] = { AV_HWDEVICE_TYPE_D3D11VA, AV_HWDEVICE_TYPE_CUDA };
#else
    static const enum AVHWDeviceType decoder_device_types[] = { AV_HWDEVICE_TYPE_VAAPI, AV_HWDEVICE_TYPE_CUDA };
#endif
    for (size_t i = 0; i < FF_ARRAY_ELEMS(decoder_device_types); ++i) {
        if (decoder_device_types[i] == encoder_device_type)
            continue;

        AVBufferRef *device_ctx = hardware_device_create(decoder_device_types[i], gpu);
        const bool opened = device_ctx && open_codecs_with_decoder_device(self, input, packet, device_ctx);
        av_buffer_unref(&device_ctx);
        if (opened)
            return true;
    }
    return open_codecs_with_decoder(self, input, packet, video_decoder_open(self->stream, NULL), NULL);
}

static const char *get_scaling_name(const video_transcoder *self) {
    if (self->decoder.resizes)
        return "cuvid";
    if (gpu_scaler_is_active(&self->scaler))
        return "vaapi";

    const AVCodecParameters *codecpar = self->stream->codecpar;
    const encoder_target *target = &self->encoder_choice.target;
    return codecpar->width != target->width || codecpar->height != target->height || target->tonemap ? "cpu" : "none";
}

static void print_transcoding_info(const video_transcoder *self) {
    const encoder_target *target = &self->encoder_choice.target;
    const enum AVHWDeviceType decoder_device_type = self->decoder.device_type;
    const char *decoder_device = decoder_device_type != AV_HWDEVICE_TYPE_NONE ? av_hwdevice_get_type_name(decoder_device_type) : "software";
    fprintf(stderr, "gsr-video-editor: info: re-encoding the video to %dx%d with %s, decoding with %s, scaling with %s%s\n",
            target->width, target->height, self->encoder_choice.codec->name, decoder_device, get_scaling_name(self), target->tonemap ? ", tone mapping hdr to sdr" : "");
}

static bool output_supports_codec(const AVOutputFormat *output_format, enum AVCodecID codec_id) {
    if (avformat_query_codec(output_format, codec_id, FF_COMPLIANCE_NORMAL) != 0)
        return true;

    fprintf(stderr, "gsr-video-editor: the %s format doesn't support the %s video codec\n", output_format->name, avcodec_get_name(codec_id));
    return false;
}

bool video_transcoder_init(video_transcoder *self, cut_input *input, const video_transcode_options *options, const transcode_output_info *output_info,
                           const AVOutputFormat *output_format, const hardware_gpu *gpu, AVPacket *packet)
{
    *self = (video_transcoder){ .stream = cut_input_reference_stream(input), .force_tonemap = options->force_tonemap, .output_stream_index = -1 };
    if (self->stream->codecpar->codec_type != AVMEDIA_TYPE_VIDEO) {
        fprintf(stderr, "gsr-video-editor: the input has no video to re-encode\n");
        return false;
    }

    const encoder_target target = get_encoder_target(self->stream, options, output_info, output_format);
    if (!output_supports_codec(output_format, target.codec_id))
        return false;

    self->frame_duration = cut_input_frame_duration(self->stream);

    self->decoded = av_frame_alloc();
    self->encoded = av_packet_alloc();
    self->section.held = av_frame_alloc();
    if (!self->decoded || !self->encoded || !self->section.held)
        return false;

    const rate_control rate_control = get_rate_control(input, self->stream, options, &target, output_info);
    if (!encoder_choice_find(&self->encoder_choice, self->stream, &target, rate_control, gpu))
        return false;

    if (!open_codecs(self, input, packet, gpu)) {
        fprintf(stderr, "gsr-video-editor: failed to open the video decoder or the %s encoder\n", self->encoder_choice.codec->name);
        return false;
    }

    print_transcoding_info(self);
    return true;
}

void video_transcoder_deinit(video_transcoder *self) {
    avcodec_free_context(&self->decoder.codec_ctx);
    gpu_scaler_deinit(&self->scaler);
    video_encoder_close(&self->encoder);
    encoder_choice_free(&self->encoder_choice);
    av_frame_free(&self->decoded);
    av_frame_free(&self->section.held);
    av_packet_free(&self->encoded);
    *self = (video_transcoder){0};
}

void video_transcoder_start_section(video_transcoder *self, const section_window *window) {
    av_frame_unref(self->section.held);
    self->section.window = *window;
    self->section.origin_known = false;
    self->section.has_encoded_frame = false;
    self->section.last_encoded_us = window->start_us;
}

static int64_t get_encoder_frame_duration(const video_transcoder *self) {
    const AVCodecContext *codec_ctx = self->encoder.codec_ctx;
    if (is_valid_frame_rate(codec_ctx->framerate))
        return av_rescale_q(1, av_inv_q(codec_ctx->framerate), codec_ctx->time_base);
    return av_rescale_q(self->frame_duration, self->stream->time_base, codec_ctx->time_base);
}

static bool write_encoded_packets(video_transcoder *self, cut_output *output) {
    for (;;) {
        const int result = video_encoder_receive_packet(&self->encoder, self->encoded);
        if (result == AVERROR(EAGAIN) || result == AVERROR_EOF)
            return true;

        if (result < 0) {
            fprintf(stderr, "gsr-video-editor: failed to receive an encoded video packet, error: %s\n", av_err2str(result));
            return false;
        }

        self->encoded->stream_index = self->output_stream_index;
        if (self->encoded->duration <= 0)
            self->encoded->duration = get_encoder_frame_duration(self);
        if (!cut_output_write_encoded_packet(output, self->encoded, self->encoder.codec_ctx->time_base))
            return false;
    }
}

static int64_t get_output_pts(video_transcoder *self, int64_t output_us) {
    int64_t pts = av_rescale_q(output_us, AV_TIME_BASE_Q, self->encoder.codec_ctx->time_base);
    if (self->output.has_pts && pts <= self->output.last_pts)
        pts = self->output.last_pts + 1;

    self->output.has_pts = true;
    self->output.last_pts = pts;
    return pts;
}

static AVFrame *scale_frame_on_gpu(video_transcoder *self, AVFrame *frame) {
    if (!gpu_scaler_is_active(&self->scaler))
        return frame;

    AVFrame *scaled = gpu_scaler_scale(&self->scaler, frame);
    if (!scaled)
        fprintf(stderr, "gsr-video-editor: failed to scale a frame on the gpu\n");
    return scaled;
}

static bool encode_frame(video_transcoder *self, cut_output *output, AVFrame *frame, int64_t input_us) {
    self->section.has_encoded_frame = true;
    self->section.last_encoded_us = input_us;

    const int64_t output_us = timestamp_shift_apply_us(&self->section.window.shift, input_us);
    cut_output_extend_end(output, output_us);

    AVFrame *input = scale_frame_on_gpu(self, frame);
    if (input) {
        input->pts = get_output_pts(self, output_us);
        input->duration = get_encoder_frame_duration(self);
    }

    const bool encoded = input && video_encoder_send_frame(&self->encoder, input) && write_encoded_packets(self, output);
    av_frame_unref(frame);
    return encoded;
}

static int64_t frame_time_us(const video_transcoder *self, const AVFrame *frame) {
    return av_rescale_q(frame->best_effort_timestamp, self->stream->time_base, AV_TIME_BASE_Q);
}

static void set_origin_if_unknown(video_transcoder *self, const AVFrame *first_frame) {
    if (self->section.origin_known)
        return;

    self->section.origin_known = true;
    self->section.window.shift.origin = first_frame->best_effort_timestamp;
    self->section.window.shift.origin_time_base = self->stream->time_base;
}

static bool encode_held_frame(video_transcoder *self, cut_output *output) {
    AVFrame *held = self->section.held;
    if (!held->buf[0])
        return true;

    set_origin_if_unknown(self, held);
    return encode_frame(self, output, held, frame_time_us(self, held));
}

static bool handle_decoded_frame(video_transcoder *self, cut_output *output, AVFrame *frame) {
    if (frame->best_effort_timestamp == AV_NOPTS_VALUE) {
        av_frame_unref(frame);
        return true;
    }

    const section_window *window = &self->section.window;
    const int64_t frame_us = frame_time_us(self, frame);
    if (frame_us <= window->start_us + FRAME_TIME_TOLERANCE_US) {
        av_frame_unref(self->section.held);
        av_frame_move_ref(self->section.held, frame);
        return true;
    }

    if (frame_us >= window->end_us - FRAME_TIME_TOLERANCE_US) {
        av_frame_unref(frame);
        return true;
    }

    if (!encode_held_frame(self, output)) {
        av_frame_unref(frame);
        return false;
    }

    set_origin_if_unknown(self, frame);
    return encode_frame(self, output, frame, frame_us);
}

static bool receive_decoded_frames(video_transcoder *self, cut_output *output) {
    for (;;) {
        const int result = avcodec_receive_frame(self->decoder.codec_ctx, self->decoded);
        if (result < 0)
            return true;
        if (!handle_decoded_frame(self, output, self->decoded))
            return false;
    }
}

bool video_transcoder_handle_packet(video_transcoder *self, cut_output *output, const AVPacket *packet) {
    avcodec_send_packet(self->decoder.codec_ctx, packet);
    return receive_decoded_frames(self, output);
}

bool video_transcoder_drain(video_transcoder *self, cut_output *output) {
    avcodec_send_packet(self->decoder.codec_ctx, NULL);
    return receive_decoded_frames(self, output) && encode_held_frame(self, output);
}

bool video_transcoder_get_origin(const video_transcoder *self, int64_t *origin) {
    if (!self->section.origin_known)
        return false;

    *origin = self->section.window.shift.origin;
    return true;
}

bool video_transcoder_tonemaps(const video_transcoder *self) {
    return self->encoder_choice.target.tonemap;
}

bool video_transcoder_end_section(video_transcoder *self, cut_output *output) {
    avcodec_flush_buffers(self->decoder.codec_ctx);
    if (!self->section.has_encoded_frame)
        return true;

    const section_window *window = &self->section.window;
    const int64_t frame_duration_us = av_rescale_q(self->frame_duration, self->stream->time_base, AV_TIME_BASE_Q);
    const int64_t end_us = FFMIN(window->end_us, self->section.last_encoded_us + frame_duration_us);
    cut_output_extend_end(output, timestamp_shift_apply_us(&window->shift, end_us));
    return true;
}

bool video_transcoder_finish(video_transcoder *self, cut_output *output) {
    return video_encoder_send_frame(&self->encoder, NULL) && write_encoded_packets(self, output);
}

bool video_transcoder_uses_two_passes(const video_transcoder *self) {
    return encoder_choice_uses_two_passes(&self->encoder_choice);
}

bool video_transcoder_start_second_pass(video_transcoder *self, cut_output *first_pass_output) {
    self->output = (output_timestamps){0};
    return video_transcoder_finish(self, first_pass_output) && video_encoder_start_second_pass(&self->encoder, &self->encoder_choice, self->stream);
}
