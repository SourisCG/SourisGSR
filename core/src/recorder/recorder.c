#include "../../include/recorder/recorder.h"
#include "../../include/recorder/error.h"
#include "../../include/recorder/audio_codec.h"
#include "../../include/recorder/video_codec.h"
#include "../../include/recorder/codec_select.h"
#include "../../include/recorder/muxer.h"
#include "../../include/recorder/replay_save.h"
#include "../../include/recorder/audio_capture.h"
#include "../../include/recorder/recording_clock.h"
#include "../../include/recorder/frame_pacing.h"
#include "../../include/recorder/frame_queue.h"
#include "../../include/recorder/perf_metrics.h"
#include "../../include/recorder/screenshot.h"
#ifdef _WIN32
#include "../../include/capture/win_capture.h"
#include "../../include/encoder/video/d3d11.h"
#endif
#include "../../include/encoder/encoder.h"
#include "../../include/encoder/video/video.h"
#include "../../include/window/window.h"
#include "../../include/color_conversion.h"
#include "../../include/plugins.h"
#include "../../include/utils.h"
#include "../../include/ffmpeg_utils.h"
#include "../../include/log.h"
#include "../../include/souris_gain.h"

#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <math.h>
#include <assert.h>
#include <limits.h>
#include <inttypes.h>
#ifndef PATH_MAX
#define PATH_MAX 4096
#endif
#ifndef _WIN32
#include <unistd.h>
#endif
#include <stdatomic.h>

#include <libavutil/time.h>
#include <libavutil/mastering_display_metadata.h>
#include <libavformat/avformat.h>

#define GSR_VIDEO_STREAM_INDEX 0

/* OBS-style bounded capture->encoder ring. Eight frames absorb a ~130 ms
   encode/disk stall; overflow drops the oldest frame and the encoder fills
   the PTS gap with duplicates. */
#define GSR_RECORDER_FRAME_QUEUE_CAPACITY 8
/* Log a pathological catch-up without ever skipping its PTS slots. */
#define GSR_RECORDER_CATCHUP_LOG_SECONDS 10.0

#define GSR_SET_PAUSED_REQUEST_NONE -1
#define GSR_SET_PAUSED_REQUEST_UNPAUSE 0
#define GSR_SET_PAUSED_REQUEST_PAUSE 1

#define GSR_REPLAY_RECORDING_REQUEST_NONE 0
#define GSR_REPLAY_RECORDING_REQUEST_TOGGLE 1
#define GSR_REPLAY_RECORDING_REQUEST_START 2
#define GSR_REPLAY_RECORDING_REQUEST_STOP 3

struct gsr_recorder {
    gsr_recorder_settings settings;
    gsr_recorder_callbacks callbacks;
    gsr_windowing *windowing;
    gsr_egl *egl;
    gsr_window *window;
    gsr_capture_deps *capture_deps;
    gsr_capture_sources *capture_sources;
    gsr_audio_input_tracks *audio_input_tracks;

    char file_extension[32];
    bool force_no_audio_offset;
    double target_fps;
    bool uses_amix;
    bool audio_only;
    bool hdr;
    bool low_power;
    vec2i video_size;

    AVFormatContext *av_format_context;
    AVStream *video_stream;
    AVCodecContext *video_codec_context;
    AVFrame *video_frame;
    gsr_video_sources video_sources_data;
    gsr_video_sources *video_sources;
    gsr_encoder encoder;
    bool encoder_initialized;
    gsr_video_encoder *video_encoder;
    gsr_color_conversion color_conversion;
    bool color_conversion_initialized;
    gsr_color_conversion *output_color_conversion;
    gsr_plugins plugins;
    gsr_recording_clock *recording_clock;
    gsr_audio_capture audio_capture;
    bool audio_capture_initialized;
    gsr_replay_save replay_save;

    gsr_recording_output replay_recording_output;
    size_t replay_recording_items[GSR_MAX_RECORDING_DESTINATIONS];
    size_t num_replay_recording_items;
    char replay_recording_filepath[PATH_MAX];
    bool replay_recording;

    double fps_start_time;
    int fps_counter;
    int damage_fps_counter;
    gsr_perf_metrics perf_metrics;
    uint64_t perf_last_dropped;
    uint64_t perf_last_encoder_dropped;
    uint64_t perf_last_mux_ns;
    bool paused;
    double record_start_time;
    int64_t video_pts_counter;
    int64_t video_prev_pts;
    bool hdr_metadata_set;

    /* OBS-like capture->encoder pipeline. The capture thread never calls
       avcodec/muxer/replay code when this is enabled. */
    gsr_frame_queue *frame_queue;
    platform_thread_t encoder_thread;
    bool encoder_thread_created;
    bool use_async_pipeline;
    atomic_int encoder_thread_stop;
    gsr_cfr_timeline cfr_timeline;
    AVFrame *encoder_last_frame;
    bool has_captured_frame;
    double last_catchup_log_time;

    atomic_int running;
    atomic_int toggle_pause;
    atomic_int set_paused_request;
    atomic_int replay_recording_request;
    atomic_int replay_recording_state;
    atomic_int save_replay_seconds;
    atomic_int save_replay_restart_replay;
    bool should_stop_error;
    bool force_iframe_frame;
    int audio_max_frame_size;
    const char **plugin_filepaths;
    int num_plugin_filepaths;
#ifdef GSR_APP_AUDIO
    gsr_pipewire_audio *pipewire_audio;
#endif
};

static void gsr_recorder_stop_recording(gsr_recorder *self);

static int recorder_setup_container(gsr_recorder *self) {
    // The output format is automatically guessed by the file extension
    avformat_alloc_output_context2(&self->av_format_context, NULL, self->settings.container_format, self->settings.filename);
    if (!self->av_format_context) {
        if(self->settings.container_format) {
            if(strcmp(self->settings.container_format, "whip") == 0)
                gsr_log(GSR_LOG_LEVEL_ERROR, "Container format 'whip' is not supported by your FFmpeg version. Whip streaming requires FFmpeg version 8.0 or later");
            else
                gsr_log(GSR_LOG_LEVEL_ERROR, "Container format '%s' (argument -c) is not valid", self->settings.container_format);
        } else {
            gsr_log(GSR_LOG_LEVEL_ERROR, "Failed to deduce container format from file extension. Use the '-c' option to specify container format");
            args_parser_print_usage();
            return GSR_ERROR_GENERIC;
        }
        return GSR_ERROR_GENERIC;
    }

    set_format_context_options(self->av_format_context);

    const AVOutputFormat *output_format = self->av_format_context->oformat;

    const char *file_extensions = output_format->extensions ? output_format->extensions : "";
    const char *file_extension_end = strchr(file_extensions, ',');
    if(file_extension_end)
        snprintf(self->file_extension, sizeof(self->file_extension), "%.*s", (int)(file_extension_end - file_extensions), file_extensions);
    else
        snprintf(self->file_extension, sizeof(self->file_extension), "%s", file_extensions);

    if(self->file_extension[0] == '\0')
        snprintf(self->file_extension, sizeof(self->file_extension), "%s", self->settings.container_format ? self->settings.container_format : "");

    if(!self->audio_only && strcmp(self->file_extension, "mp3") == 0) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "the mp3 container doesn't support video. Record without the -w option to record audio only");
        return GSR_ERROR_GENERIC;
    }

    self->force_no_audio_offset = self->settings.is_livestream || self->settings.is_output_piped || (strcmp(self->file_extension, "mp4") != 0 && strcmp(self->file_extension, "mkv") != 0 && strcmp(self->file_extension, "webm") != 0);
    self->target_fps = 1.0 / (double)self->settings.fps;

    self->uses_amix = gsr_audio_input_tracks_should_use_amix(self->audio_input_tracks);
    self->settings.audio_codec = select_audio_codec_with_fallback(self->settings.audio_codec, self->file_extension, self->uses_amix, self->settings.audio_codec_specified);
    if(!self->audio_only)
        self->settings.video_codec = video_codec_fallback_for_container(self->settings.video_codec, self->file_extension);

    // The whip muxer is network only so local recordings created while streaming with whip (-ro and replay) are saved as mkv instead,
    // see gsr_recording_output_start
    if(strcmp(self->file_extension, "whip") == 0)
        snprintf(self->file_extension, sizeof(self->file_extension), "mkv");

    return GSR_ERROR_OK;
}

