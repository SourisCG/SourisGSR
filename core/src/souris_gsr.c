/* SourisGSR — C ABI implementation driving the real core pipeline.
   sgsr_start() mirrors cli/main.c run()/record(): it parses the -w/-a
   strings with the same parsers, brings up windowing+EGL, creates a
   gsr_recorder and runs it on a worker thread. Control (stop/pause/
   replay/screenshot/volumes) delegates to the thread-safe
   gsr_recorder_* API. Recording-only volumes flow through settings and
   gsr_recorder_set_volumes(); the system mixer is never touched. */
#include "../../include/souris_gsr.h"
#include "../include/recorder/settings.h"
#include "../include/recorder/error.h"
#include "../include/recorder/recorder.h"
#include "../include/recorder/capture_source.h"
#include "../include/recorder/capture_setup.h"
#include "../include/recorder/audio_input.h"
#include "../include/recorder/windowing.h"
#include "../include/window/window.h"
#include "../include/recorder/screenshot.h"
#include "../include/recorder/replay_save.h"
#include "../include/sound.h"
#include "../include/souris_gain.h"
#include "../include/souris_scaler.h"
#include "../include/souris_window_list.h"
#include "../include/utils.h"
#include "../include/log.h"
#include "../include/defs.h"
#ifdef GSR_APP_AUDIO
#ifndef _WIN32
#include "../include/pipewire_audio.h"
#endif
#endif

#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
#include <stdatomic.h>
#include <limits.h>
#include <time.h>
#include <sys/stat.h>

#ifndef _WIN32
#include <pthread.h>
#include <libgen.h>
#include <unistd.h>
#include <dirent.h>
int create_directory_recursive(char *path);
#else
#define COBJMACROS
#include "../include/platform/platform.h"
#if __has_include(<dxgi.h>)
#include <dxgi.h>
#define SGSR_HAVE_DXGI 1
#endif
#define usleep(us) platform_usleep(us)
typedef platform_thread_t pthread_t;
typedef platform_mutex_t pthread_mutex_t;
#define pthread_mutex_lock platform_mutex_lock
#define pthread_mutex_unlock platform_mutex_unlock
#define pthread_mutex_init(m, a) (platform_mutex_init(m), 0)
#define pthread_mutex_destroy platform_mutex_destroy
#define pthread_create(t, a, f, ud) (platform_thread_create(t, (platform_thread_func)(f), ud) ? 0 : -1)
#define pthread_join(t, r) (platform_thread_join(t, r) ? 0 : -1)
static inline char* win_dirname(char *path) {
    if(!path) return ".";
    char *last_slash = strrchr(path, '/');
    char *last_bslash = strrchr(path, '\\');
    char *sep = last_slash > last_bslash ? last_slash : last_bslash;
    if(sep) {
        if(sep == path) *(sep + 1) = '\0';
        else *sep = '\0';
        return path;
    }
    return ".";
}
#define dirname win_dirname
#define S_ISDIR(mode) (((mode) & _S_IFDIR) == _S_IFDIR)
#ifndef PATH_MAX
#define PATH_MAX 260
#endif
#define create_directory_recursive platform_mkdir_recursive
#endif

#define SGSR_STATE_STOPPED 0
#define SGSR_STATE_RECORDING 1
#define SGSR_STATE_PAUSED 2

#define SGSR_HANDLE_MAGIC 0x53475352u /* 'SGSR' */
#define SGSR_MAX_HANDLES 32
#define SGSR_MAX_PENDING_SAVES 8

#ifdef _WIN32
#define SGSR_TLS __declspec(thread)
#else
#define SGSR_TLS _Thread_local
#endif

/* Set while an event callback is running on this thread. Lifecycle entry
   points reject calls made from a callback instead of deadlocking. */
static SGSR_TLS int sgsr_tls_in_callback = 0;

typedef struct {
    float rms_l;
    float rms_r;
    float peak_hold_l;
    float peak_hold_r;
    int64_t hold_timestamp_l_ms;
    int64_t hold_timestamp_r_ms;
    int64_t clip_timestamp_ms;
} sgsr_bus_vu_state;

