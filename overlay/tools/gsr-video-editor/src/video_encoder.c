#include "video_encoder.h"
#include "hardware.h"
#include "pixel_format.h"

#include <libavutil/log.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DEFAULT_H264_QP 22
#define ENCODER_GOP_SIZE 100000
#define PROBE_POOL_SIZE 1
#define UPLOAD_POOL_SIZE 16

typedef struct {
    const hardware_gpu *gpu;
    AVBufferRef *vaapi;
    AVBufferRef *cuda;
} hardware_devices;

typedef struct {
    const char *name;
    enum AVHWDeviceType device_type;
} encoder_candidate;

typedef struct {
    const char *encoder_name;
    const char *fast;
    const char *quality;
} encoder_preset_options;

static const encoder_preset_options encoder_presets[] = {
    { "libx264",    "preset=veryfast",                                                "preset=slow" },
    { "libx265",    "preset=veryfast",                                                "preset=fast" },
    { "libsvtav1",  "preset=8",                                                       "preset=6" },
    { "libaom-av1", "usage=realtime:cpu-used=8:row-mt=1:tile-columns=2:tile-rows=1", "usage=good:cpu-used=6:row-mt=1:tile-columns=2:tile-rows=1:lag-in-frames=0" },
    { "libvpx-vp9", "deadline=realtime:cpu-used=8:row-mt=1",                          "deadline=good:cpu-used=4:row-mt=1" },
    { "libvpx",     "deadline=realtime:cpu-used=8",                                   "deadline=good:cpu-used=3" },
    { "h264_nvenc", NULL,                                                             "preset=p6:tune=hq:multipass=fullres" },
    { "hevc_nvenc", NULL,                                                             "preset=p6:tune=hq:multipass=fullres" },
    { "av1_nvenc",  NULL,                                                             "preset=p6:tune=hq:multipass=fullres" },
    { "h264_qsv",   "preset=veryfast",                                                "preset=slow" },
    { "hevc_qsv",   "preset=veryfast",                                                "preset=slow" },
    { "av1_qsv",    "preset=veryfast",                                                "preset=slow" },
    { "h264_amf",   "quality=speed",                                                  "quality=quality" },
    { "hevc_amf",   "quality=speed",                                                  "quality=quality" },
    { "av1_amf",    "quality=speed",                                                  "quality=quality" },
};

#ifdef _WIN32
static const encoder_candidate h264_encoders[] = {
    { "h264_nvenc", AV_HWDEVICE_TYPE_CUDA },
    { "h264_qsv",   AV_HWDEVICE_TYPE_NONE },
    { "h264_amf",   AV_HWDEVICE_TYPE_NONE },
    { "libx264",    AV_HWDEVICE_TYPE_NONE },
};

static const encoder_candidate hevc_encoders[] = {
    { "hevc_nvenc", AV_HWDEVICE_TYPE_CUDA },
    { "hevc_qsv",   AV_HWDEVICE_TYPE_NONE },
    { "hevc_amf",   AV_HWDEVICE_TYPE_NONE },
    { "libx265",    AV_HWDEVICE_TYPE_NONE },
};

static const encoder_candidate av1_encoders[] = {
    { "av1_nvenc",  AV_HWDEVICE_TYPE_CUDA },
    { "av1_qsv",    AV_HWDEVICE_TYPE_NONE },
    { "av1_amf",    AV_HWDEVICE_TYPE_NONE },
    { "libsvtav1",  AV_HWDEVICE_TYPE_NONE },
    { "libaom-av1", AV_HWDEVICE_TYPE_NONE },
};

static const encoder_candidate vp9_encoders[] = {
    { "libvpx-vp9", AV_HWDEVICE_TYPE_NONE },
};