static int recorder_setup_video_sources(gsr_recorder *self) {
    self->video_size = (vec2i){0, 0};
    if(self->audio_only)
        return GSR_ERROR_OK;

    const int video_sources_result = gsr_video_sources_create(&self->video_sources_data, &self->settings, self->egl, self->capture_deps, false, self->capture_sources, &self->video_size);
    if(video_sources_result != GSR_ERROR_OK) {
        return video_sources_result;
    }

    self->video_sources = &self->video_sources_data;

    // (Some?) livestreaming services require at least one audio track to work.
    // If not audio is provided then create one silent audio track.
    if(self->settings.is_livestream && self->audio_input_tracks->num_items == 0) {
        gsr_log(GSR_LOG_LEVEL_INFO, "live streaming but no audio track was added. Adding a silent audio track");
        gsr_merged_audio_inputs silent_audio_track;
        memset(&silent_audio_track, 0, sizeof(silent_audio_track));
        gsr_audio_input silent_audio_input;
        memset(&silent_audio_input, 0, sizeof(silent_audio_input));
        if(!gsr_merged_audio_inputs_add(&silent_audio_track, &silent_audio_input) || !gsr_audio_input_tracks_add(self->audio_input_tracks, &silent_audio_track)) {
            return GSR_ERROR_GENERIC;
        }
    }

    self->video_stream = NULL;

    return GSR_ERROR_OK;
}

static int recorder_setup_encoder(gsr_recorder *self) {
    const size_t estimated_replay_buffer_packets = calculate_estimated_replay_buffer_packets(self->settings.replay_buffer_size_secs, self->settings.fps, self->settings.audio_codec, self->audio_input_tracks);
    self->recording_clock = gsr_recording_clock_create();
    if(!self->recording_clock) {
        return GSR_ERROR_GENERIC;
    }

    self->encoder_initialized = true;
    if(!gsr_encoder_init(&self->encoder, self->settings.replay_storage, estimated_replay_buffer_packets, self->settings.replay_buffer_size_secs, self->settings.filename)) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "failed to create encoder");
        return GSR_ERROR_GENERIC;
    }

    return GSR_ERROR_OK;
}

static int recorder_setup_video_encoder(gsr_recorder *self) {
    if(self->audio_only)
        return GSR_ERROR_OK;

    if(self->settings.video_encoder == GSR_VIDEO_ENCODER_HW_CPU && self->settings.video_codec != (gsr_video_codec)GSR_VIDEO_CODEC_AUTO && self->settings.video_codec != GSR_VIDEO_CODEC_H264) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "-encoder cpu was specified but a codec other than h264 was specified. -encoder cpu supports only h264 at the moment");
        return GSR_ERROR_GENERIC;
    }

    self->low_power = false;
    const AVCodec *video_codec_f = NULL;
    const int select_video_codec_result = select_video_codec_with_fallback(self->video_size, &self->settings, self->file_extension, self->egl, &self->low_power, &video_codec_f);
    if(select_video_codec_result != GSR_ERROR_OK) {
        return select_video_codec_result;
    }

    const enum AVPixelFormat video_pix_fmt = get_pixel_format(self->settings.video_codec, self->egl->gpu_info.vendor, self->settings.pixel_format, self->settings.video_encoder == GSR_VIDEO_ENCODER_HW_CPU);
    self->video_codec_context = create_video_codec_context(video_pix_fmt, video_codec_f, self->egl, &self->settings, self->video_size.x, self->video_size.y);
    if(!self->settings.is_replaying)
        self->video_stream = create_stream(self->av_format_context, self->video_codec_context);

    self->video_frame = av_frame_alloc();
    if(!self->video_frame) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "Failed to allocate video frame");
        return GSR_ERROR_GENERIC;
    }
    self->video_frame->format = self->video_codec_context->pix_fmt;
    self->video_frame->width = self->video_size.x;
    self->video_frame->height = self->video_size.y;
    self->video_frame->color_range = self->video_codec_context->color_range;
    self->video_frame->color_primaries = self->video_codec_context->color_primaries;
    self->video_frame->color_trc = self->video_codec_context->color_trc;
    self->video_frame->colorspace = self->video_codec_context->colorspace;
    self->video_frame->chroma_location = self->video_codec_context->chroma_sample_location;

    self->video_encoder = create_video_encoder(self->egl, &self->settings);
    if(!self->video_encoder) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "failed to create video encoder");
        return GSR_ERROR_GENERIC;
    }

    if(!gsr_video_encoder_start(self->video_encoder, self->video_codec_context, self->video_frame)) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "failed to start video encoder");
        return GSR_ERROR_GENERIC;
    }

    self->video_size.x = self->video_codec_context->width;
    self->video_size.y = self->video_codec_context->height;
    gsr_video_sources_update_with_real_video_size(self->video_sources, self->video_size);

    memset(&self->plugins, 0, sizeof(self->plugins));

    if(gsr_load_plugins(&self->plugins, self->plugin_filepaths, self->num_plugin_filepaths, &self->settings, self->egl, self->video_size) != GSR_ERROR_OK) {
        return GSR_ERROR_GENERIC;

    }

#ifdef _WIN32
    /* Windows uses the D3D11 capture/encode pipeline directly, so there is no
       OpenGL/EGL color conversion to initialize. Plugins are also EGL-based. */
    self->output_color_conversion = &self->color_conversion;
#else
    gsr_color_conversion_params color_conversion_params;
    memset(&color_conversion_params, 0, sizeof(color_conversion_params));
    color_conversion_params.color_range = self->settings.color_range;
    color_conversion_params.yuv_matrix = self->video_codec_context->colorspace == AVCOL_SPC_BT2020_NCL ? GSR_YUV_MATRIX_BT2020 : GSR_YUV_MATRIX_BT709;
    color_conversion_params.egl = self->egl;
    color_conversion_params.load_external_image_shader = gsr_video_sources_uses_external_image(self->video_sources);
    color_conversion_params.scaler_mode = (int)self->settings.scaler_mode;
    color_conversion_params.cas_sharpness = self->settings.cas_sharpness;
    gsr_video_encoder_get_textures(self->video_encoder, color_conversion_params.destination_textures, color_conversion_params.destination_textures_size, &color_conversion_params.num_destination_textures, &color_conversion_params.destination_color);

    self->color_conversion_initialized = true;
    if(gsr_color_conversion_init(&self->color_conversion, &color_conversion_params) != 0) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "main: failed to create color conversion");
        return GSR_ERROR_GENERIC;
    }

    gsr_color_conversion_clear(&self->color_conversion);

    self->output_color_conversion = self->plugins.num_plugins > 0 ? &self->plugins.color_conversion : &self->color_conversion;
#endif

    if(self->settings.video_encoder == GSR_VIDEO_ENCODER_HW_CPU) {
        if(!open_video_software(self->video_codec_context, &self->settings)) {
            return GSR_ERROR_GENERIC;
        }
    } else {
        if(!open_video_hardware(self->video_codec_context, self->low_power, self->egl, &self->settings)) {
            return GSR_ERROR_GENERIC;
        }
    }

    if(self->video_stream) {
        avcodec_parameters_from_context(self->video_stream->codecpar, self->video_codec_context);
        const size_t video_destination_id = gsr_encoder_add_recording_destination(&self->encoder, self->video_codec_context, self->av_format_context, self->video_stream, GSR_RECORDING_FIRST_PTS_CAPTURE_START);
        if(self->settings.write_first_frame_ts && video_destination_id != (size_t)-1) {
            char ts_filepath[PATH_MAX + 4];
            snprintf(ts_filepath, sizeof(ts_filepath), "%s.ts", self->settings.filename);
            gsr_encoder_set_recording_destination_first_frame_ts_filepath(&self->encoder, video_destination_id, ts_filepath);
        }
    }

    return GSR_ERROR_OK;
}