static int64_t sgsr_now_ms(void) {
#ifdef _WIN32
    return (int64_t)GetTickCount64();
#else
    struct timespec ts;
    if(clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return 0;
    return (int64_t)ts.tv_sec * 1000 + (int64_t)(ts.tv_nsec / 1000000);
#endif
}

struct sgsr_recorder {
    uint32_t magic;
    atomic_int refcount;
    atomic_int closing;

    sgsr_event_cb on_event;
    void *event_userdata;

    /* Owned copies; settings points into these. */
    char *filename;
    char *container;
    char *replay_dir;
    char *capture_str;
    char *portal_token_path;
    char **audio_strs;
    int num_audio_strs;

    /* Completed replay saves are correlated FIFO with the requests that were
       queued in sgsr_save_replay_seconds(). Multiple saves may be in flight. */
    struct {
        unsigned long long request_id;
        char path[PATH_MAX];
    } pending_saves[SGSR_MAX_PENDING_SAVES];
    int num_pending_saves;
    atomic_ullong next_save_request_id;

    gsr_recorder_settings settings;
    gsr_capture_sources capture_sources;
    gsr_audio_input_tracks audio_tracks;
    gsr_app_audio_names app_audio_names;
    gsr_windowing windowing;
    gsr_capture_deps capture_deps;
#ifdef GSR_APP_AUDIO
#ifndef _WIN32
    gsr_pipewire_audio pipewire_audio;
    bool pipewire_init;
#endif
#endif
    bool windowing_init;
    bool deps_init;
    bool sources_init;
    bool tracks_init;
    bool app_names_init;

    gsr_recorder *rec;
    pthread_t thread;
    bool thread_started;
    pthread_t level_thread;
    bool level_started;
    atomic_int level_running;
    atomic_int state;
    atomic_int stopping;
    atomic_int shot_running;
    pthread_mutex_t ctrl_mutex;
    pthread_mutex_t save_path_mutex;
    pthread_mutex_t screenshot_mutex;
    pthread_mutex_t vu_mutex;

    atomic_int mic_volume_percent;
    atomic_int system_volume_percent;
    atomic_int app_volume_percent;

    bool has_mic_bus;
    bool has_system_bus;
    bool has_app_bus;
    sgsr_bus_vu_state mic_vu;
    sgsr_bus_vu_state system_vu;
    sgsr_bus_vu_state app_vu;
};

/* ------------------------------------------------------------------------- */
/* Handle registry: validates every public entry point and keeps a handle    */
/* alive until the last in-flight call returns. stop() waits for that.       */
/* ------------------------------------------------------------------------- */
static sgsr_recorder *g_sgsr_handles[SGSR_MAX_HANDLES];
static int g_sgsr_num_handles;
static pthread_mutex_t g_sgsr_registry_mutex;
static atomic_int g_sgsr_registry_state; /* 0 uninit, 1 initializing, 2 ready */
static atomic_int g_sgsr_engine_active;

static void sgsr_registry_ensure_init(void) {
    int expected = 0;
    if(atomic_compare_exchange_strong(&g_sgsr_registry_state, &expected, 1)) {
        pthread_mutex_init(&g_sgsr_registry_mutex, NULL);
        atomic_store(&g_sgsr_registry_state, 2);
        return;
    }
    while(atomic_load(&g_sgsr_registry_state) != 2)
        usleep(100);
}

static bool sgsr_registry_add(sgsr_recorder *r) {
    sgsr_registry_ensure_init();
    bool added = false;
    pthread_mutex_lock(&g_sgsr_registry_mutex);
    if(g_sgsr_num_handles < SGSR_MAX_HANDLES) {
        g_sgsr_handles[g_sgsr_num_handles++] = r;
        added = true;
    }
    pthread_mutex_unlock(&g_sgsr_registry_mutex);
    return added;
}

static void sgsr_registry_remove(sgsr_recorder *r) {
    pthread_mutex_lock(&g_sgsr_registry_mutex);
    for(int i = 0; i < g_sgsr_num_handles; ++i) {
        if(g_sgsr_handles[i] == r) {
            g_sgsr_handles[i] = g_sgsr_handles[--g_sgsr_num_handles];
            break;
        }
    }
    pthread_mutex_unlock(&g_sgsr_registry_mutex);
}

/* Returns |r| with a reference held, or NULL when the pointer is stale,
   already closing, or was never a live handle. */
static sgsr_recorder* sgsr_handle_acquire(sgsr_recorder *r) {
    if(!r)
        return NULL;
    sgsr_registry_ensure_init();
    sgsr_recorder *result = NULL;
    pthread_mutex_lock(&g_sgsr_registry_mutex);
    for(int i = 0; i < g_sgsr_num_handles; ++i) {
        if(g_sgsr_handles[i] == r) {
            if(r->magic == SGSR_HANDLE_MAGIC && !atomic_load(&r->closing)) {
                atomic_fetch_add(&r->refcount, 1);
                result = r;
            }
            break;
        }
    }
    pthread_mutex_unlock(&g_sgsr_registry_mutex);
    return result;
}

static void sgsr_free_handle(sgsr_recorder *r);

static void sgsr_handle_release(sgsr_recorder *r) {
    if(atomic_fetch_sub(&r->refcount, 1) == 1 && atomic_load(&r->closing))
        sgsr_free_handle(r);
}

static bool sgsr_reject_from_callback(void) {
    return sgsr_tls_in_callback != 0;
}

static void sgsr_dispatch_event(sgsr_recorder *r, const sgsr_event *ev) {
    if(!r->on_event)
        return;
    const int prev = sgsr_tls_in_callback;
    sgsr_tls_in_callback = 1;
    r->on_event(ev, r->event_userdata);
    sgsr_tls_in_callback = prev;
}

static void* sgsr_level_thread(void *ud) {
    sgsr_recorder *r = ud;
    float last = -1.0f;
    while(atomic_load(&r->level_running)) {
        float lvl = 0.0f;
        if(r->rec && atomic_load(&r->state) == SGSR_STATE_RECORDING)
            lvl = gsr_recorder_get_audio_level(r->rec);
        if(r->on_event && (fabsf(lvl - last) > 0.02f)) {
            sgsr_event ev;
            memset(&ev, 0, sizeof(ev));
            ev.kind = SGSR_EVENT_LEVEL_METER;
            ev.data0 = lvl;
            sgsr_dispatch_event(r, &ev);
            last = lvl;
        }
        usleep(100 * 1000);
    }
    return NULL;
}

const char* sgsr_version(void) { return "0.3.0-souris"; }
int sgsr_api_version(void) { return SGSR_API_VERSION; }

sgsr_error sgsr_init(void) { return SGSR_OK; }
void sgsr_shutdown(void) {}

static int clamp_vol(int v) {
    if(v < 0) return 0;
    if(v > 200) return 200;
    return v;
}

static sgsr_error map_gsr_error(int e) {
    switch(e) {
        case GSR_ERROR_OK: return SGSR_OK;
        case GSR_ERROR_UNSUPPORTED: return SGSR_ERR_UNSUPPORTED;
        case GSR_ERROR_AUDIO_DEVICE_NOT_FOUND: return SGSR_ERR_NO_DEVICE;
        default: return SGSR_ERR_GENERIC;
    }
}

static void emit_event(sgsr_recorder *r, sgsr_event_kind kind, int code, double data0, const char *message) {
    if(!r || !r->on_event)
        return;
    sgsr_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.kind = kind;
    ev.code = code;
    ev.data0 = data0;
    if(message)
        snprintf(ev.message, sizeof(ev.message), "%s", message);
    sgsr_dispatch_event(r, &ev);
}

static void on_recording_started(const char *filepath, void *userdata) {
    sgsr_recorder *r = userdata;
    emit_event(r, SGSR_EVENT_STARTED, 0, 0.0, filepath);
}

static void on_recording_stopped(const char *filepath, void *userdata) {
    sgsr_recorder *r = userdata;
    atomic_store(&r->state, SGSR_STATE_STOPPED);
    emit_event(r, SGSR_EVENT_STOPPED, 0, 0.0, filepath);
}

static void on_replay_saved(const char *filepath, void *userdata) {
    sgsr_recorder *r = userdata;
    char final_path[PATH_MAX];
    char desired_path[PATH_MAX];
    final_path[0] = '\0';
    desired_path[0] = '\0';
    if(filepath)
        snprintf(final_path, sizeof(final_path), "%s", filepath);

    /* Saves complete in request order, so the oldest queued path belongs to
       this completion. Never reset the replay buffer here. */
    pthread_mutex_lock(&r->save_path_mutex);
    if(r->num_pending_saves > 0) {
        snprintf(desired_path, sizeof(desired_path), "%s", r->pending_saves[0].path);
        for(int i = 1; i < r->num_pending_saves; ++i)
            r->pending_saves[i - 1] = r->pending_saves[i];
        --r->num_pending_saves;
        r->pending_saves[r->num_pending_saves].path[0] = '\0';
    }
    pthread_mutex_unlock(&r->save_path_mutex);

    /* Honor the desired path when given: the core saves timestamped files
       into the replay directory, so rename into place (same filesystem).
       On failure (e.g. EXDEV) keep the original and report that. */
    if(desired_path[0] && final_path[0] && strcmp(desired_path, final_path) != 0) {
        if(rename(final_path, desired_path) == 0)
            snprintf(final_path, sizeof(final_path), "%s", desired_path);
    }
    if(final_path[0])
        emit_event(r, SGSR_EVENT_REPLAY_SAVED, 0, 0.0, final_path);
    else
        emit_event(r, SGSR_EVENT_ERROR, (int)SGSR_ERR_GENERIC, 0.0, "replay save failed");
}

static void* recorder_thread(void *userdata) {
    sgsr_recorder *r = userdata;
    gsr_recorder_run(r->rec);
    return NULL;
}

static bool sgsr_is_livestream_path(const char *str) {
    if(!str)
        return false;
    const size_t len = strlen(str);
    if((len >= 7 && memcmp(str, "http://", 7) == 0) || (len >= 8 && memcmp(str, "https://", 8) == 0))
        return true;
    if((len >= 7 && memcmp(str, "rtmp://", 7) == 0) || (len >= 8 && memcmp(str, "rtmps://", 8) == 0))
        return true;
    if(len >= 7 && memcmp(str, "rtsp://", 7) == 0)
        return true;
    if(len >= 6 && memcmp(str, "srt://", 6) == 0)
        return true;
    if(len >= 6 && memcmp(str, "tcp://", 6) == 0)
        return true;
    if(len >= 6 && memcmp(str, "udp://", 6) == 0)
        return true;
    return false;
}

static int sgsr_map_video_codec(const char *name) {
    if(!name || strcmp(name, "auto") == 0)
        return GSR_VIDEO_CODEC_AUTO;
    if(strcmp(name, "h264") == 0)
        return GSR_VIDEO_CODEC_H264;
    if(strcmp(name, "hevc") == 0 || strcmp(name, "h265") == 0)
        return GSR_VIDEO_CODEC_HEVC;
    if(strcmp(name, "av1") == 0)
        return GSR_VIDEO_CODEC_AV1;
    return GSR_VIDEO_CODEC_AUTO;
}

static void sgsr_teardown(sgsr_recorder *r);
static void sgsr_level_stop(sgsr_recorder *r) {
    if(r && r->level_started) {
        atomic_store(&r->level_running, 0);
        pthread_join(r->level_thread, NULL);
        r->level_started = false;
    }
}

static void sgsr_teardown(sgsr_recorder *r) {
    if(!r)
        return;
    sgsr_level_stop(r);
    if(r->thread_started) {
        pthread_join(r->thread, NULL);
        r->thread_started = false;
    }
    if(r->rec) {
        gsr_recorder_destroy(r->rec, true);
        r->rec = NULL;
    }
    if(r->deps_init) {
        gsr_capture_deps_deinit(&r->capture_deps);
        r->deps_init = false;
    }
    if(r->windowing_init) {
        gsr_windowing_deinit(&r->windowing);
        r->windowing_init = false;
    }
#ifdef GSR_APP_AUDIO
#ifndef _WIN32
    if(r->pipewire_init) {
        gsr_pipewire_audio_deinit(&r->pipewire_audio);
        r->pipewire_init = false;
    }
#endif
#endif
    if(r->app_names_init) {
        gsr_app_audio_names_deinit(&r->app_audio_names);
        r->app_names_init = false;
    }
    if(r->tracks_init) {
        gsr_audio_input_tracks_deinit(&r->audio_tracks);
        r->tracks_init = false;
    }
    if(r->sources_init) {
        gsr_capture_sources_deinit(&r->capture_sources);
        r->sources_init = false;
    }
}

typedef struct {
    sgsr_source *list;
    size_t capacity;
    size_t count;
} sgsr_enum_ctx;

static void sgsr_enum_monitor_cb(const gsr_monitor *mon, void *ud) {
    sgsr_enum_ctx *ctx = ud;
    if(ctx->count >= ctx->capacity)
        return;
    sgsr_source *s = &ctx->list[ctx->count++];
    memset(s, 0, sizeof(*s));
    s->kind = SGSR_SOURCE_MONITOR;
    snprintf(s->id, sizeof(s->id), "%.*s", mon->name_len, mon->name);
    snprintf(s->title, sizeof(s->title), "%.*s %dx%d", mon->name_len, mon->name, mon->size.x, mon->size.y);
    s->width = mon->size.x;
    s->height = mon->size.y;
}

#ifdef _WIN32
static BOOL CALLBACK sgsr_enum_mon_win32_cb(HMONITOR hMon, HDC hdc, LPRECT rc, LPARAM lp) {
    (void)hdc;
    sgsr_enum_ctx *c = (sgsr_enum_ctx*)lp;
    if(c->count >= c->capacity) return FALSE;
    MONITORINFOEXA info;
    info.cbSize = sizeof(info);
    if(GetMonitorInfoA(hMon, (LPMONITORINFO)&info)) {
        sgsr_source *s = &c->list[c->count++];
        s->kind = SGSR_SOURCE_MONITOR;
        snprintf(s->id, sizeof(s->id), "%s", info.szDevice);
        snprintf(s->title, sizeof(s->title), "%s (%dx%d)", info.szDevice, (int)(rc->right - rc->left), (int)(rc->bottom - rc->top));
        s->width = rc->right - rc->left;
        s->height = rc->bottom - rc->top;
    }
    return TRUE;
}
#endif

sgsr_error sgsr_enumerate_video_sources(sgsr_source **out, size_t *out_n) {
    if(!out || !out_n) return SGSR_ERR_INVALID_ARG;
    /* Try real monitor enumeration via a lightweight windowing init.
       Headless CI (no display) falls back to the generic stub. */
    sgsr_source *list = calloc(32, sizeof(sgsr_source));
    if(!list) return SGSR_ERR_GENERIC;
    sgsr_enum_ctx ctx = { .list = list, .capacity = 30, .count = 0 };
    bool have_real = false;
#ifdef _WIN32
    EnumDisplayMonitors(NULL, NULL, sgsr_enum_mon_win32_cb, (LPARAM)&ctx);
    have_real = ctx.count > 0;
#else
    {
        gsr_windowing w;
        gsr_windowing_params wp;
        memset(&wp, 0, sizeof(wp));
        wp.monitor_capture = true;
        if(gsr_windowing_init(&w, &wp) == GSR_ERROR_OK) {
            for_each_active_monitor_output(w.window, NULL, GSR_CONNECTION_DRM, sgsr_enum_monitor_cb, &ctx);
            have_real = ctx.count > 0;
            gsr_windowing_deinit(&w);
        }
    }
#endif
    if(!have_real) {
        /* Stub: primary monitor + portal picker. */
        memset(list, 0, sizeof(sgsr_source) * 32);
        list[0].kind = SGSR_SOURCE_MONITOR;
        snprintf(list[0].id, sizeof(list[0].id), "screen");
        snprintf(list[0].title, sizeof(list[0].title), "Primary monitor");
        list[1].kind = SGSR_SOURCE_PORTAL;
        snprintf(list[1].id, sizeof(list[1].id), "portal");
        snprintf(list[1].title, sizeof(list[1].title), "Picker (portal/WGC)");
        *out = list;
        *out_n = 2;
        return SGSR_OK;
    }
    /* Append portal picker entry after real monitors. */
    if(ctx.count < 32) {
        sgsr_source *s = &list[ctx.count++];
        memset(s, 0, sizeof(*s));
        s->kind = SGSR_SOURCE_PORTAL;
        snprintf(s->id, sizeof(s->id), "portal");
        snprintf(s->title, sizeof(s->title), "Picker (portal/WGC)");
    }
    *out = list;
    *out_n = ctx.count;
    return SGSR_OK;
}

sgsr_error sgsr_enumerate_windows(sgsr_source **out, size_t *out_n) {
    if(!out || !out_n) return SGSR_ERR_INVALID_ARG;
    souris_window_list_t wlist;
    souris_window_list_init(&wlist);
    int res = souris_enumerate_windows(&wlist);
    if(res < 0) {
        souris_window_list_free(&wlist);
        return SGSR_ERR_GENERIC;
    }

    size_t count = wlist.count;
    sgsr_source *list = calloc(count ? count : 1, sizeof(sgsr_source));
    if(!list) {
        souris_window_list_free(&wlist);
        return SGSR_ERR_GENERIC;
    }

    for(size_t i = 0; i < count; ++i) {
        const souris_window_item_t *item = &wlist.items[i];
        if(strcmp(item->id, "portal") == 0) {
            list[i].kind = SGSR_SOURCE_PORTAL;
        } else {
            list[i].kind = SGSR_SOURCE_WINDOW;
        }
        snprintf(list[i].id, sizeof(list[i].id), "%s", item->id);
        snprintf(list[i].title, sizeof(list[i].title), "%s", item->title);
        list[i].width = item->width;
        list[i].height = item->height;
        list[i].x = item->x;
        list[i].y = item->y;
    }

    souris_window_list_free(&wlist);
    *out = list;
    *out_n = count;
    return SGSR_OK;
}

sgsr_error sgsr_enumerate_audio_devices(sgsr_audio_device **out, size_t *out_n) {
    if(!out || !out_n) return SGSR_ERR_INVALID_ARG;
    gsr_audio_devices devices;
    memset(&devices, 0, sizeof(devices));
    get_pulseaudio_inputs(&devices);
    const size_t n = 2 + devices.num_items;
    sgsr_audio_device *list = calloc(n ? n : 1, sizeof(sgsr_audio_device));
    if(!list) {
        gsr_audio_devices_deinit(&devices);
        return SGSR_ERR_GENERIC;
    }
    snprintf(list[0].name, sizeof(list[0].name), "default_output");
    snprintf(list[0].description, sizeof(list[0].description), "Default output (system)");
    list[0].is_input = 0;
    snprintf(list[1].name, sizeof(list[1].name), "default_input");
    snprintf(list[1].description, sizeof(list[1].description), "Default input (microphone)");
    list[1].is_input = 1;
    for(size_t i = 0; i < devices.num_items; ++i) {
        snprintf(list[2 + i].name, sizeof(list[2 + i].name), "%s", devices.items[i].name);
        snprintf(list[2 + i].description, sizeof(list[2 + i].description), "%s", devices.items[i].description);
        list[2 + i].is_input = souris_device_name_is_mic(devices.items[i].name) ? 1 : 0;
    }
    gsr_audio_devices_deinit(&devices);
    *out = list;
    *out_n = n;
    return SGSR_OK;
}

void sgsr_free_video_sources(sgsr_source *p) { free(p); }
void sgsr_free_audio_devices(sgsr_audio_device *p) { free(p); }

#ifdef GSR_APP_AUDIO
#ifndef _WIN32
static bool sgsr_app_audio_name_callback(const char *app_name, void *userdata) {
    gsr_app_audio_names *names = userdata;
    return gsr_app_audio_names_add(names, app_name);
}
#endif
#endif

static sgsr_error sgsr_start_internal(const sgsr_config *config, sgsr_recorder **out) {
    if(!config || !out) return SGSR_ERR_INVALID_ARG;
    if(config->fps < 1 || config->fps > 1000) return SGSR_ERR_INVALID_ARG;
    if(config->num_audio_inputs < 0 || config->num_audio_inputs > 8) return SGSR_ERR_INVALID_ARG;
    if(config->mic_volume_percent < 0 || config->mic_volume_percent > 200) return SGSR_ERR_INVALID_ARG;
    if(config->system_volume_percent < 0 || config->system_volume_percent > 200) return SGSR_ERR_INVALID_ARG;
    if(config->app_volume_percent < 0 || config->app_volume_percent > 200) return SGSR_ERR_INVALID_ARG;
    if(config->replay_buffer_secs < 0 || config->replay_buffer_secs > 24 * 60 * 60) return SGSR_ERR_INVALID_ARG;
    if(config->video_bitrate_kbps < 0 || config->video_bitrate_kbps > 1000000) return SGSR_ERR_INVALID_ARG;
    if(config->audio_limiter < -1) return SGSR_ERR_INVALID_ARG;
    if(config->cas_sharpness_percent > 100) return SGSR_ERR_INVALID_ARG;
    if(!config->output_path || !config->output_path[0]) return SGSR_ERR_INVALID_ARG;
    if(strlen(config->output_path) >= PATH_MAX) return SGSR_ERR_INVALID_ARG;

    /* One embedded engine per process: the Windows D3D11 capture handoff is
       process-global, so allow only one live engine. */
    int expected_engine = 0;
    if(!atomic_compare_exchange_strong(&g_sgsr_engine_active, &expected_engine, 1))
        return SGSR_ERR_ALREADY_RUNNING;

    sgsr_recorder *r = calloc(1, sizeof(*r));
    if(!r) {
        atomic_store(&g_sgsr_engine_active, 0);
        return SGSR_ERR_GENERIC;
    }
    r->magic = SGSR_HANDLE_MAGIC;
    atomic_init(&r->refcount, 1);
    atomic_init(&r->closing, 0);
    atomic_init(&r->next_save_request_id, 0);
    r->num_pending_saves = 0;
    atomic_init(&r->state, SGSR_STATE_STOPPED);
    atomic_init(&r->level_running, 0);
    atomic_init(&r->stopping, 0);
    atomic_init(&r->shot_running, 1);
    if(pthread_mutex_init(&r->ctrl_mutex, NULL) != 0) {
        atomic_store(&g_sgsr_engine_active, 0);
        free(r);
        return SGSR_ERR_GENERIC;
    }
    if(pthread_mutex_init(&r->save_path_mutex, NULL) != 0) {
        pthread_mutex_destroy(&r->ctrl_mutex);
        atomic_store(&g_sgsr_engine_active, 0);
        free(r);
        return SGSR_ERR_GENERIC;
    }
    if(pthread_mutex_init(&r->screenshot_mutex, NULL) != 0) {
        pthread_mutex_destroy(&r->save_path_mutex);
        pthread_mutex_destroy(&r->ctrl_mutex);
        atomic_store(&g_sgsr_engine_active, 0);
        free(r);
        return SGSR_ERR_GENERIC;
    }
    if(pthread_mutex_init(&r->vu_mutex, NULL) != 0) {
        pthread_mutex_destroy(&r->screenshot_mutex);
        pthread_mutex_destroy(&r->save_path_mutex);
        pthread_mutex_destroy(&r->ctrl_mutex);
        atomic_store(&g_sgsr_engine_active, 0);
        free(r);
        return SGSR_ERR_GENERIC;
    }
    r->on_event = config->on_event;
    r->event_userdata = config->event_userdata;
    atomic_init(&r->mic_volume_percent, clamp_vol(config->mic_volume_percent));
    atomic_init(&r->system_volume_percent, clamp_vol(config->system_volume_percent));
    atomic_init(&r->app_volume_percent, clamp_vol(config->app_volume_percent));
    gsr_capture_deps_init(&r->capture_deps);
    r->deps_init = true;

    sgsr_error result = SGSR_ERR_GENERIC;

    /* Owned string copies (settings borrows these). */
    r->container = strdup(config->container && config->container[0] ? config->container : "mp4");
    r->filename = strdup(config->output_path);
    if(!r->container || !r->filename) goto fail;
    if(strcmp(r->container, "mkv") == 0) {
        free(r->container);
        r->container = strdup("matroska");
        if(!r->container) goto fail;
    }
    switch(config->video_source.kind) {
        case SGSR_SOURCE_MONITOR:
            r->capture_str = strdup(config->video_source.id[0] ? config->video_source.id : "screen");
            break;
        case SGSR_SOURCE_WINDOW:
            if(!config->video_source.id[0]) { result = SGSR_ERR_INVALID_ARG; goto fail; }
            r->capture_str = strdup(config->video_source.id);
            break;
        case SGSR_SOURCE_PORTAL:
            r->capture_str = strdup("portal");
            break;
        case SGSR_SOURCE_REGION: {
            /* CLI format WxH+X+Y, e.g. 800x600+100+100. */
            if(config->video_source.width <= 0 || config->video_source.height <= 0) {
                result = SGSR_ERR_INVALID_ARG;
                goto fail;
            }
            char buf[64];
            snprintf(buf, sizeof(buf), "%dx%d+%d+%d",
                config->video_source.width, config->video_source.height,
                config->video_source.x, config->video_source.y);
            r->capture_str = strdup(buf);
            break;
        }
        case SGSR_SOURCE_FOCUSED:
            /* Mirrors CLI -w focused: 0x0 auto-detects dimensions; otherwise both must be > 0. */
            if((config->video_source.width != 0 || config->video_source.height != 0) &&
               (config->video_source.width <= 0 || config->video_source.height <= 0)) {
                result = SGSR_ERR_INVALID_ARG;
                goto fail;
            }
            r->capture_str = strdup("focused");
            break;
        default:
            result = SGSR_ERR_UNSUPPORTED;
            goto fail;
    }
    if(!r->capture_str) goto fail;

    if(config->num_audio_inputs > 0) {
        r->audio_strs = calloc((size_t)config->num_audio_inputs, sizeof(char*));
        if(!r->audio_strs) goto fail;
        for(int i = 0; i < config->num_audio_inputs; ++i) {
            if(!config->audio_inputs[i]) { result = SGSR_ERR_INVALID_ARG; goto fail; }
            r->audio_strs[i] = strdup(config->audio_inputs[i]);
            if(!r->audio_strs[i]) goto fail;
        }
        r->num_audio_strs = config->num_audio_inputs;
    }

    /* Settings (mirrors the CLI defaults in args_parser). */
    gsr_recorder_settings *s = &r->settings;
    memset(s, 0, sizeof(*s));
    gsr_recorder_settings_init_souris_volumes(s);
    if(config->portal_session_token_path && config->portal_session_token_path[0]) {
        r->portal_token_path = strdup(config->portal_session_token_path);
        if(!r->portal_token_path) goto fail;
        s->portal_session_token_filepath = r->portal_token_path;
    }
    s->restore_portal_session = config->restore_portal_session ? true : false;
    s->video_encoder = GSR_VIDEO_ENCODER_HW_GPU;
    s->pixel_format = GSR_PIXEL_FORMAT_YUV420;
    s->framerate_mode = GSR_FRAMERATE_MODE_VARIABLE;
    s->color_range = GSR_COLOR_RANGE_LIMITED;
    s->tune = GSR_TUNE_PERFORMANCE;
    s->video_codec = sgsr_map_video_codec(config->video_codec);
    s->audio_codec = GSR_AUDIO_CODEC_OPUS;
    if(config->audio_codec) {
        if(strcmp(config->audio_codec, "aac") == 0)
            s->audio_codec = GSR_AUDIO_CODEC_AAC;
        else if(strcmp(config->audio_codec, "flac") == 0)
            s->audio_codec = GSR_AUDIO_CODEC_FLAC;
    }
    s->bitrate_mode = GSR_BITRATE_MODE_AUTO;
    s->video_quality = GSR_VIDEO_QUALITY_VERY_HIGH;
    if(config->video_quality) {
        if(strcmp(config->video_quality, "medium") == 0)
            s->video_quality = GSR_VIDEO_QUALITY_MEDIUM;
        else if(strcmp(config->video_quality, "high") == 0)
            s->video_quality = GSR_VIDEO_QUALITY_HIGH;
        else if(strcmp(config->video_quality, "ultra") == 0)
            s->video_quality = GSR_VIDEO_QUALITY_ULTRA;
    }
    if(config->video_bitrate_kbps > 0) {
        s->video_bitrate = config->video_bitrate_kbps;
        s->bitrate_mode = GSR_BITRATE_MODE_VBR;
    }
    if(config->bitrate_mode) {
        if(strcmp(config->bitrate_mode, "cbr") == 0)
            s->bitrate_mode = GSR_BITRATE_MODE_CBR;
        else if(strcmp(config->bitrate_mode, "vbr") == 0)
            s->bitrate_mode = GSR_BITRATE_MODE_VBR;
        else if(strcmp(config->bitrate_mode, "qp") == 0)
            s->bitrate_mode = GSR_BITRATE_MODE_QP;
        else if(strcmp(config->bitrate_mode, "auto") == 0)
            s->bitrate_mode = GSR_BITRATE_MODE_AUTO;
    }
    if(config->framerate_mode) {
        if(strcmp(config->framerate_mode, "cfr") == 0)
            s->framerate_mode = GSR_FRAMERATE_MODE_CONSTANT;
        else if(strcmp(config->framerate_mode, "vfr") == 0)
            s->framerate_mode = GSR_FRAMERATE_MODE_VARIABLE;
        else if(strcmp(config->framerate_mode, "content") == 0)
            s->framerate_mode = GSR_FRAMERATE_MODE_CONTENT;
    }
    if(config->tune) {
        if(strcmp(config->tune, "quality") == 0)
            s->tune = GSR_TUNE_QUALITY;
        else if(strcmp(config->tune, "performance") == 0)
            s->tune = GSR_TUNE_PERFORMANCE;
    }
    if(config->pixel_format) {
        if(strcmp(config->pixel_format, "yuv444") == 0)
            s->pixel_format = GSR_PIXEL_FORMAT_YUV444;
        else if(strcmp(config->pixel_format, "yuv420") == 0)
            s->pixel_format = GSR_PIXEL_FORMAT_YUV420;
    }
    s->color_range = (config->color_range == 1) ? GSR_COLOR_RANGE_FULL : GSR_COLOR_RANGE_LIMITED;
    s->replay_storage = GSR_REPLAY_STORAGE_RAM;
    if(config->replay_storage && strcmp(config->replay_storage, "disk") == 0)
        s->replay_storage = GSR_REPLAY_STORAGE_DISK;
    s->capture_source = r->capture_str;
    s->container_format = r->container;
    s->filename = r->filename;
    s->record_cursor = config->record_cursor ? true : false;
    s->keyint = 2.0;
    s->fps = config->fps;
    s->audio_bitrate = 0;
    s->mic_volume_percent = atomic_load(&r->mic_volume_percent);
    s->system_volume_percent = atomic_load(&r->system_volume_percent);
    s->app_volume_percent = atomic_load(&r->app_volume_percent);
    s->separate_audio_tracks = config->separate_audio_tracks != 0;
    /* <0 means "use the default" (enabled); 0 explicitly disables. */
    s->audio_limiter_enabled = config->audio_limiter < 0 ? true : (config->audio_limiter != 0);
    s->mic_noise_suppression = config->mic_noise_suppression != 0;
    /* Saving a replay must not interrupt the continuous replay buffer. */
    s->restart_replay_on_save = false;
    s->scaler_mode = SOURIS_SCALER_AUTO;
    if(config->scaler_mode && config->scaler_mode[0]) {
        if(!souris_scaler_mode_from_str(config->scaler_mode, &s->scaler_mode)) {
            result = SGSR_ERR_INVALID_ARG;
            goto fail;
        }
    }
    s->cas_sharpness = 0.20f;
    if(config->cas_sharpness_percent > 100) {
        result = SGSR_ERR_INVALID_ARG;
        goto fail;
    } else if(config->cas_sharpness_percent >= 0) {
        s->cas_sharpness = (float)config->cas_sharpness_percent / 100.0f;
    }

    if(config->video_source.width > 0 && config->video_source.height > 0)
        s->output_resolution = (vec2i){config->video_source.width, config->video_source.height};
    if(config->resolution_preset && config->resolution_preset[0]) {
        souris_scaler_parse_resolution(config->resolution_preset, 0, 0,
                                       &s->output_resolution.x, &s->output_resolution.y, NULL);
    }

    const bool replay = config->replay_buffer_secs > 0;
    if(replay) {
        struct stat st;
        if(stat(r->filename, &st) == 0 && !S_ISDIR(st.st_mode)) {
            result = SGSR_ERR_INVALID_ARG;
            goto fail;
        }
        /* -o is a directory in replay mode; make sure it exists. */
        {
            char dirbuf[PATH_MAX];
            snprintf(dirbuf, sizeof(dirbuf), "%s", r->filename);
            if(create_directory_recursive(dirbuf) != 0) {
                result = SGSR_ERR_GENERIC;
                goto fail;
            }
        }
        r->replay_dir = strdup(r->filename);
        if(!r->replay_dir) goto fail;
        s->is_replaying = true;
        s->replay_buffer_size_secs = (int64_t)config->replay_buffer_secs + (int64_t)(s->keyint + 0.5);
        s->replay_recording_directory = r->replay_dir;
    } else {
        s->is_livestream = sgsr_is_livestream_path(r->filename);
        if(!s->is_livestream) {
            char directory_buf[PATH_MAX];
            snprintf(directory_buf, sizeof(directory_buf), "%s", r->filename);
            char *directory = dirname(directory_buf);
            if(strcmp(directory, ".") != 0 && strcmp(directory, "/") != 0) {
                if(create_directory_recursive(directory) != 0) {
                    result = SGSR_ERR_GENERIC;
                    goto fail;
                }
            }
        }
        s->low_latency_recording = s->is_livestream;
    }

    /* Capture sources (-w with the same parser as the CLI). */
    {
        const int pr = gsr_capture_sources_parse(&r->capture_sources, r->capture_str, (vec2i){0, 0}, (vec2i){0, 0});
        if(pr != GSR_ERROR_OK) {
            result = map_gsr_error(pr);
            goto fail;
        }
        r->sources_init = true;
    }
    if(r->capture_sources.num_items == 0) {
        result = SGSR_ERR_INVALID_ARG;
        goto fail;
    }

    /* Audio tracks (-a with the same parser, vol= included). */
    if(r->num_audio_strs > 0) {
        gsr_audio_devices devices;
        memset(&devices, 0, sizeof(devices));
        get_pulseaudio_inputs(&devices);
        const int pr = gsr_audio_input_tracks_parse_with_separate(&r->audio_tracks, (const char**)r->audio_strs, r->num_audio_strs, &devices, r->settings.separate_audio_tracks);
        gsr_audio_devices_deinit(&devices);
        if(pr != GSR_ERROR_OK) {
            result = map_gsr_error(pr);
            goto fail;
        }
        r->tracks_init = true;

        const bool uses_app_audio = gsr_audio_input_tracks_has_app_audio(&r->audio_tracks);
#ifdef GSR_APP_AUDIO
        if(uses_app_audio) {
#ifndef _WIN32
            if(!pulseaudio_server_is_pipewire()) {
                result = SGSR_ERR_UNSUPPORTED;
                goto fail;
            }
            if(!gsr_pipewire_audio_init(&r->pipewire_audio)) {
                result = SGSR_ERR_GENERIC;
                goto fail;
            }
            r->pipewire_init = true;
            gsr_pipewire_audio_for_each_app(&r->pipewire_audio, sgsr_app_audio_name_callback, &r->app_audio_names);
            r->app_names_init = true;
#else
            /* Windows resolves each app target with WASAPI process loopback
               when the audio device is opened; nothing global to initialize. */
#endif
        }
#else
        if(uses_app_audio) {
            result = SGSR_ERR_UNSUPPORTED;
            goto fail;
        }
#endif
        const int vr = gsr_audio_input_tracks_validate_app_audio(&r->audio_tracks, &r->app_audio_names);
        if(vr != GSR_ERROR_OK) {
            result = map_gsr_error(vr);
            goto fail;
        }
        for(size_t ti = 0; ti < r->audio_tracks.num_items; ++ti) {
            const gsr_merged_audio_inputs *track = &r->audio_tracks.items[ti];
            for(size_t ai = 0; ai < track->num_items; ++ai) {
                const gsr_audio_input *in = &track->items[ai];
                if(in->type == GSR_AUDIO_INPUT_TYPE_APPLICATION)
                    r->has_app_bus = true;
                else if(souris_device_name_is_mic(in->name))
                    r->has_mic_bus = true;
                else
                    r->has_system_bus = true;
            }
        }
    }

    /* Windowing + EGL (mirrors run()). */
    {
        char monitor_to_capture[GSR_CAPTURE_SOURCE_NAME_MAX_SIZE];
        monitor_to_capture[0] = '\0';
        gsr_windowing_params windowing_params;
        memset(&windowing_params, 0, sizeof(windowing_params));
        windowing_params.monitor_capture = gsr_capture_sources_has_monitor_or_region(&r->capture_sources);
        windowing_params.monitor_to_capture = monitor_to_capture;
        if(gsr_windowing_init(&r->windowing, &windowing_params) != GSR_ERROR_OK) {
            result = SGSR_ERR_GENERIC;
            goto fail;
        }
        r->windowing_init = true;

        if(gsr_windowing_is_wayland(&r->windowing))
            gsr_capture_sources_get_monitor_to_capture(&r->capture_sources, r->windowing.window, monitor_to_capture, sizeof(monitor_to_capture));

        if(gsr_windowing_load_egl(&r->windowing, &windowing_params) != GSR_ERROR_OK) {
            result = SGSR_ERR_GENERIC;
            goto fail;
        }
        if(!r->windowing.card_path_found) {
            result = SGSR_ERR_NO_DEVICE;
            goto fail;
        }
    }
    gsr_capture_deps_init_cursor(&r->capture_deps, &r->windowing.egl, true);

    /* Recorder + worker thread. */
    {
        gsr_recorder_params params;
        memset(&params, 0, sizeof(params));
        params.settings = s;
        params.windowing = &r->windowing;
        params.capture_deps = &r->capture_deps;
        params.capture_sources = &r->capture_sources;
        params.audio_input_tracks = &r->audio_tracks;
#ifdef GSR_APP_AUDIO
#ifndef _WIN32
        params.pipewire_audio = r->pipewire_init ? &r->pipewire_audio : NULL;
#else
        params.pipewire_audio = NULL;
#endif
#endif
        gsr_recorder_callbacks callbacks;
        memset(&callbacks, 0, sizeof(callbacks));
        callbacks.recording_started = on_recording_started;
        callbacks.recording_stopped = on_recording_stopped;
        callbacks.replay_saved = on_replay_saved;
        callbacks.userdata = r;

        int error = GSR_ERROR_OK;
        r->rec = gsr_recorder_create(&params, &callbacks, &error);
        if(!r->rec) {
            result = map_gsr_error(error);
            goto fail;
        }
        int expected = SGSR_STATE_STOPPED;
        atomic_compare_exchange_strong(&r->state, &expected, SGSR_STATE_RECORDING);
        if(pthread_create(&r->thread, NULL, recorder_thread, r) != 0) {
            atomic_store(&r->state, SGSR_STATE_STOPPED);
            gsr_recorder_destroy(r->rec, true);
            r->rec = NULL;
            result = SGSR_ERR_GENERIC;
            goto fail;
        }
        r->thread_started = true;
        /* VU meter polling (SDK LevelMeter events, 10Hz, only when on_event set). */
        if(r->on_event) {
            atomic_store(&r->level_running, 1);
            if(pthread_create(&r->level_thread, NULL, sgsr_level_thread, r) == 0)
                r->level_started = true;
        }
    }

    if(!sgsr_registry_add(r)) {
        result = SGSR_ERR_GENERIC;
        goto fail;
    }
    *out = r;
    return SGSR_OK;

fail:
    r->magic = 0;
    sgsr_teardown(r);
    pthread_mutex_destroy(&r->vu_mutex);
    pthread_mutex_destroy(&r->screenshot_mutex);
    pthread_mutex_destroy(&r->save_path_mutex);
    pthread_mutex_destroy(&r->ctrl_mutex);
    free(r->container);
    free(r->filename);
    free(r->replay_dir);
    free(r->capture_str);
    free(r->portal_token_path);
    if(r->audio_strs) {
        for(int i = 0; i < r->num_audio_strs; ++i)
            free(r->audio_strs[i]);
        free(r->audio_strs);
    }
    free(r);
    atomic_store(&g_sgsr_engine_active, 0);
    return result;
}

#define SGSR_CONFIG_MIN_SIZE offsetof(sgsr_config, resolution_preset)

sgsr_error sgsr_start_ex(const sgsr_config *config, size_t config_size, sgsr_recorder **out) {
    if(!config || !out)
        return SGSR_ERR_INVALID_ARG;
    if(config_size < SGSR_CONFIG_MIN_SIZE)
        return SGSR_ERR_INVALID_ARG;

    sgsr_config copy;
    memset(&copy, 0, sizeof(copy));
    const size_t copy_size = config_size < sizeof(copy) ? config_size : sizeof(copy);
    memcpy(&copy, config, copy_size);
    return sgsr_start_internal(&copy, out);
}

sgsr_error sgsr_start(const sgsr_config *config, sgsr_recorder **out) {
    return sgsr_start_ex(config, sizeof(sgsr_config), out);
}

static void sgsr_free_handle(sgsr_recorder *r) {
    if(!r)
        return;
    r->magic = 0;
    sgsr_teardown(r);
    pthread_mutex_destroy(&r->vu_mutex);
    pthread_mutex_destroy(&r->screenshot_mutex);
    pthread_mutex_destroy(&r->save_path_mutex);
    pthread_mutex_destroy(&r->ctrl_mutex);
    free(r->container);
    free(r->filename);
    free(r->replay_dir);
    free(r->capture_str);
    free(r->portal_token_path);
    if(r->audio_strs) {
        for(int i = 0; i < r->num_audio_strs; ++i)
            free(r->audio_strs[i]);
        free(r->audio_strs);
    }
    free(r);
    atomic_store(&g_sgsr_engine_active, 0);
}

sgsr_error sgsr_stop(sgsr_recorder *r) {
    if(!r) return SGSR_ERR_INVALID_ARG;
    if(sgsr_reject_from_callback()) return SGSR_ERR_INVALID_ARG;

    sgsr_recorder *h = sgsr_handle_acquire(r);
    if(!h) return SGSR_ERR_NOT_RUNNING; /* already stopped or stale */

    int expected = 0;
    if(!atomic_compare_exchange_strong(&h->closing, &expected, 1)) {
        sgsr_handle_release(h);
        return SGSR_ERR_NOT_RUNNING; /* idempotent stop */
    }

    /* No new calls can acquire the handle now. */
    sgsr_registry_remove(h);
    atomic_store(&h->stopping, 1);
    atomic_store(&h->shot_running, 0);

    if(h->thread_started && h->rec)
        gsr_recorder_stop(h->rec);
    atomic_store(&h->state, SGSR_STATE_STOPPED);

    /* Wait for calls that entered before closing to leave. They hold a ref. */
    for(int waited_ms = 0; atomic_load(&h->refcount) > 1 && waited_ms < 30000; ++waited_ms)
        usleep(1000);

    /* Drop our ref: the last release tears the handle down exactly once. */
    sgsr_handle_release(h);
    return SGSR_OK;
}

sgsr_error sgsr_pause(sgsr_recorder *r) {
    if(!r) return SGSR_ERR_INVALID_ARG;
    if(sgsr_reject_from_callback()) return SGSR_ERR_INVALID_ARG;
    sgsr_recorder *h = sgsr_handle_acquire(r);
    if(!h) return SGSR_ERR_NOT_RUNNING;
    sgsr_error result = SGSR_OK;
    pthread_mutex_lock(&h->ctrl_mutex);
    if(atomic_load(&h->state) != SGSR_STATE_RECORDING || !h->rec) {
        result = SGSR_ERR_NOT_RUNNING;
    } else {
        gsr_recorder_set_paused(h->rec, true);
        atomic_store(&h->state, SGSR_STATE_PAUSED);
    }
    pthread_mutex_unlock(&h->ctrl_mutex);
    if(result == SGSR_OK)
        emit_event(h, SGSR_EVENT_PAUSED, 0, 0.0, NULL);
    sgsr_handle_release(h);
    return result;
}

sgsr_error sgsr_resume(sgsr_recorder *r) {
    if(!r) return SGSR_ERR_INVALID_ARG;
    if(sgsr_reject_from_callback()) return SGSR_ERR_INVALID_ARG;
    sgsr_recorder *h = sgsr_handle_acquire(r);
    if(!h) return SGSR_ERR_NOT_RUNNING;
    sgsr_error result = SGSR_OK;
    pthread_mutex_lock(&h->ctrl_mutex);
    if(atomic_load(&h->state) != SGSR_STATE_PAUSED || !h->rec) {
        result = SGSR_ERR_NOT_RUNNING;
    } else {
        gsr_recorder_set_paused(h->rec, false);
        atomic_store(&h->state, SGSR_STATE_RECORDING);
    }
    pthread_mutex_unlock(&h->ctrl_mutex);
    if(result == SGSR_OK)
        emit_event(h, SGSR_EVENT_RESUMED, 0, 0.0, NULL);
    sgsr_handle_release(h);
    return result;
}

sgsr_error sgsr_save_replay_seconds(sgsr_recorder *r, int seconds, const char *path) {
    if(!r || !path || !path[0]) return SGSR_ERR_INVALID_ARG;
    if(strlen(path) >= PATH_MAX) return SGSR_ERR_INVALID_ARG;
    if(sgsr_reject_from_callback()) return SGSR_ERR_INVALID_ARG;
    sgsr_recorder *h = sgsr_handle_acquire(r);
    if(!h) return SGSR_ERR_NOT_RUNNING;

    sgsr_error result = SGSR_OK;
    pthread_mutex_lock(&h->ctrl_mutex);
    if(atomic_load(&h->state) == SGSR_STATE_STOPPED || !h->rec) {
        result = SGSR_ERR_NOT_RUNNING;
    } else if(!h->settings.is_replaying) {
        result = SGSR_ERR_UNSUPPORTED;
    } else {
        pthread_mutex_lock(&h->save_path_mutex);
        if(h->num_pending_saves >= SGSR_MAX_PENDING_SAVES) {
            result = SGSR_ERR_GENERIC;
        } else {
            int idx = h->num_pending_saves++;
            h->pending_saves[idx].request_id = atomic_fetch_add(&h->next_save_request_id, 1);
            snprintf(h->pending_saves[idx].path, sizeof(h->pending_saves[idx].path), "%s", path);
        }
        pthread_mutex_unlock(&h->save_path_mutex);
        if(result == SGSR_OK) {
            gsr_recorder_save_replay(h->rec, seconds <= 0 ? GSR_SAVE_REPLAY_SECONDS_FULL : seconds,
                                     GSR_RESTART_REPLAY_USE_OPTION);
        }
    }
    pthread_mutex_unlock(&h->ctrl_mutex);
    sgsr_handle_release(h);
    return result;
}

sgsr_error sgsr_save_replay(sgsr_recorder *r, const char *path) {
    return sgsr_save_replay_seconds(r, 0, path);
}

sgsr_error sgsr_screenshot(sgsr_recorder *r, const char *path) {
    if(!r || !path || !path[0]) return SGSR_ERR_INVALID_ARG;
    if(strlen(path) >= PATH_MAX) return SGSR_ERR_INVALID_ARG;
    if(sgsr_reject_from_callback()) return SGSR_ERR_INVALID_ARG;
    sgsr_recorder *h = sgsr_handle_acquire(r);
    if(!h) return SGSR_ERR_NOT_RUNNING;
    if(atomic_load(&h->state) == SGSR_STATE_STOPPED || !h->rec) {
        sgsr_handle_release(h);
        return SGSR_ERR_NOT_RUNNING;
    }

    /* Serialize screenshots against each other. Do NOT hold ctrl_mutex while
       waiting for a frame: the recorder thread may need it, and stop() must
       not be blocked behind a capture. The handle ref keeps |h| alive. */
    pthread_mutex_lock(&h->screenshot_mutex);
    atomic_store(&h->shot_running, 1);
    gsr_recorder_settings shot_settings = h->settings;
    shot_settings.filename = path;
    gsr_screenshot_params params;
    memset(&params, 0, sizeof(params));
    params.settings = &shot_settings;
    params.egl = &h->windowing.egl;
    params.window = h->windowing.window;
    params.capture_deps = &h->capture_deps;
    params.capture_sources = &h->capture_sources;
    params.image_format = GSR_IMAGE_FORMAT_JPEG;
    params.timeout_ms = 5000; /* bounded: capture may never deliver a frame */
    params.running = &h->shot_running;
    get_image_format_from_filename(path, &params.image_format);
    int ret = gsr_screenshot_take(&params);
    atomic_store(&h->shot_running, 0);
    pthread_mutex_unlock(&h->screenshot_mutex);
    sgsr_handle_release(h);
    return ret == GSR_ERROR_OK ? SGSR_OK : map_gsr_error(ret);
}

sgsr_error sgsr_set_volumes(sgsr_recorder *r, int mic, int system, int app) {
    if(!r) return SGSR_ERR_INVALID_ARG;
    if(mic < 0 || mic > 200 || system < 0 || system > 200 || app < 0 || app > 200)
        return SGSR_ERR_INVALID_ARG;
    if(sgsr_reject_from_callback()) return SGSR_ERR_INVALID_ARG;
    sgsr_recorder *h = sgsr_handle_acquire(r);
    if(!h) return SGSR_ERR_NOT_RUNNING;
    /* Recording only: effective gain update; never the OS mixer. */
    pthread_mutex_lock(&h->ctrl_mutex);
    atomic_store(&h->mic_volume_percent, mic);
    atomic_store(&h->system_volume_percent, system);
    atomic_store(&h->app_volume_percent, app);
    if(h->rec)
        gsr_recorder_set_volumes(h->rec, mic, system, app);
    pthread_mutex_unlock(&h->ctrl_mutex);
    sgsr_handle_release(h);
    return SGSR_OK;
}

static void sgsr_update_bus_channel(float level, float *rms, float *peak_hold,
                                    int64_t *hold_timestamp_ms, int64_t now_ms,
                                    float *out_peak, float *out_rms, float *out_hold) {
    if(!(level > 0.0f))
        level = 0.0f;
    else if(level > 2.0f)
        level = 2.0f;

    /* Exponential moving RMS estimate and 1500ms peak-hold decay. */
    *rms = *rms * 0.85f + level * 0.15f;
    if(*rms > level)
        *rms = level;

    if(level >= *peak_hold || (now_ms - *hold_timestamp_ms) > SOURIS_VU_PEAK_HOLD_MS) {
        *peak_hold = level;
        *hold_timestamp_ms = now_ms;
    } else if(*peak_hold > level) {
        *peak_hold = fmaxf(level, *peak_hold * 0.98f);
    }

    *out_peak = level;
    *out_rms = *rms;
    *out_hold = *peak_hold;
}

static void sgsr_update_bus_vu(sgsr_bus_vu_state *st, bool active, float level_l, float level_r,
                               int64_t now_ms, sgsr_channel_levels *out) {
    if(!active) {
        st->rms_l *= 0.8f;
        st->rms_r *= 0.8f;
        if(st->rms_l < 0.0001f) st->rms_l = 0.0f;
        if(st->rms_r < 0.0001f) st->rms_r = 0.0f;
        st->peak_hold_l = 0.0f;
        st->peak_hold_r = 0.0f;
        memset(out, 0, sizeof(*out));
        return;
    }

    sgsr_update_bus_channel(level_l, &st->rms_l, &st->peak_hold_l, &st->hold_timestamp_l_ms,
                            now_ms, &out->peak_l, &out->rms_l, &out->peak_hold_l);
    sgsr_update_bus_channel(level_r, &st->rms_r, &st->peak_hold_r, &st->hold_timestamp_r_ms,
                            now_ms, &out->peak_r, &out->rms_r, &out->peak_hold_r);

    bool clipping = (out->peak_l >= SOURIS_VU_CLIP_LINEAR) || (out->peak_r >= SOURIS_VU_CLIP_LINEAR);
    if(clipping)
        st->clip_timestamp_ms = now_ms;
    else if(st->clip_timestamp_ms > 0 && (now_ms - st->clip_timestamp_ms) < SOURIS_VU_PEAK_HOLD_MS)
        clipping = true;

    out->clip_l = clipping ? 1 : 0;
    out->clip_r = clipping ? 1 : 0;
}

sgsr_error sgsr_get_audio_levels(sgsr_recorder *r, sgsr_audio_levels *levels) {
    if(!r || !levels) return SGSR_ERR_INVALID_ARG;
    memset(levels, 0, sizeof(*levels));
    if(sgsr_reject_from_callback()) return SGSR_ERR_INVALID_ARG;
    sgsr_recorder *h = sgsr_handle_acquire(r);
    if(!h) return SGSR_ERR_NOT_RUNNING;

    float mic_l = 0.0f, mic_r = 0.0f;
    float system_l = 0.0f, system_r = 0.0f;
    float app_l = 0.0f, app_r = 0.0f;
    pthread_mutex_lock(&h->ctrl_mutex);
    if(h->rec && atomic_load(&h->state) == SGSR_STATE_RECORDING) {
        gsr_recorder_get_bus_levels(h->rec, &mic_l, &mic_r, &system_l, &system_r, &app_l, &app_r);
    }
    pthread_mutex_unlock(&h->ctrl_mutex);

    const int64_t now_ms = sgsr_now_ms();

    pthread_mutex_lock(&h->vu_mutex);
    sgsr_update_bus_vu(&h->mic_vu, h->has_mic_bus, mic_l, mic_r, now_ms, &levels->mic);
    sgsr_update_bus_vu(&h->system_vu, h->has_system_bus, system_l, system_r, now_ms, &levels->system);
    sgsr_update_bus_vu(&h->app_vu, h->has_app_bus, app_l, app_r, now_ms, &levels->app);
    pthread_mutex_unlock(&h->vu_mutex);

    sgsr_handle_release(h);
    return SGSR_OK;
}

typedef enum {
    SGSR_REPLAY_START,
    SGSR_REPLAY_STOP,
    SGSR_REPLAY_TOGGLE,
} sgsr_replay_control_op;

static sgsr_error sgsr_replay_control(sgsr_recorder *r, sgsr_replay_control_op op) {
    if(!r) return SGSR_ERR_INVALID_ARG;
    if(sgsr_reject_from_callback()) return SGSR_ERR_INVALID_ARG;
    sgsr_recorder *h = sgsr_handle_acquire(r);
    if(!h) return SGSR_ERR_NOT_RUNNING;
    sgsr_error result = SGSR_OK;
    pthread_mutex_lock(&h->ctrl_mutex);
    if(atomic_load(&h->state) == SGSR_STATE_STOPPED || !h->rec) {
        result = SGSR_ERR_NOT_RUNNING;
    } else if(!h->settings.is_replaying) {
        result = SGSR_ERR_UNSUPPORTED;
    } else {
        switch(op) {
            case SGSR_REPLAY_START:  gsr_recorder_start_replay_recording(h->rec); break;
            case SGSR_REPLAY_STOP:   gsr_recorder_stop_replay_recording(h->rec); break;
            case SGSR_REPLAY_TOGGLE: gsr_recorder_toggle_replay_recording(h->rec); break;
        }
    }
    pthread_mutex_unlock(&h->ctrl_mutex);
    sgsr_handle_release(h);
    return result;
}

sgsr_error sgsr_start_replay_recording(sgsr_recorder *r) {
    return sgsr_replay_control(r, SGSR_REPLAY_START);
}

sgsr_error sgsr_stop_replay_recording(sgsr_recorder *r) {
    return sgsr_replay_control(r, SGSR_REPLAY_STOP);
}

sgsr_error sgsr_toggle_replay_recording(sgsr_recorder *r) {
    return sgsr_replay_control(r, SGSR_REPLAY_TOGGLE);
}

static const char* sgsr_gpu_vendor_str(gsr_gpu_vendor vendor) {
    switch(vendor) {
        case GSR_GPU_VENDOR_AMD:      return "amd";
        case GSR_GPU_VENDOR_INTEL:    return "intel";
        case GSR_GPU_VENDOR_NVIDIA:   return "nvidia";
        case GSR_GPU_VENDOR_BROADCOM: return "broadcom";
        case GSR_GPU_VENDOR_APPLE:    return "apple";
        default:                      return "unknown";
    }
}

#ifndef _WIN32
static void sgsr_probe_drm_sysfs(const char **out_vendor, char *card_path, size_t card_path_sz) {
    DIR *d = opendir("/sys/class/drm");
    if(!d) return;
    struct dirent *ent;
    while((ent = readdir(d)) != NULL) {
        if(strncmp(ent->d_name, "card", 4) != 0 || strchr(ent->d_name, '-') != NULL)
            continue;
        char vpath[512];
        snprintf(vpath, sizeof(vpath), "/sys/class/drm/%s/device/vendor", ent->d_name);
        FILE *f = fopen(vpath, "r");
        if(!f) continue;
        char buf[64] = {0};
        if(fgets(buf, sizeof(buf), f)) {
            unsigned long vid = strtoul(buf, NULL, 16);
            if(vid == 0x10de) *out_vendor = "nvidia";
            else if(vid == 0x1002 || vid == 0x1022) *out_vendor = "amd";
            else if(vid == 0x8086) *out_vendor = "intel";
            if(card_path && card_path_sz > 0 && !card_path[0])
                snprintf(card_path, card_path_sz, "/dev/dri/%s", ent->d_name);
        }
        fclose(f);
        if(strcmp(*out_vendor, "unknown") != 0)
            break;
    }
    closedir(d);
}
#endif

sgsr_error sgsr_query_info(char *buf, size_t buf_size) {
    if(!buf || buf_size == 0) return SGSR_ERR_INVALID_ARG;
#ifdef _WIN32
    const char *vendor = "unknown";
    char card_path[128] = "\\\\.\\DISPLAY1";
    char adapter_name[256] = "";

    DISPLAY_DEVICEA dd;
    memset(&dd, 0, sizeof(dd));
    dd.cb = sizeof(dd);
    if(EnumDisplayDevicesA(NULL, 0, &dd, 0) && dd.DeviceName[0]) {
        snprintf(card_path, sizeof(card_path), "%s", dd.DeviceName);
    }

#ifdef SGSR_HAVE_DXGI
    IDXGIFactory1 *factory = NULL;
    if(SUCCEEDED(CreateDXGIFactory1(&IID_IDXGIFactory1, (void**)&factory)) && factory) {
        IDXGIAdapter1 *adapter = NULL;
        if(SUCCEEDED(IDXGIFactory1_EnumAdapters1(factory, 0, &adapter)) && adapter) {
            DXGI_ADAPTER_DESC1 desc;
            if(SUCCEEDED(IDXGIAdapter1_GetDesc1(adapter, &desc))) {
                if(desc.VendorId == 0x10DE) vendor = "nvidia";
                else if(desc.VendorId == 0x1002 || desc.VendorId == 0x1022) vendor = "amd";
                else if(desc.VendorId == 0x8086) vendor = "intel";
                WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, adapter_name, (int)sizeof(adapter_name), NULL, NULL);
            }
            IDXGIAdapter1_Release(adapter);
        }
        IDXGIFactory1_Release(factory);
    }
#endif

    snprintf(buf, buf_size,
        "section=system_info\n"
        "display_server|win32\n"
        "supports_app_audio|yes\n"
        "is_steam_deck|no\n"
        "gsr_version|%s\n"
        "api_version|%d\n"
        "section=gpu_info\n"
        "vendor|%s\n"
        "card_path|%s\n"
        "%s%s%s",
        sgsr_version(), SGSR_API_VERSION,
        vendor, card_path,
        adapter_name[0] ? "adapter|" : "",
        adapter_name[0] ? adapter_name : "",
        adapter_name[0] ? "\n" : "");
#else
    bool wayland = getenv("WAYLAND_DISPLAY") != NULL;
    bool is_steam_deck = false;
    const char *vendor = "unknown";
    char card_path[256] = "";

    gsr_windowing windowing;
    gsr_windowing_params wp;
    memset(&windowing, 0, sizeof(windowing));
    memset(&wp, 0, sizeof(wp));
    wp.monitor_capture = true;
    if(gsr_windowing_init(&windowing, &wp) == GSR_ERROR_OK) {
        wayland = gsr_windowing_is_wayland(&windowing) || wayland;
        if(gsr_windowing_load_egl(&windowing, &wp) == GSR_ERROR_OK) {
            vendor = sgsr_gpu_vendor_str(windowing.egl.gpu_info.vendor);
            is_steam_deck = windowing.egl.gpu_info.is_steam_deck;
            if(windowing.egl.card_path[0])
                snprintf(card_path, sizeof(card_path), "%s", windowing.egl.card_path);
        }
        gsr_windowing_deinit(&windowing);
    }

    if(strcmp(vendor, "unknown") == 0)
        sgsr_probe_drm_sysfs(&vendor, card_path, sizeof(card_path));

    bool supports_app_audio = false;
#ifdef GSR_APP_AUDIO
    supports_app_audio = pulseaudio_server_is_pipewire();
#endif

    const char *disp = wayland ? "wayland" : (getenv("DISPLAY") ? "x11" : "drm");
    snprintf(buf, buf_size,
        "section=system_info\n"
        "display_server|%s\n"
        "supports_app_audio|%s\n"
        "is_steam_deck|%s\n"
        "gsr_version|%s\n"
        "api_version|%d\n"
        "section=gpu_info\n"
        "vendor|%s\n"
        "%s%s%s",
        disp,
        supports_app_audio ? "yes" : "no",
        is_steam_deck ? "yes" : "no",
        sgsr_version(), SGSR_API_VERSION,
        vendor,
        card_path[0] ? "card_path|" : "",
        card_path[0] ? card_path : "",
        card_path[0] ? "\n" : "");
#endif
    return SGSR_OK;
}

const char* sgsr_strerror(sgsr_error e) {
    switch(e) {
        case SGSR_OK: return "ok";
        case SGSR_ERR_GENERIC: return "generic error";
        case SGSR_ERR_INVALID_ARG: return "invalid argument";
        case SGSR_ERR_UNSUPPORTED: return "unsupported";
        case SGSR_ERR_NO_DEVICE: return "no device";
        case SGSR_ERR_ALREADY_RUNNING: return "already running";
        case SGSR_ERR_NOT_RUNNING: return "not running";
        default: return "unknown";
    }
}
