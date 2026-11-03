#ifndef GSR_RECORDER_SETTINGS_H
#define GSR_RECORDER_SETTINGS_H

#include <stdbool.h>
#include <stdint.h>
#include "../defs.h"
#include "../vec2.h"
#include "../souris_scaler.h"

typedef struct {
    gsr_video_encoder_hardware video_encoder;
    gsr_pixel_format pixel_format;
    gsr_framerate_mode framerate_mode;
    gsr_color_range color_range;
    gsr_tune tune;
    gsr_video_codec video_codec;
    gsr_audio_codec audio_codec;
    gsr_bitrate_mode bitrate_mode;
    gsr_video_quality video_quality;
    gsr_replay_storage replay_storage;

    const char *capture_source;
    const char *container_format;
    const char *filename;
    const char *replay_recording_directory;
    const char *portal_session_token_filepath;
    const char *recording_saved_script;
    const char *ffmpeg_opts;
    const char *ffmpeg_video_opts;
    const char *ffmpeg_audio_opts;
    const char *auth;
    bool audio_codec_specified;
    bool verbose;
    bool gl_debug;
    bool fallback_cpu_encoding;
    bool low_power;
    bool exclude_metadata;
    bool record_cursor;
    bool date_folders;
    bool restore_portal_session;
    bool restart_replay_on_save;
    bool write_first_frame_ts;
    bool is_replaying;
    bool is_livestream;
    bool is_output_piped;
    bool low_latency_recording;
    bool very_old_gpu;
    int64_t video_bitrate;
    int64_t audio_bitrate;
    int64_t fps;
    int64_t replay_buffer_size_secs;
    /* SourisGSR: recording-only volumes 0-100 (OBS style). Default 100.
       mic = default_input/microphones, system = default_output/monitors,
       app = app:/app-inverse:. Never touch the system mixer. */
    int mic_volume_percent;
    int system_volume_percent;
    int app_volume_percent;
    double keyint;
    vec2i output_resolution;
    vec2i region_size;
    vec2i region_position;

    /* SourisGSR scaler & audio DSP */
    bool separate_audio_tracks;
    bool audio_limiter_enabled;
    bool mic_noise_suppression;
    souris_scaler_mode_t scaler_mode;
    float cas_sharpness;
} gsr_recorder_settings;

/* SourisGSR: default just the volume fields to 100% (call after
   memset 0 when building settings by hand outside the CLI). */
static inline void gsr_recorder_settings_init_souris_volumes(gsr_recorder_settings *s) {
    if(s) {
        s->mic_volume_percent = 100;
        s->system_volume_percent = 100;
        s->app_volume_percent = 100;
        s->separate_audio_tracks = false;
        s->audio_limiter_enabled = true;
        s->mic_noise_suppression = false;
        s->scaler_mode = SOURIS_SCALER_AUTO;
        s->cas_sharpness = 0.20f;
    }
}

#endif /* GSR_RECORDER_SETTINGS_H */