static int recorder_setup_audio_track(gsr_recorder *self, const gsr_merged_audio_inputs *merged_audio_inputs, int audio_stream_index, gsr_audio_track *audio_track) {
    const bool use_amix = gsr_audio_inputs_should_use_amix(merged_audio_inputs);

    memset(audio_track, 0, sizeof(*audio_track));
    audio_track->stream_index = audio_stream_index;
    audio_track->codec_context = create_audio_codec_context(self->settings.fps, self->settings.audio_codec, use_amix, self->settings.audio_bitrate);
    if(!audio_track->codec_context)
        return GSR_ERROR_GENERIC;

    AVStream *audio_stream = NULL;
    if(!self->settings.is_replaying) {
        audio_stream = create_stream(self->av_format_context, audio_track->codec_context);
        if(!audio_stream)
            return GSR_ERROR_GENERIC;

        if(gsr_encoder_add_recording_destination(&self->encoder, audio_track->codec_context, self->av_format_context, audio_stream, GSR_RECORDING_FIRST_PTS_CAPTURE_START) == (size_t)-1)
            gsr_log(GSR_LOG_LEVEL_ERROR, "added too many audio sources");
    }

    snprintf(audio_track->name, sizeof(audio_track->name), "%s", merged_audio_inputs->track_name);
    if(audio_stream && audio_track->name[0] != '\0' && !self->settings.exclude_metadata)
        av_dict_set(&audio_stream->metadata, "title", audio_track->name, 0);

    if(!open_audio(audio_track->codec_context, self->settings.ffmpeg_audio_opts))
        return GSR_ERROR_GENERIC;

    if(audio_stream)
        avcodec_parameters_from_context(audio_stream->codecpar, audio_track->codec_context);

    #if LIBAVCODEC_VERSION_MAJOR < 60
    const int num_channels = audio_track->codec_context->channels;
    #else
    const int num_channels = audio_track->codec_context->ch_layout.nb_channels;
    #endif

    AVFilterContext *src_filter_ctx[GSR_MAX_AUDIO_SOURCES_PER_TRACK];
    if(use_amix) {
        if(merged_audio_inputs->num_items > GSR_MAX_AUDIO_SOURCES_PER_TRACK) {
            gsr_log(GSR_LOG_LEVEL_ERROR, "too many audio sources for one audio track, the maximum is %d", GSR_MAX_AUDIO_SOURCES_PER_TRACK);
            return GSR_ERROR_GENERIC;
        }

        if(gsr_audio_init_filter_graph(audio_track->codec_context, &audio_track->graph, &audio_track->sink, src_filter_ctx, merged_audio_inputs->num_items) < 0) {
            gsr_log(GSR_LOG_LEVEL_ERROR, "failed to create audio filter");
            return GSR_ERROR_GENERIC;
        }
    }

    const double audio_fps = (double)audio_track->codec_context->sample_rate / (double)audio_track->codec_context->frame_size;
    const double timeout_sec = 1000.0 / audio_fps / 1000.0;

    const double audio_startup_time_seconds = self->force_no_audio_offset ? 0 : audio_codec_get_desired_delay(self->settings.audio_codec, self->settings.fps);
    const double num_audio_frames_shift = audio_startup_time_seconds / timeout_sec;
    audio_track->pts = -audio_track->codec_context->frame_size * num_audio_frames_shift;

    if(gsr_audio_inputs_has_app_audio(merged_audio_inputs)) {
        assert(!use_amix);
#ifdef GSR_APP_AUDIO
        return gsr_audio_track_init_application_input(audio_track, merged_audio_inputs, audio_track->codec_context, num_channels, num_audio_frames_shift, self->pipewire_audio, self->settings.mic_volume_percent, self->settings.system_volume_percent, self->settings.app_volume_percent, self->settings.audio_limiter_enabled, self->settings.mic_noise_suppression);
#else
        return GSR_ERROR_UNSUPPORTED;
#endif
    }

    return gsr_audio_track_init_device_inputs(audio_track, merged_audio_inputs, audio_track->codec_context, num_channels, num_audio_frames_shift, src_filter_ctx, use_amix, self->settings.mic_volume_percent, self->settings.system_volume_percent, self->settings.app_volume_percent, self->settings.audio_limiter_enabled, self->settings.mic_noise_suppression);
}

static int recorder_setup_audio(gsr_recorder *self) {
    if(gsr_audio_capture_init(&self->audio_capture, &self->encoder, self->recording_clock, &self->running) != GSR_ERROR_OK)
        return GSR_ERROR_GENERIC;

    int audio_stream_index = self->audio_only ? 0 : GSR_VIDEO_STREAM_INDEX + 1;
    for(size_t i = 0; i < self->audio_input_tracks->num_items; ++i) {
        gsr_audio_track audio_track;
        const int audio_track_result = recorder_setup_audio_track(self, &self->audio_input_tracks->items[i], audio_stream_index, &audio_track);
        if(audio_track_result != GSR_ERROR_OK) {
            gsr_audio_track_deinit(&audio_track);
            return audio_track_result;
        }

        if(!gsr_audio_capture_add_track(&self->audio_capture, &audio_track)) {
            gsr_audio_track_deinit(&audio_track);
            return GSR_ERROR_GENERIC;
        }

        ++audio_stream_index;

        if(audio_track.codec_context->frame_size > self->audio_max_frame_size)
            self->audio_max_frame_size = audio_track.codec_context->frame_size;
    }

    return GSR_ERROR_OK;
}

static int recorder_open_output(gsr_recorder *self) {
    if(!self->settings.is_replaying && !(self->av_format_context->oformat->flags & AVFMT_NOFILE)) {
        const int ret = avio_open(&self->av_format_context->pb, self->settings.filename, AVIO_FLAG_WRITE);
        if(ret < 0) {
            gsr_log(GSR_LOG_LEVEL_ERROR, "Could not open '%s': %s", self->settings.filename, gsr_av_error_to_string(ret));
            return GSR_ERROR_GENERIC;
        }
    }

    if(!self->settings.is_replaying) {
        add_video_encoding_metadata(self->av_format_context, self->video_codec_context, &self->settings);
        if(!av_write_header(self->av_format_context, &self->settings))
            return GSR_ERROR_GENERIC;
    }

    return GSR_ERROR_OK;
}

gsr_recorder* gsr_recorder_create(const gsr_recorder_params *params, const gsr_recorder_callbacks *callbacks, int *error) {
    *error = GSR_ERROR_GENERIC;

    gsr_recorder *self = calloc(1, sizeof(gsr_recorder));
    if(!self) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "gsr_recorder_create: failed to allocate recorder");
        return NULL;
    }

    self->settings = *params->settings;
    if(callbacks)
        self->callbacks = *callbacks;
    self->windowing = params->windowing;
    self->egl = &params->windowing->egl;
    self->window = params->windowing->window;
    self->capture_deps = params->capture_deps;
    self->capture_sources = params->capture_sources;
    self->audio_input_tracks = params->audio_input_tracks;
    self->audio_only = params->capture_sources->num_items == 0;
    atomic_init(&self->running, 1);
    atomic_init(&self->toggle_pause, 0);
    atomic_init(&self->set_paused_request, GSR_SET_PAUSED_REQUEST_NONE);
    atomic_init(&self->replay_recording_request, GSR_REPLAY_RECORDING_REQUEST_NONE);
    atomic_init(&self->replay_recording_state, 0);
    atomic_init(&self->save_replay_seconds, 0);
    atomic_init(&self->save_replay_restart_replay, GSR_RESTART_REPLAY_USE_OPTION);
    self->audio_max_frame_size = 1024;
    int error_code = GSR_ERROR_GENERIC;
    self->hdr = video_codec_is_hdr(params->settings->video_codec);
    self->plugin_filepaths = params->plugin_filepaths;
    self->num_plugin_filepaths = params->num_plugin_filepaths;
#ifdef GSR_APP_AUDIO
    self->pipewire_audio = params->pipewire_audio;