static const encoder_candidate vp8_encoders[] = {
    { "libvpx", AV_HWDEVICE_TYPE_NONE },
};
#else
static const encoder_candidate h264_encoders[] = {
    { "h264_vaapi", AV_HWDEVICE_TYPE_VAAPI },
    { "h264_nvenc", AV_HWDEVICE_TYPE_CUDA },
    { "libx264", AV_HWDEVICE_TYPE_NONE },
};

static const encoder_candidate hevc_encoders[] = {
    { "hevc_vaapi", AV_HWDEVICE_TYPE_VAAPI },
    { "hevc_nvenc", AV_HWDEVICE_TYPE_CUDA },
    { "libx265", AV_HWDEVICE_TYPE_NONE },
};

static const encoder_candidate av1_encoders[] = {
    { "av1_vaapi", AV_HWDEVICE_TYPE_VAAPI },
    { "av1_nvenc", AV_HWDEVICE_TYPE_CUDA },
    { "libsvtav1", AV_HWDEVICE_TYPE_NONE },
    { "libaom-av1", AV_HWDEVICE_TYPE_NONE },
};

static const encoder_candidate vp9_encoders[] = {
    { "vp9_vaapi", AV_HWDEVICE_TYPE_VAAPI },
    { "libvpx-vp9", AV_HWDEVICE_TYPE_NONE },
};

static const encoder_candidate vp8_encoders[] = {
    { "vp8_vaapi", AV_HWDEVICE_TYPE_VAAPI },
    { "libvpx", AV_HWDEVICE_TYPE_NONE },
};
#endif

static int get_encoder_candidates(enum AVCodecID codec_id, const encoder_candidate **candidates) {
    switch (codec_id) {
    case AV_CODEC_ID_H264: *candidates = h264_encoders; return FF_ARRAY_ELEMS(h264_encoders);
    case AV_CODEC_ID_HEVC: *candidates = hevc_encoders; return FF_ARRAY_ELEMS(hevc_encoders);
    case AV_CODEC_ID_AV1:  *candidates = av1_encoders;  return FF_ARRAY_ELEMS(av1_encoders);
    case AV_CODEC_ID_VP9:  *candidates = vp9_encoders;  return FF_ARRAY_ELEMS(vp9_encoders);
    case AV_CODEC_ID_VP8:  *candidates = vp8_encoders;  return FF_ARRAY_ELEMS(vp8_encoders);
    default:
        *candidates = NULL;
        return 0;
    }
}

static const encoder_preset_options *find_encoder_preset_options(const char *encoder_name) {
    for (size_t i = 0; i < FF_ARRAY_ELEMS(encoder_presets); ++i) {
        if (strcmp(encoder_presets[i].encoder_name, encoder_name) == 0)
            return &encoder_presets[i];
    }
    return NULL;
}

int encoder_qp_scale(enum AVCodecID codec_id) {
    switch (codec_id) {
    case AV_CODEC_ID_AV1:
    case AV_CODEC_ID_VP9:
        return 4;
    case AV_CODEC_ID_VP8:
        return 2;
    default:
        return 1;
    }
}

static bool parse_positive_int64(const AVDictionary *metadata, const char *key, int64_t *value) {
    const AVDictionaryEntry *entry = av_dict_get(metadata, key, NULL, 0);
    if (!entry)
        return false;

    char *end = NULL;
    const long long parsed = strtoll(entry->value, &end, 10);
    if (end == entry->value || *end != '\0' || parsed <= 0)
        return false;

    *value = parsed;
    return true;
}

rate_control rate_control_from_metadata(const AVDictionary *metadata, const AVCodecParameters *codecpar) {
    const AVDictionaryEntry *bitrate_mode = av_dict_get(metadata, "gsr_bitrate_mode", NULL, 0);
    int64_t bitrate = 0;
    if (bitrate_mode && strcmp(bitrate_mode->value, "cbr") == 0 && parse_positive_int64(metadata, "gsr_video_bitrate", &bitrate))
        return (rate_control){ .mode = RATE_CONTROL_CBR, .bitrate = bitrate };

    int64_t qp = 0;
    if (parse_positive_int64(metadata, "gsr_qp", &qp))
        return (rate_control){ .mode = RATE_CONTROL_QP, .qp = (int)qp };

    const double bit_depth_multiplier = pixel_format_depth(codecpar->format) > 8 ? 0.8 : 1.0;
    return (rate_control){ .mode = RATE_CONTROL_QP, .qp = (int)(DEFAULT_H264_QP * encoder_qp_scale(codecpar->codec_id) * bit_depth_multiplier) };
}

