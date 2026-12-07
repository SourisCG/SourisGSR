#ifndef SOURIS_GSR_H
#define SOURIS_GSR_H

/* SourisGSR — stable C ABI for the Rust SDK and embedders.
   Exposes ALL program features (recording, replay, streaming,
   screenshots, overlays, volumes) without leaking C++ or FFmpeg.
   Versioning: sgsr_version(). Never break compat: only add
   sgsr_*_v2 functions. License: GPL-3.0-only (same as core). */

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* SGSR_API: DLL export/import decoration for the sgsr_* C ABI.
   - SGSR_BUILDING_DLL is defined when compiling souris_gsr_shared.
   - SGSR_USE_DLL is defined by embedders that link the shared library.
   Static linking and non-Windows builds use an empty decoration. */
#ifndef SGSR_API
#if defined(_WIN32)
#if defined(SGSR_BUILDING_DLL)
#define SGSR_API __declspec(dllexport)
#elif defined(SGSR_USE_DLL)
#define SGSR_API __declspec(dllimport)
#else
#define SGSR_API
#endif
#else
#define SGSR_API
#endif
#endif

#define SGSR_API_VERSION 3

typedef struct sgsr_recorder sgsr_recorder;

typedef enum {
    SGSR_OK = 0,
    SGSR_ERR_GENERIC = -1,
    SGSR_ERR_INVALID_ARG = -2,
    SGSR_ERR_UNSUPPORTED = -3,
    SGSR_ERR_NO_DEVICE = -4,
    SGSR_ERR_ALREADY_RUNNING = -5,
    SGSR_ERR_NOT_RUNNING = -6,
} sgsr_error;

typedef enum {
    SGSR_SOURCE_MONITOR = 0,
    SGSR_SOURCE_WINDOW = 1,   /* individual window: portal (Wayland) / HWND (WGC on Win) */
    SGSR_SOURCE_PORTAL = 2,   /* compositor picker (Wayland) */
    SGSR_SOURCE_REGION = 3,   /* x,y,w,h in display-server coordinates */
    SGSR_SOURCE_FOCUSED = 4,  /* CLI -w focused (X11; Wayland falls back to portal) */
} sgsr_source_kind;

typedef struct {
    sgsr_source_kind kind;
    char id[256];    /* monitor name / window id (X11) / HWND (Win) / portal token.
                        REGION: ignored, geometry comes from x,y,width,height. */
    char title[256]; /* window/monitor title for pickers */
    int width;
    int height;
    int x;           /* REGION origin (display-server coords). v2+. */
    int y;           /* REGION origin (display-server coords). v2+. */
} sgsr_source;

typedef struct {
    char name[256];
    char description[256];
    int is_input; /* 1 mic/input, 0 output/system */
} sgsr_audio_device;

typedef struct {
    float peak_l;
    float peak_r;
    float rms_l;
    float rms_r;
    float peak_hold_l;
    float peak_hold_r;
    int clip_l;
    int clip_r;
} sgsr_channel_levels;

typedef struct {
    sgsr_channel_levels mic;
    sgsr_channel_levels system;
    sgsr_channel_levels app;
} sgsr_audio_levels;

typedef enum {
    SGSR_EVENT_STARTED = 0,
    SGSR_EVENT_STOPPED,
    SGSR_EVENT_PAUSED,
    SGSR_EVENT_RESUMED,
    SGSR_EVENT_REPLAY_SAVED,
    SGSR_EVENT_FRAME_DROPPED,
    SGSR_EVENT_ERROR,
    SGSR_EVENT_LEVEL_METER, /* VU for UI: value 0.0-1.0 in data0 */
} sgsr_event_kind;

typedef struct {
    sgsr_event_kind kind;
    int code;
    double data0;
    char message[512];
} sgsr_event;

typedef void (*sgsr_event_cb)(const sgsr_event *ev, void *userdata);
/* NOTE: the event callback fires on the internal worker thread; it must be
   thread-safe. Message carries file paths for replay/screenshot events. */

typedef struct {
    sgsr_source video_source;
    int fps;
    const char *video_codec; /* "auto","h264","hevc","av1" */
    const char *container;   /* "mp4","mkv","mov" */
    const char *output_path; /* or rtmp/srt URL for streaming */
    const char *audio_inputs[8]; /* same ids as CLI -a, vol=NN supported, e.g. "default_output|vol=80" */
    int num_audio_inputs;
    /* Recording-only volumes 0-200, OBS style. Never touch the system.
       Both start() and set_volumes() reject <0 or >200 with SGSR_ERR_INVALID_ARG. */
    int mic_volume_percent;
    int system_volume_percent;
    int app_volume_percent;
    int replay_buffer_secs;  /* 0 = normal recording */
    int record_cursor;       /* 1 yes, 0 no */
    /* v2+: portal session persistence (Wayland). NULL/0 = no restore. */
    const char *portal_session_token_path;
    int restore_portal_session; /* 1 = pass -restore-portal-session to portal capture */
    sgsr_event_cb on_event;
    void *event_userdata;

    /* Scaler, storage and audio DSP options */
    const char *resolution_preset; /* "720p", "900p", "1080p", "1440p", "native", or "WxH" */
    const char *scaler_mode;       /* "auto", "lanczos", "bicubic", "area", "bilinear" */
    int cas_sharpness_percent;     /* 0..100, or <0 for default (20%) */
    int separate_audio_tracks;     /* 1 yes, 0 no */
    int audio_limiter;             /* 1 on, 0 off, <0 = default (on) */
    int mic_noise_suppression;     /* 1 yes, 0 no (default 0) */
    const char *replay_storage;    /* "ram" (default), "disk" */
    int video_bitrate_kbps;        /* 0 = auto */
    const char *video_quality;     /* "medium", "high", "very_high", "ultra" */
    const char *audio_codec;       /* "opus", "aac", "flac" */
    int color_range;               /* 0 limited (default), 1 full */

    /* v3+: encoder and format overrides */
    const char *bitrate_mode;      /* "auto", "cbr", "vbr", "qp" */
    const char *framerate_mode;    /* "auto", "cfr", "vfr", "content" */
    const char *tune;              /* "auto", "quality", "performance" */
    const char *pixel_format;      /* "auto", "yuv420", "yuv444" */
} sgsr_config;