#endif

    const struct {
        int (*setup)(gsr_recorder *self);
    } setup_phases[] = {
        { recorder_setup_container },
        { recorder_setup_video_sources },
        { recorder_setup_encoder },
        { recorder_setup_video_encoder },
        { recorder_setup_audio },
        { recorder_open_output },
    };

    for(size_t i = 0; i < sizeof(setup_phases)/sizeof(setup_phases[0]); ++i) {
        error_code = setup_phases[i].setup(self);
        if(error_code != GSR_ERROR_OK)
            goto fail;
    }

    *error = GSR_ERROR_OK;
    return self;

    fail:
    *error = error_code;
    gsr_recorder_destroy(self, false);
    return NULL;
}

static void recorder_process_events(gsr_recorder *self) {
    while(gsr_window_process_event(self->window)) {
        for(size_t video_source_index = 0; video_source_index < self->video_sources->num_items; ++video_source_index) {
            gsr_video_source *video_source = &self->video_sources->items[video_source_index];
            gsr_capture_on_event(video_source->capture, self->egl);
        }
    }
}

static bool recorder_tick_video_sources(gsr_recorder *self) {
    self->should_stop_error = false;
    bool damaged = false;

    for(size_t video_source_index = 0; video_source_index < self->video_sources->num_items; ++video_source_index) {
        gsr_video_source *video_source = &self->video_sources->items[video_source_index];
        gsr_capture_tick(video_source->capture);

        if(gsr_capture_should_stop(video_source->capture, &self->should_stop_error)) {
            atomic_store(&self->running, 0);
            break;
        }

        if(video_source->capture->is_damaged)
            damaged |= video_source->capture->is_damaged(video_source->capture);
        else
            damaged = true;
    }

    damaged |= gsr_plugins_is_damaged(&self->plugins);

    // TODO: Readd wayland sync warning when removing this
    /* VFR keeps its historical every-tick behavior. CFR now trusts the
       backend's damage/frame-id signal: when WGC has not delivered a new
       frame we duplicate the previous one instead of re-scaling it. */
    if(self->settings.framerate_mode == GSR_FRAMERATE_MODE_VARIABLE)
        damaged = true;

    if(damaged)
        ++self->damage_fps_counter;

    return damaged;
}

static void recorder_update_fps_counters(gsr_recorder *self) {
    ++self->fps_counter;
    const double time_now = clock_get_monotonic_seconds();
    //const double frame_timer_elapsed = time_now - frame_timer_start;
    const double elapsed = time_now - self->fps_start_time;
    if (elapsed >= 1.0) {
        self->fps_start_time = time_now;

        gsr_perf_metrics_report report;
        if(gsr_perf_metrics_collect(&self->perf_metrics, time_now, 1.0, &report) && self->settings.verbose) {
            gsr_log(GSR_LOG_LEVEL_INFO,
                    "update fps: %d, damage fps: %d, captured: %.1f/s, encoded/send: %.1f/s, dup: %.1f/s, eq_drop: %llu, max_catchup: %llu, skips: %llu, eq: %llu, writer_drops: %.1f/s, wq: %llu, capture: %.2f ms, scaler: %.2f ms, encode: %.2f ms, mux: %.2f ms",
                    self->fps_counter, self->damage_fps_counter,
                    report.capture_fps, report.encode_fps, report.duplicate_fps,
                    (unsigned long long)report.encoder_queue_dropped,
                    (unsigned long long)report.max_catchup,
                    (unsigned long long)report.timeline_skips,
                    (unsigned long long)report.encoder_queue_depth,
                    report.drop_fps,
                    (unsigned long long)report.max_queue_depth,
                    report.capture_ms, report.scaler_ms, report.encode_ms, report.mux_ms);
        }

        self->fps_counter = 0;
        self->damage_fps_counter = 0;
    }
}

static bool frame_side_data_equals(const AVFrame *frame, enum AVFrameSideDataType type, const void *data, size_t size) {
    const AVFrameSideData *side_data = av_frame_get_side_data(frame, type);
    return side_data && side_data->size >= size && memcmp(side_data->data, data, size) == 0;
}

static void recorder_update_frame_hdr_metadata(gsr_recorder *self) {
    AVMasteringDisplayMetadata mastering_display_metadata;
    AVContentLightMetadata light_metadata;
    memset(&mastering_display_metadata, 0, sizeof(mastering_display_metadata));
    memset(&light_metadata, 0, sizeof(light_metadata));

    bool found = false;
    for(size_t video_source_index = 0; video_source_index < self->video_sources->num_items && !found; ++video_source_index) {
        found = gsr_capture_get_frame_hdr_metadata(self->video_sources->items[video_source_index].capture, &mastering_display_metadata, &light_metadata);
    }

    if(!found)
        return;

    if(frame_side_data_equals(self->video_frame, AV_FRAME_DATA_MASTERING_DISPLAY_METADATA, &mastering_display_metadata, sizeof(mastering_display_metadata)) &&
        frame_side_data_equals(self->video_frame, AV_FRAME_DATA_CONTENT_LIGHT_LEVEL, &light_metadata, sizeof(light_metadata)))
    {
        return;
    }

    av_frame_remove_side_data(self->video_frame, AV_FRAME_DATA_MASTERING_DISPLAY_METADATA);
    av_frame_remove_side_data(self->video_frame, AV_FRAME_DATA_CONTENT_LIGHT_LEVEL);

    AVMasteringDisplayMetadata *frame_mastering_display_metadata = av_mastering_display_metadata_create_side_data(self->video_frame);
    if(frame_mastering_display_metadata)
        *frame_mastering_display_metadata = mastering_display_metadata;

    AVContentLightMetadata *frame_light_metadata = av_content_light_metadata_create_side_data(self->video_frame);
    if(frame_light_metadata)
        *frame_light_metadata = light_metadata;

    /* Some encoders (such as vaapi) only write the hdr metadata of the frame on keyframes */
    self->force_iframe_frame = true;
}

/* Sends one frame (and drains its packets). EAGAIN is retried instead of
   dropping the frame, so an encoder hiccup cannot create a CFR PTS hole. */
static void recorder_dispatch_frame(gsr_recorder *self, AVFrame *frame, int64_t pts, bool force_iframe) {
    if(!self->video_codec_context || !frame)
        return;

    const double encode_start = platform_clock_get_monotonic_seconds();
    frame->pts = pts;
    frame->pict_type = force_iframe ? AV_PICTURE_TYPE_I : AV_PICTURE_TYPE_NONE;

    int retries = 0;
    for(;;) {
        const int ret = avcodec_send_frame(self->video_codec_context, frame);
        if(ret == 0) {
            gsr_encoder_receive_packets(&self->encoder, self->video_codec_context, pts, GSR_VIDEO_STREAM_INDEX);
            break;
        }

        if(ret == AVERROR(EAGAIN)) {
            /* Encoder input is full. Drain output packets and retry on the
               next tick instead of dropping the frame. */
            gsr_encoder_receive_packets(&self->encoder, self->video_codec_context, pts, GSR_VIDEO_STREAM_INDEX);
            if(++retries > 10000) {
                gsr_log(GSR_LOG_LEVEL_ERROR, "encoder stayed in EAGAIN for too long; dropping frame at pts %" PRId64, pts);
                break;
            }
            platform_sleep_seconds(0.001);
            continue;
        }

        gsr_log(GSR_LOG_LEVEL_ERROR, "avcodec_send_frame failed, error: %s", gsr_av_error_to_string(ret));
        break;
    }

    frame->pict_type = AV_PICTURE_TYPE_NONE;
    const double encode_end = platform_clock_get_monotonic_seconds();
    gsr_perf_metrics_add_encode(&self->perf_metrics, (uint64_t)((encode_end - encode_start) * 1e9));
}