static AVRational stream_frame_rate(const AVStream *stream) {
    if (stream->avg_frame_rate.num > 0 && stream->avg_frame_rate.den > 0)
        return stream->avg_frame_rate;
    if (stream->r_frame_rate.num > 0 && stream->r_frame_rate.den > 0)
        return stream->r_frame_rate;
    return (AVRational){ 60, 1 };
}

encoder_target encoder_target_from_stream(const AVStream *stream) {
    const AVCodecParameters *codecpar = stream->codecpar;
    return (encoder_target){
        .codec_id = codecpar->codec_id,
        .width = codecpar->width,
        .height = codecpar->height,
        .frame_rate = stream_frame_rate(stream),
        .time_base = stream->time_base,
        .preset = ENCODER_PRESET_FAST,
        .preferred_format = codecpar->format,
        .fallback_format = AV_PIX_FMT_NONE,
        .gop_size = ENCODER_GOP_SIZE,
        .global_header = true,
    };
}

static const enum AVPixelFormat *get_codec_pixel_formats(const AVCodec *codec) {
#if LIBAVCODEC_VERSION_INT >= AV_VERSION_INT(61, 13, 100)
    const void *formats = NULL;
    int num_formats = 0;
    if (avcodec_get_supported_config(NULL, codec, AV_CODEC_CONFIG_PIX_FORMAT, 0, &formats, &num_formats) < 0)
        return NULL;
    return formats;
#else
    return codec->pix_fmts;
#endif
}

static bool is_hardware_pixel_format(enum AVPixelFormat pix_fmt) {
    const AVPixFmtDescriptor *desc = av_pix_fmt_desc_get(pix_fmt);
    return desc && (desc->flags & AV_PIX_FMT_FLAG_HWACCEL);
}

static enum AVPixelFormat vaapi_sw_format(enum AVPixelFormat format) {
    const AVPixFmtDescriptor *desc = av_pix_fmt_desc_get(format);
    if (!desc)
        return AV_PIX_FMT_NONE;

    const bool high_bit_depth = desc->comp[0].depth > 8;
    if (desc->log2_chroma_w == 1 && desc->log2_chroma_h == 1)
        return high_bit_depth ? AV_PIX_FMT_P010 : AV_PIX_FMT_NV12;
    if (pixel_format_is_yuv444(format))
        return high_bit_depth ? AV_PIX_FMT_XV30LE : AV_PIX_FMT_VUYX;
    return AV_PIX_FMT_NONE;
}

static enum AVPixelFormat closest_supported_sw_format(const AVCodec *codec, enum AVPixelFormat source_format) {
    const enum AVPixelFormat *formats = get_codec_pixel_formats(codec);
    if (!formats)
        return source_format;

    enum AVPixelFormat sw_formats[64];
    int num_sw_formats = 0;
    for (int i = 0; formats[i] != AV_PIX_FMT_NONE && num_sw_formats < (int)FF_ARRAY_ELEMS(sw_formats) - 1; ++i) {
        if (!is_hardware_pixel_format(formats[i]))
            sw_formats[num_sw_formats++] = formats[i];
    }
    sw_formats[num_sw_formats] = AV_PIX_FMT_NONE;
    return num_sw_formats > 0 ? avcodec_find_best_pix_fmt_of_list(sw_formats, source_format, 0, NULL) : AV_PIX_FMT_NONE;
}