SGSR_API const char* sgsr_version(void);
SGSR_API int sgsr_api_version(void);

/* Embedded engine lifecycle (no child processes spawned). */
SGSR_API sgsr_error sgsr_init(void);
SGSR_API void sgsr_shutdown(void);

/* Enumeration (caller frees with sgsr_free_*). */
SGSR_API sgsr_error sgsr_enumerate_video_sources(sgsr_source **out, size_t *out_n);
SGSR_API sgsr_error sgsr_enumerate_windows(sgsr_source **out, size_t *out_n);
SGSR_API sgsr_error sgsr_enumerate_audio_devices(sgsr_audio_device **out, size_t *out_n);
SGSR_API void sgsr_free_video_sources(sgsr_source *p);
SGSR_API void sgsr_free_audio_devices(sgsr_audio_device *p);

/* Full control. config must stay alive during start (it is copied).
   start() brings up windowing+EGL and runs the real engine on a worker
   thread; stop() joins it. All control calls are thread-safe.
   Only one engine may run per process; a second start() returns
   SGSR_ERR_ALREADY_RUNNING. stop() is idempotent and waits for in-flight
   calls, and no event callback is invoked after stop() returns.

   Lifecycle calls (start/stop/pause/resume/save/screenshot/volumes and the
   replay-recording controls) must not be made from an event callback; they
   return SGSR_ERR_INVALID_ARG instead of deadlocking. */
SGSR_API sgsr_error sgsr_start(const sgsr_config *config, sgsr_recorder **out);
/* Size-aware start. |config_size| is sizeof(sgsr_config) at the caller.
   Fields beyond |config_size| are treated as zero (forward compatible);
   a size smaller than the v1 prefix is rejected with SGSR_ERR_INVALID_ARG.
   Prefer this over sgsr_start() in new code. */
SGSR_API sgsr_error sgsr_start_ex(const sgsr_config *config, size_t config_size, sgsr_recorder **out);
SGSR_API sgsr_error sgsr_stop(sgsr_recorder *r);
SGSR_API sgsr_error sgsr_pause(sgsr_recorder *r);
SGSR_API sgsr_error sgsr_resume(sgsr_recorder *r);
/* Save the replay buffer. The engine writes a timestamped file into the
   replay directory; when path differs it is renamed into place and the
   final path is reported via SGSR_EVENT_REPLAY_SAVED. Requires replay mode,
   else SGSR_ERR_UNSUPPORTED. */
SGSR_API sgsr_error sgsr_save_replay(sgsr_recorder *r, const char *path);
/* Save the last `seconds` of the replay buffer (0 = full buffer duration). */
SGSR_API sgsr_error sgsr_save_replay_seconds(sgsr_recorder *r, int seconds, const char *path);
/* Single screenshot into path (format from extension, JPEG fallback).
   Requires a running recorder, else SGSR_ERR_NOT_RUNNING. */
SGSR_API sgsr_error sgsr_screenshot(sgsr_recorder *r, const char *path);

/* Hot 0-200 volumes (recording only). Rejects <0 or >200 with SGSR_ERR_INVALID_ARG. */
SGSR_API sgsr_error sgsr_set_volumes(sgsr_recorder *r, int mic, int system, int app);

/* Query real-time stereo post-fader VU meter levels (OBS-style dBFS) */
SGSR_API sgsr_error sgsr_get_audio_levels(sgsr_recorder *r, sgsr_audio_levels *levels);

/* Explicit replay recording control (v3+) */
SGSR_API sgsr_error sgsr_start_replay_recording(sgsr_recorder *r);
SGSR_API sgsr_error sgsr_stop_replay_recording(sgsr_recorder *r);
SGSR_API sgsr_error sgsr_toggle_replay_recording(sgsr_recorder *r);

/* Query system/GPU/version information formatted as key-value pairs (v3+) */
SGSR_API sgsr_error sgsr_query_info(char *buf, size_t buf_size);

SGSR_API const char* sgsr_strerror(sgsr_error e);

#ifdef __cplusplus
}
#endif

#endif /* SOURIS_GSR_H */