/* Writer-queue metrics are polled on the encoder thread, never on capture. */
static void recorder_poll_writer_metrics(gsr_recorder *self) {
    if(!self->encoder_initialized)
        return;

    gsr_perf_metrics_set_queue_depth(&self->perf_metrics, gsr_encoder_get_queue_depth(&self->encoder));
    const uint64_t dropped = gsr_encoder_get_dropped_packets(&self->encoder);
    if(dropped > self->perf_last_dropped) {
        gsr_perf_metrics_add_dropped_packets(&self->perf_metrics, dropped - self->perf_last_dropped);
        self->perf_last_dropped = dropped;
    }
    const uint64_t mux_ns = gsr_encoder_get_mux_time_ns(&self->encoder);
    if(mux_ns > self->perf_last_mux_ns) {
        gsr_perf_metrics_add_mux(&self->perf_metrics, mux_ns - self->perf_last_mux_ns);
        self->perf_last_mux_ns = mux_ns;
    }
}

/* Dedicated encoder thread. Pops the bounded capture ring, emits every CFR
   duplicate, talks to NVENC/muxer/replay and fills any PTS gap left by a
   dropped queue entry with copies of the last frame. */
static void* recorder_encoder_thread_main(void *userdata) {
    gsr_recorder *self = (gsr_recorder*)userdata;
    platform_mmcss_token mmcss;
    const bool mmcss_registered = platform_thread_begin_mmcss("Video", &mmcss);
    const bool cfr = self->settings.framerate_mode == GSR_FRAMERATE_MODE_CONSTANT;

    for(;;) {
        gsr_queued_frame item;
        if(!gsr_frame_queue_pop(self->frame_queue, &item, 100)) {
            if(atomic_load_explicit(&self->encoder_thread_stop, memory_order_relaxed) &&
               gsr_frame_queue_depth(self->frame_queue) == 0)
                break;
            continue;
        }

        const int64_t count = cfr ? (item.duplicates > 0 ? item.duplicates + 1 : 1) : 1;

        if(cfr) {
            const int64_t gap_start = self->cfr_timeline.next_pts;
            const int64_t gap = gsr_cfr_timeline_plan(&self->cfr_timeline, item.pts, count);
            if(gap > 0) {
                AVFrame *dup = self->encoder_last_frame ? self->encoder_last_frame : item.frame;
                for(int64_t i = 0; i < gap; ++i) {
                    recorder_dispatch_frame(self, dup, gap_start + i, false);
                    gsr_perf_metrics_add_duplicate_frames(&self->perf_metrics, 1);
                }
            }
        }

        for(int64_t i = 0; i < count; ++i)
            recorder_dispatch_frame(self, item.frame, item.pts + i, item.force_iframe && i == 0);

        if(cfr) {
            /* A tick with no new damaged frame repeats the previous content, so
               its first frame is a duplicate too. Catch-up slots are always
               duplicates. */
            const int64_t duplicates = gsr_cfr_emitted_duplicates(count, item.repeated_content);
            if(duplicates > 0)
                gsr_perf_metrics_add_duplicate_frames(&self->perf_metrics, (uint64_t)duplicates);
        }

        if(cfr && self->encoder_last_frame) {
            av_frame_unref(self->encoder_last_frame);
            if(av_frame_ref(self->encoder_last_frame, item.frame) < 0)
                gsr_log(GSR_LOG_LEVEL_WARNING, "encoder thread: failed to keep duplicate reference");
        }

        gsr_frame_queue_release(self->frame_queue, &item);
        recorder_poll_writer_metrics(self);
    }

    if(mmcss_registered)
        platform_thread_end_mmcss(&mmcss);
    return NULL;
}

static void recorder_capture_and_encode_frame(gsr_recorder *self, bool damaged) {
    const double this_video_frame_time = gsr_recording_clock_get_time(self->recording_clock);
    const int64_t expected_frames = floor((this_video_frame_time - self->record_start_time) / self->target_fps);
    const int64_t num_missed_frames = expected_frames - self->video_pts_counter;

    if(self->paused || num_missed_frames < 1)
        return;

    const bool cfr = self->settings.framerate_mode == GSR_FRAMERATE_MODE_CONSTANT;
    bool captured = false;
    if(damaged) {
        gsr_video_encoder_prepare_frame(self->video_encoder, self->video_frame, &self->color_conversion);

        gsr_plugins_clear_damage(&self->plugins);
        gsr_capture_deps_cleanup_kms_fds(self->capture_deps);

        gsr_capture_deps_update_kms(self->capture_deps);

        const double capture_start = platform_clock_get_monotonic_seconds();
        bool capture_has_synchronous_task = false;
        for(size_t video_source_index = 0; video_source_index < self->video_sources->num_items; ++video_source_index) {
            gsr_video_source *video_source = &self->video_sources->items[video_source_index];
            if(video_source->capture->clear_damage)
                video_source->capture->clear_damage(video_source->capture);

            if(video_source->capture->capture_has_synchronous_task) {
                capture_has_synchronous_task = video_source->capture->capture_has_synchronous_task(video_source->capture);
                if(capture_has_synchronous_task) {
                    self->paused = true;
                    gsr_recording_clock_set_paused(self->recording_clock, true);
                }
            }
        }

        for(size_t video_source_index = 0; video_source_index < self->video_sources->num_items; ++video_source_index) {
            gsr_video_source *video_source = &self->video_sources->items[video_source_index];
            if(video_source->capture->pre_capture)
                video_source->capture->pre_capture(video_source->capture, &video_source->metadata, self->output_color_conversion);
        }

#ifndef _WIN32
        if(self->output_color_conversion->schedule_clear) {
            self->output_color_conversion->schedule_clear = false;
            gsr_color_conversion_clear(self->output_color_conversion);
        }
#endif

        for(size_t video_source_index = 0; video_source_index < self->video_sources->num_items; ++video_source_index) {
            gsr_video_source *video_source = &self->video_sources->items[video_source_index];
            gsr_capture_capture(video_source->capture, &video_source->metadata, self->output_color_conversion);
        }

        gsr_capture_deps_cleanup_kms_fds(self->capture_deps);
        const double capture_end = platform_clock_get_monotonic_seconds();
        gsr_perf_metrics_add_capture(&self->perf_metrics,
            (uint64_t)((capture_end - capture_start) * 1e9));
#ifdef _WIN32
        /* The Windows capture backend times the GPU scaler separately. */
        for(size_t video_source_index = 0; video_source_index < self->video_sources->num_items; ++video_source_index) {
            souris_win_capture_stats capture_stats;
            if(souris_win_capture_get_stats(self->video_sources->items[video_source_index].capture, &capture_stats))
                gsr_perf_metrics_add_scaler(&self->perf_metrics, capture_stats.scaler_time_ns);
        }
#endif

#ifndef _WIN32
        if(self->plugins.num_plugins > 0) {
            gsr_plugins_draw(&self->plugins);
            gsr_color_conversion_draw(&self->color_conversion, self->plugins.texture,
            (vec2i){0, 0}, self->video_size,
            (vec2i){0, 0}, self->video_size,
            self->video_size, GSR_ROT_0, GSR_FLIP_NONE, GSR_SOURCE_COLOR_RGB, false);
        }
#endif

        if(capture_has_synchronous_task) {
            self->paused = false;
            gsr_recording_clock_set_paused(self->recording_clock, false);
        }

#ifndef _WIN32
        gsr_egl_swap_buffers(self->egl);
#endif
        gsr_video_encoder_copy_textures_to_frame(self->video_encoder, self->video_frame, &self->color_conversion);
#ifdef _WIN32
        /* The frame has been copied into the recorder's own ring. Drop the
           capture handoff reference so WGC pool textures are released in the
           same tick instead of waiting for the next submit. */
        gsr_video_encoder_d3d11_submit_texture(NULL, NULL, NULL);
#endif

        for(size_t video_source_index = 0; video_source_index < self->video_sources->num_items; ++video_source_index) {
            gsr_video_source *video_source = &self->video_sources->items[video_source_index];
            if(self->hdr && !self->hdr_metadata_set && !self->settings.is_replaying && add_hdr_metadata_to_video_stream(video_source->capture, self->video_stream))
                self->hdr_metadata_set = true;
        }

        if(self->hdr)
            recorder_update_frame_hdr_metadata(self);

        captured = true;
    }

    if(captured)
        self->has_captured_frame = true;

    if(!cfr) {
        /* VFR/content: no duplicated frames. */
        if(!captured)
            return;

        const int64_t pts = (int64_t)((this_video_frame_time - self->record_start_time) * (double)AV_TIME_BASE);
        const bool same_pts = pts == self->video_prev_pts;
        self->video_prev_pts = pts;
        self->video_pts_counter += num_missed_frames;
        if(same_pts)
            return;

        if(self->use_async_pipeline) {
            gsr_frame_queue_push(self->frame_queue, self->video_frame, pts, 0,
                                 self->force_iframe_frame, false, true);
            gsr_perf_metrics_set_encoder_queue_depth(&self->perf_metrics, gsr_frame_queue_depth(self->frame_queue));
        } else {
            recorder_dispatch_frame(self, self->video_frame, pts, self->force_iframe_frame);
            recorder_poll_writer_metrics(self);
        }
        self->force_iframe_frame = false;
        return;
    }

    if(!self->has_captured_frame)
        return;

    /* CFR: encode every missed slot as a duplicate. Never skip PTS slots. */
    const int64_t frames_to_encode = num_missed_frames;
    if(frames_to_encode > self->settings.fps * (int64_t)GSR_RECORDER_CATCHUP_LOG_SECONDS &&
       this_video_frame_time - self->last_catchup_log_time >= GSR_RECORDER_CATCHUP_LOG_SECONDS) {
        self->last_catchup_log_time = this_video_frame_time;
        gsr_log(GSR_LOG_LEVEL_WARNING,
                "CFR catch-up: encoding %" PRId64 " frame slots as duplicates to keep the timeline continuous",
                frames_to_encode);
    }

    const int64_t pts = self->video_pts_counter;
    /* A tick without new damaged content repeats the previous frame. That is a
       duplicate even when it is the only frame in the entry. */
    const bool repeated_content = !captured;
    if(self->use_async_pipeline) {
        /* Push never waits for NVENC, replay or disk. Overflow drops the
           oldest entry; the encoder thread fills the gap with duplicates. */
        gsr_frame_queue_push(self->frame_queue, self->video_frame, pts, frames_to_encode - 1,
                             self->force_iframe_frame, repeated_content, true);
        gsr_perf_metrics_set_encoder_queue_depth(&self->perf_metrics, gsr_frame_queue_depth(self->frame_queue));
        const uint64_t queue_dropped = gsr_frame_queue_dropped(self->frame_queue);
        if(queue_dropped > self->perf_last_encoder_dropped) {
            gsr_perf_metrics_add_encoder_dropped(&self->perf_metrics, queue_dropped - self->perf_last_encoder_dropped);
            self->perf_last_encoder_dropped = queue_dropped;
        }
    } else {
        for(int64_t i = 0; i < frames_to_encode; ++i)
            recorder_dispatch_frame(self, self->video_frame, pts + i, self->force_iframe_frame && i == 0);
        const int64_t duplicates = gsr_cfr_emitted_duplicates(frames_to_encode, repeated_content);
        if(duplicates > 0)
            gsr_perf_metrics_add_duplicate_frames(&self->perf_metrics, (uint64_t)duplicates);
        recorder_poll_writer_metrics(self);
    }

    self->force_iframe_frame = false;
    self->video_pts_counter += frames_to_encode;
    gsr_perf_metrics_set_max_catchup(&self->perf_metrics, (uint64_t)frames_to_encode);
}