static enum AVPixelFormat candidate_sw_format(const encoder_candidate *candidate, const AVCodec *codec, enum AVPixelFormat preferred_format) {
    if (candidate->device_type == AV_HWDEVICE_TYPE_VAAPI)
        return vaapi_sw_format(preferred_format);
    return closest_supported_sw_format(codec, preferred_format);
}

static bool is_encoder(const encoder_choice *choice, const char *name) {
    return strcmp(choice->codec->name, name) == 0;
}

static bool is_software_encoder_name(const char *name) {
    return strncmp(name, "lib", 3) == 0;
}

static bool is_libvpx_or_libaom(const encoder_choice *choice) {
    return is_encoder(choice, "libvpx") || is_encoder(choice, "libvpx-vp9") || is_encoder(choice, "libaom-av1");
}

bool encoder_choice_uses_two_passes(const encoder_choice *self) {
    return self->rate_control.mode == RATE_CONTROL_AVERAGE_BITRATE && is_libvpx_or_libaom(self);
}

static void set_preset_options(AVCodecContext *codec_ctx, AVDictionary **options, const encoder_choice *choice) {
    const encoder_preset_options *preset = find_encoder_preset_options(choice->codec->name);
    const char *preset_options = preset ? (choice->target.preset == ENCODER_PRESET_QUALITY ? preset->quality : preset->fast) : NULL;
    if (preset_options)
        av_dict_parse_string(options, preset_options, "=", ":", 0);

    if (choice->device_type == AV_HWDEVICE_TYPE_VAAPI && choice->target.preset == ENCODER_PRESET_QUALITY)
        codec_ctx->compression_level = hardware_vaapi_best_quality_level(choice->device_ctx);
}

static void set_software_qp_options(AVDictionary **options, const encoder_choice *choice) {
    const int qp = choice->rate_control.qp;
    if (is_encoder(choice, "libx264") || is_encoder(choice, "libx265"))
        av_dict_set_int(options, "qp", qp, 0);
    else if (is_encoder(choice, "libsvtav1") || is_libvpx_or_libaom(choice))
        av_dict_set_int(options, "crf", qp / encoder_qp_scale(choice->codec->id), 0);
}

static void set_bitrate(AVCodecContext *codec_ctx, AVDictionary **options, const encoder_choice *choice) {
    const int64_t bitrate = choice->rate_control.bitrate;
    codec_ctx->bit_rate = bitrate;

    /* libvpx and libaom only widen the quantizer range to save bits once the size overshoots by overshoot-pct (50% by default in libvpx), so short videos end up larger than the target size */
    if (encoder_choice_uses_two_passes(choice)) {
        av_dict_set(options, "overshoot-pct", "0", 0);
        return;
    }

    /* SVT-AV1 refuses CBR and a max bitrate in its default (random access) prediction mode, so it uses VBR without overshooting */
    if (is_encoder(choice, "libsvtav1")) {
        av_dict_set(options, "svtav1-params", "overshoot-pct=0", 0);
        return;
    }

    codec_ctx->rc_max_rate = bitrate;
    codec_ctx->rc_buffer_size = (int)FFMIN(bitrate, INT_MAX);
    if (is_libvpx_or_libaom(choice))
        codec_ctx->rc_min_rate = bitrate;
}

static void set_rate_control_options(AVCodecContext *codec_ctx, AVDictionary **options, const encoder_choice *choice) {
    const rate_control *rate_control = &choice->rate_control;
    const bool constant_qp = rate_control->mode == RATE_CONTROL_QP;
    if (!constant_qp)
        set_bitrate(codec_ctx, options, choice);

    switch (choice->device_type) {
    case AV_HWDEVICE_TYPE_VAAPI:
        av_dict_set(options, "rc_mode", constant_qp ? "CQP" : "CBR", 0);
        if (constant_qp)
            codec_ctx->global_quality = rate_control->qp;
        break;
    case AV_HWDEVICE_TYPE_CUDA:
        av_dict_set(options, "rc", constant_qp ? "constqp" : "cbr", 0);
        if (constant_qp)
            av_dict_set_int(options, "qp", rate_control->qp, 0);
        break;
    default:
        if (constant_qp)
            set_software_qp_options(options, choice);
        break;
    }
}

static encoder_pass get_starting_pass(const encoder_choice *choice) {
    return encoder_choice_uses_two_passes(choice) ? ENCODER_PASS_FIRST : ENCODER_PASS_ONLY;
}

static int get_pass_flags(encoder_pass pass) {
    switch (pass) {
    case ENCODER_PASS_FIRST:  return AV_CODEC_FLAG_PASS1;
    case ENCODER_PASS_SECOND: return AV_CODEC_FLAG_PASS2;
    default:                  return 0;
    }
}

static AVCodecContext *alloc_encoder_context(const encoder_choice *choice, const AVStream *stream, encoder_pass pass) {
    const AVCodecParameters *codecpar = stream->codecpar;
    AVCodecContext *codec_ctx = avcodec_alloc_context3(choice->codec);
    if (!codec_ctx)
        return NULL;

    codec_ctx->width = choice->target.width;
    codec_ctx->height = choice->target.height;
    codec_ctx->sample_aspect_ratio = codecpar->sample_aspect_ratio;
    codec_ctx->time_base = choice->target.time_base;
    codec_ctx->framerate = choice->target.frame_rate;
    codec_ctx->thread_count = 0;
    codec_ctx->color_range = codecpar->color_range;
    codec_ctx->color_primaries = choice->target.tonemap ? AVCOL_PRI_BT709 : codecpar->color_primaries;
    codec_ctx->color_trc = choice->target.tonemap ? AVCOL_TRC_BT709 : codecpar->color_trc;
    codec_ctx->colorspace = choice->target.tonemap ? AVCOL_SPC_BT709 : codecpar->color_space;
    codec_ctx->chroma_sample_location = codecpar->chroma_location;
    codec_ctx->gop_size = choice->target.gop_size;
    codec_ctx->max_b_frames = 0;
    codec_ctx->flags |= AV_CODEC_FLAG_CLOSED_GOP | get_pass_flags(pass);
    if (choice->target.global_header)
        codec_ctx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    return codec_ctx;
}

static AVBufferRef *create_vaapi_frames_ctx(AVBufferRef *device_ctx, enum AVPixelFormat sw_format, int width, int height, int pool_size) {
    AVBufferRef *frames_ref = av_hwframe_ctx_alloc(device_ctx);
    if (!frames_ref)
        return NULL;

    AVHWFramesContext *frames_ctx = (AVHWFramesContext*)frames_ref->data;
    frames_ctx->format = AV_PIX_FMT_VAAPI;
    frames_ctx->sw_format = sw_format;
    frames_ctx->width = width;
    frames_ctx->height = height;
    frames_ctx->initial_pool_size = pool_size;
    if (av_hwframe_ctx_init(frames_ref) < 0)
        av_buffer_unref(&frames_ref);
    return frames_ref;
}

typedef struct {
    const char *key;
    const char *value;
} encoder_option;

static encoder_option get_low_delay_option(const encoder_choice *choice) {
    if (choice->device_type == AV_HWDEVICE_TYPE_VAAPI)
        return (encoder_option){ "async_depth", "1" };
    if (choice->device_type == AV_HWDEVICE_TYPE_CUDA)
        return (encoder_option){ "delay", "0" };
    if (is_encoder(choice, "libx264"))
        return (encoder_option){ "tune", "zerolatency" };
    return (encoder_option){ NULL, NULL };
}