static void recorder_apply_pause_toggle(gsr_recorder *self) {
    const bool toggle_pause = atomic_exchange(&self->toggle_pause, 0) == 1;
    const int set_paused_request = atomic_exchange(&self->set_paused_request, GSR_SET_PAUSED_REQUEST_NONE);
    if(self->settings.is_replaying)
        return;

    bool new_paused = self->paused;
    if(toggle_pause)
        new_paused = !new_paused;
    if(set_paused_request != GSR_SET_PAUSED_REQUEST_NONE)
        new_paused = set_paused_request == GSR_SET_PAUSED_REQUEST_PAUSE;

    if(new_paused != self->paused) {
        self->paused = new_paused;
        gsr_recording_clock_set_paused(self->recording_clock, self->paused);
        gsr_log(GSR_LOG_LEVEL_INFO, self->paused ? "Paused" : "Unpaused");
    }
}

static void recorder_apply_replay_recording_toggle(gsr_recorder *self) {
    const int request = atomic_exchange(&self->replay_recording_request, GSR_REPLAY_RECORDING_REQUEST_NONE);
    if(request == GSR_REPLAY_RECORDING_REQUEST_NONE)
        return;

    if(!self->settings.replay_recording_directory) {
        if(request != GSR_REPLAY_RECORDING_REQUEST_STOP && self->callbacks.recording_started)
            self->callbacks.recording_started(NULL, self->callbacks.userdata);
        return;
    }

    bool new_replay_recording_state = !self->replay_recording;
    if(request == GSR_REPLAY_RECORDING_REQUEST_START)
        new_replay_recording_state = true;
    else if(request == GSR_REPLAY_RECORDING_REQUEST_STOP)
        new_replay_recording_state = false;

    if(new_replay_recording_state == self->replay_recording)
        return;

    if(new_replay_recording_state) {
        gsr_audio_capture_lock_filter(&self->audio_capture);
        self->num_replay_recording_items = 0;
        const bool filepath_created = gsr_create_new_recording_filepath_from_timestamp(self->replay_recording_filepath, sizeof(self->replay_recording_filepath), self->settings.replay_recording_directory, "Video", self->file_extension, self->settings.date_folders);
        if(filepath_created && gsr_recording_output_start(&self->replay_recording_output, self->replay_recording_filepath, &self->settings, self->video_codec_context, &self->audio_capture, self->hdr, self->video_sources)) {
            const size_t video_recording_destination_id = gsr_encoder_add_recording_destination(&self->encoder, self->video_codec_context, self->replay_recording_output.av_format_context, self->replay_recording_output.video_stream, GSR_RECORDING_FIRST_PTS_NEXT_KEYFRAME);
            if(self->settings.write_first_frame_ts && video_recording_destination_id != (size_t)-1) {
                char ts_filepath[PATH_MAX + 4];
                snprintf(ts_filepath, sizeof(ts_filepath), "%s.ts", self->replay_recording_filepath);
                gsr_encoder_set_recording_destination_first_frame_ts_filepath(&self->encoder, video_recording_destination_id, ts_filepath);
            }

            if(video_recording_destination_id != (size_t)-1 && self->num_replay_recording_items < GSR_MAX_RECORDING_DESTINATIONS) {
                self->replay_recording_items[self->num_replay_recording_items] = video_recording_destination_id;
                ++self->num_replay_recording_items;
            }

            for(size_t i = 0; i < self->replay_recording_output.num_audio_streams; ++i) {
                const gsr_recording_audio_stream *audio_stream = &self->replay_recording_output.audio_streams[i];
                const size_t audio_recording_destination_id = gsr_encoder_add_recording_destination(&self->encoder, audio_stream->audio_track->codec_context, self->replay_recording_output.av_format_context, audio_stream->stream, GSR_RECORDING_FIRST_PTS_NEXT_KEYFRAME);
                if(audio_recording_destination_id != (size_t)-1 && self->num_replay_recording_items < GSR_MAX_RECORDING_DESTINATIONS) {
                    self->replay_recording_items[self->num_replay_recording_items] = audio_recording_destination_id;
                    ++self->num_replay_recording_items;
                }
            }

            self->replay_recording = true;
            atomic_store(&self->replay_recording_state, 1);
            self->force_iframe_frame = true;
            gsr_log(GSR_LOG_LEVEL_INFO, "Started recording");
            if(self->callbacks.recording_started)
                self->callbacks.recording_started(self->replay_recording_filepath, self->callbacks.userdata);
        } else {
            if(self->callbacks.recording_started)
                self->callbacks.recording_started(NULL, self->callbacks.userdata);
        }
        gsr_audio_capture_unlock_filter(&self->audio_capture);
    } else if(self->replay_recording_output.av_format_context) {
        for(size_t i = 0; i < self->num_replay_recording_items; ++i) {
            gsr_encoder_remove_recording_destination(&self->encoder, self->replay_recording_items[i]);
        }
        self->num_replay_recording_items = 0;

        if(gsr_recording_output_stop(&self->replay_recording_output)) {
            gsr_log(GSR_LOG_LEVEL_INFO, "Stopped recording");
            if(self->callbacks.recording_stopped)
                self->callbacks.recording_stopped(self->replay_recording_filepath, self->callbacks.userdata);
        } else {
            if(self->callbacks.recording_stopped)
                self->callbacks.recording_stopped(NULL, self->callbacks.userdata);
        }

        self->replay_recording = false;
        atomic_store(&self->replay_recording_state, 0);
        self->replay_recording_filepath[0] = '\0';
    }
}