static bool open_encoder_context(AVCodecContext *codec_ctx, const encoder_choice *choice) {
    AVDictionary *options = NULL;
    set_preset_options(codec_ctx, &options, choice);
    set_rate_control_options(codec_ctx, &options, choice);
    const encoder_option low_delay_option = get_low_delay_option(choice);
    if (choice->target.low_delay && low_delay_option.key)
        av_dict_set(&options, low_delay_option.key, low_delay_option.value, 0);
    if (av_opt_find((void*)&choice->codec->priv_class, "forced-idr", NULL, 0, AV_OPT_SEARCH_FAKE_OBJ))
        av_dict_set(&options, "forced-idr", "1", 0);
    const int result = avcodec_open2(codec_ctx, choice->codec, &options);
    av_dict_free(&options);
    return result >= 0;
}

static bool can_open_encoder(const encoder_choice *choice, const AVStream *stream) {
    AVCodecContext *codec_ctx = alloc_encoder_context(choice, stream, get_starting_pass(choice));
    if (!codec_ctx)
        return false;

    const int log_level = silence_ffmpeg_log();

    bool opened = false;
    if (choice->device_type == AV_HWDEVICE_TYPE_VAAPI) {
        codec_ctx->pix_fmt = AV_PIX_FMT_VAAPI;
        codec_ctx->hw_frames_ctx = create_vaapi_frames_ctx(choice->device_ctx, choice->sw_format, codec_ctx->width, codec_ctx->height, PROBE_POOL_SIZE);
        opened = codec_ctx->hw_frames_ctx && open_encoder_context(codec_ctx, choice);
    } else {
        codec_ctx->pix_fmt = choice->sw_format;
        opened = open_encoder_context(codec_ctx, choice);
    }

    avcodec_free_context(&codec_ctx);
    av_log_set_level(log_level);
    return opened;
}

static AVBufferRef *get_device(hardware_devices *devices, enum AVHWDeviceType device_type) {
    AVBufferRef **device = NULL;
    switch (device_type) {
    case AV_HWDEVICE_TYPE_VAAPI: device = &devices->vaapi; break;
    case AV_HWDEVICE_TYPE_CUDA:  device = &devices->cuda;  break;
    default:                     return NULL;
    }

    if (!*device)
        *device = hardware_device_create(device_type, devices->gpu);
    return *device;
}

static bool find_encoder_for_format(encoder_choice *self, const AVStream *stream, const encoder_target *target, enum AVPixelFormat format,
                                    rate_control rate_control, hardware_devices *devices)
{
    const encoder_candidate *candidates = NULL;
    const int num_candidates = get_encoder_candidates(target->codec_id, &candidates);
    for (int i = 0; i < num_candidates && !self->codec; ++i) {
        if (devices->gpu && devices->gpu->cpu_only && !is_software_encoder_name(candidates[i].name))
            continue;

        const AVCodec *codec = avcodec_find_encoder_by_name(candidates[i].name);
        const enum AVPixelFormat sw_format = codec ? candidate_sw_format(&candidates[i], codec, format) : AV_PIX_FMT_NONE;
        const bool keeps_bit_depth = (pixel_format_depth(sw_format) > 8) == (pixel_format_depth(format) > 8);
        if (sw_format == AV_PIX_FMT_NONE || !keeps_bit_depth || !pixel_formats_have_same_chroma(sw_format, format))
            continue;

        AVBufferRef *device_ctx = get_device(devices, candidates[i].device_type);
        if (candidates[i].device_type != AV_HWDEVICE_TYPE_NONE && !device_ctx)
            continue;

        encoder_choice choice = {
            .codec = codec,
            .device_type = candidates[i].device_type,
            .device_ctx = device_ctx,
            .sw_format = sw_format,
            .target = *target,
            .rate_control = rate_control,
        };
        choice.target.preferred_format = format;
        if (can_open_encoder(&choice, stream)) {
            *self = choice;
            self->device_ctx = device_ctx ? av_buffer_ref(device_ctx) : NULL;
        }
    }
    return self->codec != NULL;
}