static void recorder_poll_replay_save(gsr_recorder *self) {
    bool replay_save_result = false;
    const char *replay_save_output_filepath = NULL;
    if(gsr_replay_save_poll(&self->replay_save, &replay_save_result, &replay_save_output_filepath)) {
        if(self->callbacks.replay_saved)
            self->callbacks.replay_saved(replay_save_output_filepath[0] == '\0' || !replay_save_result ? NULL : replay_save_output_filepath, self->callbacks.userdata);
    }

    if(atomic_load(&self->save_replay_seconds) != 0 && !gsr_replay_save_is_running(&self->replay_save) && self->settings.is_replaying) {
        int current_save_replay_seconds = atomic_load(&self->save_replay_seconds);
        if(current_save_replay_seconds > 0)
            current_save_replay_seconds += self->settings.keyint;

        atomic_store(&self->save_replay_seconds, 0);
        const int restart_replay_request = atomic_exchange(&self->save_replay_restart_replay, GSR_RESTART_REPLAY_USE_OPTION);
        const bool restart_replay = restart_replay_request == GSR_RESTART_REPLAY_USE_OPTION ? self->settings.restart_replay_on_save : restart_replay_request == GSR_RESTART_REPLAY_ENABLE;
        const bool replay_start_result = gsr_replay_save_start(&self->replay_save, self->video_codec_context, GSR_VIDEO_STREAM_INDEX, &self->audio_capture, &self->encoder, &self->settings, self->file_extension, self->hdr, self->video_sources, current_save_replay_seconds);
        if(!replay_start_result && self->callbacks.replay_saved)
            self->callbacks.replay_saved(NULL, self->callbacks.userdata);

        if(restart_replay && current_save_replay_seconds == GSR_SAVE_REPLAY_SECONDS_FULL) {
            platform_mutex_lock(&self->encoder.replay_mutex);
            gsr_replay_buffer_clear(self->encoder.replay_buffer);
            platform_mutex_unlock(&self->encoder.replay_mutex);
        }
    }
}

static void recorder_tick_video(gsr_recorder *self) {
    if(self->audio_only)
        return;

    recorder_process_events(self);
    const bool damaged = recorder_tick_video_sources(self);
    recorder_update_fps_counters(self);
    recorder_capture_and_encode_frame(self, damaged);
}

static void recorder_sleep_until_next_frame(gsr_recorder *self) {
    if(self->audio_only) {
        platform_sleep_seconds(0.020);
        return;
    }

    const double now = gsr_recording_clock_get_time(self->recording_clock);
    const gsr_frame_pacing_result pacing = gsr_frame_pacing_compute(
        now, self->record_start_time, 1.0 / self->target_fps, self->video_pts_counter,
        self->paused, self->settings.framerate_mode == GSR_FRAMERATE_MODE_CONTENT);

    if(pacing.delay_seconds > 0.0)
        platform_sleep_seconds(pacing.delay_seconds);
}

int gsr_recorder_run(gsr_recorder *self) {
    self->fps_start_time = clock_get_monotonic_seconds();
    //double frame_timer_start = self->fps_start_time;
    self->fps_counter = 0;
    self->damage_fps_counter = 0;
    gsr_perf_metrics_init(&self->perf_metrics, self->fps_start_time);
    self->perf_last_dropped = 0;
    self->perf_last_mux_ns = 0;

    self->paused = false;
    self->replay_recording = false;

    memset(&self->replay_recording_output, 0, sizeof(self->replay_recording_output));

    gsr_replay_save_init(&self->replay_save);

    self->force_iframe_frame = false;

    gsr_recording_clock_start(self->recording_clock);
    self->record_start_time = gsr_recording_clock_get_start_time(self->recording_clock);
    platform_process_boost_capture_priority();

    if(gsr_audio_capture_start(&self->audio_capture, self->audio_max_frame_size, self->uses_amix) != GSR_ERROR_OK) {
        /* The audio threads that did start have to stop before they can be joined */
        atomic_store(&self->running, 0);
        return GSR_ERROR_GENERIC;
    }

    // Set update_fps to 24 to test if duplicate/delayed frames cause video/audio desync or too fast/slow video.
    //const double update_fps = fps + 190;
    self->should_stop_error = false;

    self->video_pts_counter = 0;
    self->video_prev_pts = 0;
    self->has_captured_frame = false;
    self->last_catchup_log_time = 0.0;
    self->perf_last_encoder_dropped = 0;
    gsr_cfr_timeline_init(&self->cfr_timeline);

    self->frame_queue = NULL;
    self->encoder_last_frame = NULL;
    self->encoder_thread_created = false;
    self->use_async_pipeline = false;
    atomic_init(&self->encoder_thread_stop, 0);
#ifdef _WIN32
    /* The Windows D3D11 path has a GPU->GPU copy into a recorder-owned
       AVFrame, so it can queue references safely. Linux keeps the existing
       synchronous zero-copy path. */
    if(!self->audio_only) {
        self->frame_queue = gsr_frame_queue_create(GSR_RECORDER_FRAME_QUEUE_CAPACITY);
        self->encoder_last_frame = av_frame_alloc();
        if(self->frame_queue && self->encoder_last_frame &&
           platform_thread_create(&self->encoder_thread, recorder_encoder_thread_main, self)) {
            self->encoder_thread_created = true;
            self->use_async_pipeline = true;
            gsr_log(GSR_LOG_LEVEL_INFO, "recording pipeline: capture->encoder queue (depth %d) enabled",
                    GSR_RECORDER_FRAME_QUEUE_CAPACITY);
        } else {
            gsr_log(GSR_LOG_LEVEL_WARNING, "recording pipeline: failed to start encoder thread, encoding on capture thread");
        }
    }
#endif

    self->hdr_metadata_set = false;
    self->hdr = video_codec_is_hdr(self->settings.video_codec);

    if(self->settings.framerate_mode == GSR_FRAMERATE_MODE_CONTENT && gsr_capture_sources_has_monitor_or_region(self->capture_sources)) {
        gsr_log(GSR_LOG_LEVEL_WARNING, "\"-fm content\" has no effect on Wayland when recording a monitor. Capture with desktop portal instead (-w portal)");
    }

    while(atomic_load(&self->running)) {
        recorder_tick_video(self);
        recorder_apply_pause_toggle(self);
        recorder_apply_replay_recording_toggle(self);
        recorder_poll_replay_save(self);
        recorder_sleep_until_next_frame(self);
    }

    gsr_recorder_stop_recording(self);
    return self->should_stop_error ? GSR_ERROR_CAPTURE_FAILED : GSR_ERROR_OK;
}

static void gsr_recorder_flush_video(gsr_recorder *self) {
    if(!self->video_codec_context || !self->video_frame)
        return;

    if(avcodec_send_frame(self->video_codec_context, NULL) >= 0)
        gsr_encoder_receive_packets(&self->encoder, self->video_codec_context, self->video_frame->pts, GSR_VIDEO_STREAM_INDEX);
    /* Drain muxer writes before the caller closes headers/trailers. */
    gsr_encoder_flush(&self->encoder);
}