bool encoder_choice_find(encoder_choice *self, const AVStream *stream, const encoder_target *target, rate_control rate_control, const hardware_gpu *gpu) {
    *self = (encoder_choice){ .target = *target, .rate_control = rate_control };

    hardware_devices devices = { .gpu = gpu };
    if (!find_encoder_for_format(self, stream, target, target->preferred_format, rate_control, &devices) && target->fallback_format != AV_PIX_FMT_NONE)
        find_encoder_for_format(self, stream, target, target->fallback_format, rate_control, &devices);

    av_buffer_unref(&devices.vaapi);
    av_buffer_unref(&devices.cuda);

    if (!self->codec)
        fprintf(stderr, "gsr-video-editor: found no encoder for %s\n", avcodec_get_name(target->codec_id));
    return self->codec != NULL;
}

void encoder_choice_free(encoder_choice *self) {
    av_buffer_unref(&self->device_ctx);
    *self = (encoder_choice){0};
}

bool encoder_choice_can_encode_frame(const encoder_choice *choice, const AVFrame *frame) {
    if (choice->target.tonemap || choice->device_type == AV_HWDEVICE_TYPE_NONE || frame->format != hardware_pixel_format(choice->device_type) || !frame->hw_frames_ctx)
        return false;

    const AVHWFramesContext *frames_ctx = (const AVHWFramesContext*)frame->hw_frames_ctx->data;
    return frame->width == choice->target.width && frame->height == choice->target.height && pixel_formats_have_same_depth_and_chroma(frames_ctx->sw_format, choice->sw_format);
}

static void init_frame_converter(video_encoder *self, const encoder_choice *choice) {
    const frame_converter_target target = {
        .width = self->codec_ctx->width,
        .height = self->codec_ctx->height,
        .format = choice->sw_format,
        .color_range = self->codec_ctx->color_range,
        .tonemap = choice->target.tonemap,
    };
    frame_converter_init(&self->converter, &target);
}

static bool open_codec(video_encoder *self, const encoder_choice *choice) {
    if (open_encoder_context(self->codec_ctx, choice))
        return true;

    fprintf(stderr, "gsr-video-editor: failed to open the %s encoder\n", choice->codec->name);
    return false;
}

bool video_encoder_open(video_encoder *self, const encoder_choice *choice, const AVStream *stream, const AVFrame *first_frame) {
    *self = (video_encoder){ .tonemap = choice->target.tonemap, .pass = get_starting_pass(choice) };
    self->codec_ctx = alloc_encoder_context(choice, stream, self->pass);
    if (!self->codec_ctx)
        return false;

    init_frame_converter(self, choice);
    if (encoder_choice_can_encode_frame(choice, first_frame)) {
        self->codec_ctx->pix_fmt = first_frame->format;
        self->codec_ctx->hw_frames_ctx = av_buffer_ref(first_frame->hw_frames_ctx);
    } else if (choice->device_type == AV_HWDEVICE_TYPE_VAAPI) {
        self->upload_frames_ctx = create_vaapi_frames_ctx(choice->device_ctx, choice->sw_format, self->codec_ctx->width, self->codec_ctx->height, UPLOAD_POOL_SIZE);
        if (!self->upload_frames_ctx)
            return false;
        self->codec_ctx->pix_fmt = AV_PIX_FMT_VAAPI;
        self->codec_ctx->hw_frames_ctx = av_buffer_ref(self->upload_frames_ctx);
    } else {
        self->codec_ctx->pix_fmt = choice->sw_format;
    }
    return open_codec(self, choice);
}

bool video_encoder_start_second_pass(video_encoder *self, const encoder_choice *choice, const AVStream *stream) {
    if (!self->codec_ctx->stats_out) {
        fprintf(stderr, "gsr-video-editor: the %s encoder gave no statistics in the first pass\n", choice->codec->name);
        return false;
    }

    AVCodecContext *codec_ctx = alloc_encoder_context(choice, stream, ENCODER_PASS_SECOND);
    self->first_pass_stats = av_strdup(self->codec_ctx->stats_out);
    if (!codec_ctx || !self->first_pass_stats) {
        avcodec_free_context(&codec_ctx);
        return false;
    }

    codec_ctx->pix_fmt = self->codec_ctx->pix_fmt;
    codec_ctx->stats_in = self->first_pass_stats;
    avcodec_free_context(&self->codec_ctx);
    self->codec_ctx = codec_ctx;
    self->pass = ENCODER_PASS_SECOND;
    return open_codec(self, choice);
}

static AVFrame *upload_frame(video_encoder *self, AVFrame *frame) {
    if (!self->upload_frames_ctx)
        return frame;

    if (!self->uploaded && !(self->uploaded = av_frame_alloc()))
        return NULL;

    AVFrame *uploaded = self->uploaded;
    av_frame_unref(uploaded);
    if (av_hwframe_get_buffer(self->upload_frames_ctx, uploaded, 0) < 0
        || av_hwframe_transfer_data(uploaded, frame, 0) < 0
        || av_frame_copy_props(uploaded, frame) < 0)
        return NULL;
    return uploaded;
}

static bool is_encoder_input_frame(const video_encoder *self, const AVFrame *frame) {
    const AVCodecContext *codec_ctx = self->codec_ctx;
    if (self->tonemap || frame->format != codec_ctx->pix_fmt || frame->width != codec_ctx->width || frame->height != codec_ctx->height)
        return false;
    return !frame->hw_frames_ctx || (codec_ctx->hw_frames_ctx && frame->hw_frames_ctx->data == codec_ctx->hw_frames_ctx->data);
}

static AVFrame *prepare_input_frame(video_encoder *self, AVFrame *frame) {
    if (is_encoder_input_frame(self, frame))
        return frame;

    AVFrame *converted = frame_converter_convert(&self->converter, frame);
    return converted ? upload_frame(self, converted) : NULL;
}

bool encoder_choice_supports_low_delay(const encoder_choice *self) {
    return get_low_delay_option(self).key != NULL;
}

bool video_encoder_accepts_frame(const video_encoder *self, const AVFrame *frame) {
    return self->upload_frames_ctx || !self->codec_ctx->hw_frames_ctx || is_encoder_input_frame(self, frame);
}

static bool send_frame(video_encoder *self, AVFrame *frame, enum AVPictureType pict_type) {
    AVFrame *input = NULL;
    if (frame) {
        frame->pict_type = pict_type;
        input = prepare_input_frame(self, frame);
        if (!input) {
            fprintf(stderr, "gsr-video-editor: failed to prepare a frame for the encoder\n");
            return false;
        }
    }

    const int result = avcodec_send_frame(self->codec_ctx, input);
    if (result < 0 && result != AVERROR_EOF) {
        fprintf(stderr, "gsr-video-editor: failed to encode a frame, error: %s\n", av_err2str(result));
        return false;
    }
    return true;
}

bool video_encoder_send_frame(video_encoder *self, AVFrame *frame) {
    return send_frame(self, frame, AV_PICTURE_TYPE_NONE);
}

bool video_encoder_send_keyframe(video_encoder *self, AVFrame *frame) {
    return send_frame(self, frame, AV_PICTURE_TYPE_I);
}

int video_encoder_receive_packet(video_encoder *self, AVPacket *packet) {
    for (;;) {
        const int result = avcodec_receive_packet(self->codec_ctx, packet);
        if (result < 0 || self->pass != ENCODER_PASS_FIRST)
            return result;
        av_packet_unref(packet);
    }
}

void video_encoder_close(video_encoder *self) {
    avcodec_free_context(&self->codec_ctx);
    av_freep(&self->first_pass_stats);
    av_buffer_unref(&self->upload_frames_ctx);
    av_frame_free(&self->uploaded);
    frame_converter_deinit(&self->converter);
    *self = (video_encoder){0};
}