static void gsr_recorder_stop_recording(gsr_recorder *self) {
    atomic_store(&self->running, 0);

    /* Stop accepting new frames, drain the capture ring on the encoder
       thread, then flush avcodec from this thread. Doing this before the
       replay save join keeps the saved buffer consistent. */
    if(self->encoder_thread_created) {
        atomic_store(&self->encoder_thread_stop, 1);
        gsr_frame_queue_shutdown(self->frame_queue);
        platform_thread_join(self->encoder_thread, NULL);
        self->encoder_thread_created = false;
    }

    bool final_replay_save_result = false;
    const char *final_replay_save_output_filepath = NULL;
    if(gsr_replay_save_join(&self->replay_save, &final_replay_save_result, &final_replay_save_output_filepath)) {
        if(self->callbacks.replay_saved)
            self->callbacks.replay_saved(final_replay_save_output_filepath[0] == '\0' || !final_replay_save_result ? NULL : final_replay_save_output_filepath, self->callbacks.userdata);
    }

    gsr_plugins_deinit(&self->plugins);

    gsr_recorder_flush_video(self);

    gsr_audio_capture_join_threads(&self->audio_capture);
    gsr_audio_capture_flush(&self->audio_capture);
    /* Audio packets were queued after the video flush; drain them before the
       trailer is written. */
    gsr_encoder_flush(&self->encoder);

    if(self->replay_recording_output.av_format_context) {
        for(size_t i = 0; i < self->num_replay_recording_items; ++i) {
            gsr_encoder_remove_recording_destination(&self->encoder, self->replay_recording_items[i]);
        }
        self->num_replay_recording_items = 0;

        if(gsr_recording_output_stop(&self->replay_recording_output)) {
            gsr_log(GSR_LOG_LEVEL_INFO, "Stopped recording");
            if(self->callbacks.recording_stopped)
                self->callbacks.recording_stopped(self->replay_recording_filepath, self->callbacks.userdata);
        } else {
            if(self->callbacks.recording_stopped)
                self->callbacks.recording_stopped(NULL, self->callbacks.userdata);
        }
    }

    // TODO: Replace this with start_recording_create_steams
    if(!self->settings.is_replaying && gsr_av_format_context_write_trailer(self->av_format_context) != 0) {
        //fprintf(stderr, "Failed to write trailer\n");
    }

    if(!self->settings.is_replaying && self->callbacks.recording_stopped)
        self->callbacks.recording_stopped(self->settings.filename, self->callbacks.userdata);
}

void gsr_recorder_destroy(gsr_recorder *self, bool exiting) {
    if(!self)
        return;

    gsr_audio_capture_deinit(&self->audio_capture);
    gsr_plugins_deinit(&self->plugins);

#ifndef _WIN32
    if(self->color_conversion_initialized)
        gsr_color_conversion_deinit(&self->color_conversion);
#endif

    /* Defensive: run() normally joins this before returning. */
    if(self->encoder_thread_created) {
        atomic_store(&self->encoder_thread_stop, 1);
        gsr_frame_queue_shutdown(self->frame_queue);
        platform_thread_join(self->encoder_thread, NULL);
        self->encoder_thread_created = false;
    }
    if(self->encoder_last_frame)
        av_frame_free(&self->encoder_last_frame);
    if(self->frame_queue) {
        gsr_frame_queue_destroy(self->frame_queue);
        self->frame_queue = NULL;
    }

    if(self->video_frame)
        av_frame_free(&self->video_frame);

    if(self->video_codec_context)
        avcodec_free_context(&self->video_codec_context);

    if(self->video_encoder)
        gsr_video_encoder_destroy(self->video_encoder, NULL);

    if(self->encoder_initialized)
        gsr_encoder_deinit(&self->encoder, exiting);

    gsr_video_sources_deinit(&self->video_sources_data);

    if(self->av_format_context) {
        if(self->av_format_context->pb && !(self->av_format_context->oformat->flags & AVFMT_NOFILE))
            avio_close(self->av_format_context->pb);
        avformat_free_context(self->av_format_context);
    }

    gsr_recording_clock_destroy(self->recording_clock);
    free(self);
}

void gsr_recorder_stop(gsr_recorder *self) {
    atomic_store(&self->running, 0);
}

void gsr_recorder_toggle_pause(gsr_recorder *self) {
    atomic_store(&self->toggle_pause, 1);
}

void gsr_recorder_set_paused(gsr_recorder *self, bool paused) {
    atomic_store(&self->set_paused_request, paused ? GSR_SET_PAUSED_REQUEST_PAUSE : GSR_SET_PAUSED_REQUEST_UNPAUSE);
}

/* SourisGSR: live update of recording-only volumes (0-200, OBS style).
   Safe to call from another thread: device threads read volume_gain
   atomically. Per-input vol= keeps overriding the globals. */
void gsr_recorder_set_volumes(gsr_recorder *self, int mic_volume_percent, int system_volume_percent, int app_volume_percent) {
    if(!self)
        return;
    if(mic_volume_percent < 0)
        mic_volume_percent = 0;
    if(mic_volume_percent > 200)
        mic_volume_percent = 200;
    if(system_volume_percent < 0)
        system_volume_percent = 0;
    if(system_volume_percent > 200)
        system_volume_percent = 200;
    if(app_volume_percent < 0)
        app_volume_percent = 0;
    if(app_volume_percent > 200)
        app_volume_percent = 200;
    self->settings.mic_volume_percent = mic_volume_percent;
    self->settings.system_volume_percent = system_volume_percent;
    self->settings.app_volume_percent = app_volume_percent;
    for(size_t i = 0; i < self->audio_capture.num_tracks; ++i) {
        gsr_audio_track *track = &self->audio_capture.tracks[i];
        for(size_t j = 0; j < track->num_audio_devices; ++j) {
            gsr_audio_device_capture *device = &track->audio_devices[j];
            const gsr_audio_input *audio_input = &device->audio_input;
            const bool is_app = audio_input->type == GSR_AUDIO_INPUT_TYPE_APPLICATION;
            const bool is_mic = souris_device_name_is_mic(audio_input->name);
            atomic_store(&device->volume_gain, souris_resolve_gain(audio_input->has_custom_volume, audio_input->volume,
                                                                   is_app, is_mic,
                                                                   mic_volume_percent, system_volume_percent, app_volume_percent));
        }
    }
}

float gsr_recorder_get_audio_level(const gsr_recorder *self) {
    if(!self)
        return 0.0f;
    return gsr_audio_capture_get_level(&self->audio_capture);
}

void gsr_recorder_get_bus_levels(const gsr_recorder *self, float *mic_l, float *mic_r, float *sys_l, float *sys_r, float *app_l, float *app_r) {
    if(!self) {
        if(mic_l) *mic_l = 0.0f;
        if(mic_r) *mic_r = 0.0f;
        if(sys_l) *sys_l = 0.0f;
        if(sys_r) *sys_r = 0.0f;
        if(app_l) *app_l = 0.0f;
        if(app_r) *app_r = 0.0f;
        return;
    }

    gsr_audio_capture_get_bus_levels((gsr_audio_capture*)&self->audio_capture, mic_l, mic_r, sys_l, sys_r, app_l, app_r);
}

void gsr_recorder_toggle_replay_recording(gsr_recorder *self) {
    atomic_store(&self->replay_recording_request, GSR_REPLAY_RECORDING_REQUEST_TOGGLE);
}

void gsr_recorder_start_replay_recording(gsr_recorder *self) {
    atomic_store(&self->replay_recording_request, GSR_REPLAY_RECORDING_REQUEST_START);
}

void gsr_recorder_stop_replay_recording(gsr_recorder *self) {
    atomic_store(&self->replay_recording_request, GSR_REPLAY_RECORDING_REQUEST_STOP);
}

bool gsr_recorder_is_replay_recording(const gsr_recorder *self) {
    return atomic_load(&self->replay_recording_state) == 1;
}

void gsr_recorder_save_replay(gsr_recorder *self, int seconds, int restart_replay) {
    atomic_store(&self->save_replay_restart_replay, restart_replay);
    atomic_store(&self->save_replay_seconds, seconds);
}
