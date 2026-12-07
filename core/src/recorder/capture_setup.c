#include "../../include/recorder/capture_setup.h"
#include "../../include/recorder/error.h"
#include "../../include/recorder/windowing.h"
#include "../../include/recorder/video_codec.h"
#ifndef _WIN32
#include "../../include/capture/kms.h"
#include "../../include/capture/v4l2.h"
#endif
#ifdef GSR_PORTAL
#include "../../include/capture/portal.h"
#endif
#include "../../include/args_parser.h"
#include "../../include/utils.h"
#include "../../include/window/window.h"
#include "../../include/log.h"
#ifdef _WIN32
#include "../../include/capture/win_capture.h"
#include <windows.h>
#endif

#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#ifndef _WIN32
#include <unistd.h>
#endif

typedef struct {
    const gsr_window *window;
} monitor_output_callback_userdata;

typedef struct {
    char *output_name;
} first_output_callback_userdata;

typedef struct {
    vec2i position;
    char *output_name;
    vec2i monitor_pos;
    vec2i monitor_size;
    double monitor_scale_inverted;
} monitor_by_position_callback_userdata;

static void monitor_output_callback_print(const gsr_monitor *monitor, void *userdata) {
    const monitor_output_callback_userdata *options = userdata;
    vec2i monitor_position = monitor->pos;
    vec2i monitor_size = monitor->size;
    if(gsr_window_get_display_server(options->window) == GSR_DISPLAY_SERVER_WAYLAND) {
        gsr_monitor_rotation monitor_rotation = GSR_MONITOR_ROT_0;
        drm_monitor_get_display_server_data(options->window, monitor, &monitor_rotation, &monitor_position);
        if(monitor_rotation == GSR_MONITOR_ROT_90 || monitor_rotation == GSR_MONITOR_ROT_270) {
            const int tmp = monitor_size.x;
            monitor_size.x = monitor_size.y;
            monitor_size.y = tmp;
        }
    }
    fprintf(stderr, "  \"%.*s\"    (%dx%d+%d+%d)\n", monitor->name_len, monitor->name, monitor_size.x, monitor_size.y, monitor_position.x, monitor_position.y);
}

static void monitor_output_callback_print_region(const gsr_monitor *monitor, void *userdata) {
    (void)userdata;
    const vec2i monitor_position = monitor->logical_pos;
    const vec2i monitor_size = monitor->logical_size;
    fprintf(stderr, "  \"%.*s\"    (%dx%d+%d+%d)\n", monitor->name_len, monitor->name, monitor_size.x, monitor_size.y, monitor_position.x, monitor_position.y);
}

static void get_first_output_callback(const gsr_monitor *monitor, void *userdata) {
    first_output_callback_userdata *data = userdata;
    if(!data->output_name)
        data->output_name = strdup(monitor->name);
}

static void get_monitor_by_position_callback(const gsr_monitor *monitor, void *userdata) {
    monitor_by_position_callback_userdata *data = userdata;

    const vec2i monitor_position = monitor->logical_pos;
    const vec2i monitor_size = monitor->size;
    const vec2i monitor_logical_size = monitor->logical_size;

    if(!data->output_name && data->position.x >= monitor_position.x && data->position.x <= monitor_position.x + monitor_logical_size.x
        && data->position.y >= monitor_position.y && data->position.y <= monitor_position.y + monitor_logical_size.y)
    {
        data->output_name = strdup(monitor->name);
        data->monitor_pos = monitor_position;
        data->monitor_size = monitor_size;
        data->monitor_scale_inverted = (double)monitor_size.x / (double)monitor_logical_size.x;
    }
}

void gsr_capture_deps_init(gsr_capture_deps *self) {
    memset(self, 0, sizeof(*self));
}

void gsr_capture_deps_init_cursor(gsr_capture_deps *self, gsr_egl *egl, bool record_cursor) {
    (void)self;
    (void)egl;
    (void)record_cursor;
}

void gsr_capture_deps_deinit(gsr_capture_deps *self) {
#ifndef _WIN32
    if(self->kms_client_initialized) {
        gsr_capture_deps_cleanup_kms_fds(self);
        gsr_kms_client_deinit(&self->kms_client);
        self->kms_client_initialized = false;
    }

    gsr_kde_night_light_destroy(self->kde_night_light);
    self->kde_night_light = NULL;
    self->kde_night_light_initialized = false;
#else
    (void)self;
#endif
}

void gsr_capture_deps_cleanup_kms_fds(gsr_capture_deps *self) {
#ifndef _WIN32
    for(int i = 0; i < self->kms_response.num_items; ++i) {
        for(int j = 0; j < self->kms_response.items[i].num_dma_bufs; ++j) {
            gsr_kms_response_dma_buf *dma_buf = &self->kms_response.items[i].dma_buf[j];
            if(dma_buf->fd > 0) {
                close(dma_buf->fd);
                dma_buf->fd = 0;
            }
        }
        self->kms_response.items[i].num_dma_bufs = 0;
    }
    self->kms_response.num_items = 0;
#else
    (void)self;
#endif
}

void gsr_capture_deps_update_kms(gsr_capture_deps *self) {
#ifndef _WIN32
    if(!self->kms_client_initialized)
        return;

    if(gsr_kms_client_get_kms(&self->kms_client, &self->kms_response) != 0)
        gsr_log(GSR_LOG_LEVEL_ERROR, "failed to get kms, error: %d (%s)", self->kms_response.result, self->kms_response.err_msg);
#else
    (void)self;
#endif
}

/* Used together with a NULL card path to list the monitors of every gpu */
static gsr_connection_type monitor_connection_type(const gsr_window *window) {
    (void)window;
    return GSR_CONNECTION_DRM;
}

static bool get_first_monitor(const gsr_window *window, char *output_name, size_t output_name_size) {
    first_output_callback_userdata data;
    data.output_name = NULL;
    for_each_active_monitor_output(window, NULL, monitor_connection_type(window), get_first_output_callback, &data);

    output_name[0] = '\0';
    if(data.output_name) {
        snprintf(output_name, output_name_size, "%s", data.output_name);
        free(data.output_name);
    }
    return output_name[0] != '\0';
}

static int validate_monitor_get_valid(const gsr_egl *egl, const char *window, char *output_name, size_t output_name_size) {
    const gsr_connection_type connection_type = monitor_connection_type(egl->window);
    const bool capture_use_drm = monitor_capture_use_drm(egl->window, egl->gpu_info.vendor);

    snprintf(output_name, output_name_size, "%s", window);
    if(strcmp(output_name, "screen") == 0) {
        if(!get_first_monitor(egl->window, output_name, output_name_size)) {
            gsr_log(GSR_LOG_LEVEL_ERROR, "no usable output found");
            return GSR_ERROR_MONITOR_NOT_FOUND;
        }
    } else if(capture_use_drm || (strcmp(output_name, "screen-direct") != 0 && strcmp(output_name, "screen-direct-force") != 0)) {
        gsr_monitor gmon;
        if(!get_monitor_by_name(egl->window, NULL, connection_type, output_name, &gmon)) {
            gsr_log(GSR_LOG_LEVEL_ERROR, "display \"%s\" not found, expected one of:", output_name);
            fprintf(stderr, "  \"screen\"\n");
            if(!capture_use_drm)
                fprintf(stderr, "  \"screen-direct\"\n");

            monitor_output_callback_userdata userdata;
            userdata.window = egl->window;
            for_each_active_monitor_output(egl->window, NULL, connection_type, monitor_output_callback_print, &userdata);
            return GSR_ERROR_MONITOR_NOT_FOUND;
        }
    }

    return GSR_ERROR_OK;
}

/* The region is in display server coordinates, so the display server monitor list is used instead of the drm monitor list */
static gsr_connection_type region_connection_type(const gsr_window *window) {
    (void)window;
    return GSR_CONNECTION_WAYLAND;
}

static bool get_monitor_by_region_center(const gsr_window *window, vec2i region_position, vec2i region_size, char *output_name, size_t output_name_size, vec2i *monitor_pos, vec2i *monitor_size, double *monitor_scale_inverted) {
    monitor_by_position_callback_userdata data;
    data.position = (vec2i){ region_position.x + region_size.x / 2, region_position.y + region_size.y / 2 };
    data.output_name = NULL;
    data.monitor_pos = (vec2i){0, 0};
    data.monitor_size = (vec2i){0, 0};
    data.monitor_scale_inverted = 1.0;
    for_each_active_monitor_output(window, NULL, region_connection_type(window), get_monitor_by_position_callback, &data);

    output_name[0] = '\0';
    if(data.output_name) {
        snprintf(output_name, output_name_size, "%s", data.output_name);
        free(data.output_name);
    }
    *monitor_pos = data.monitor_pos;
    *monitor_size = data.monitor_size;
    *monitor_scale_inverted = data.monitor_scale_inverted;
    return output_name[0] != '\0';
}

static int region_get_data(gsr_egl *egl, vec2i *region_size, vec2i *region_position, char *output_name, size_t output_name_size) {
    vec2i monitor_pos = {0, 0};
    vec2i monitor_size = {0, 0};
    double monitor_scale_inverted = 1.0;
    if(!get_monitor_by_region_center(egl->window, *region_position, *region_size, output_name, output_name_size, &monitor_pos, &monitor_size, &monitor_scale_inverted)) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "the region %dx%d+%d+%d doesn't match any monitor. Available monitors and their regions:", region_size->x, region_size->y, region_position->x, region_position->y);
        for_each_active_monitor_output(egl->window, NULL, region_connection_type(egl->window), monitor_output_callback_print_region, NULL);
        return GSR_ERROR_MONITOR_NOT_FOUND;
    }

    /* Capture whole monitor when region size is set to 0x0 */
    if(region_size->x == 0 && region_size->y == 0) {
        region_position->x = 0;
        region_position->y = 0;
    } else {
        region_position->x -= monitor_pos.x;
        region_position->y -= monitor_pos.y;
        /* Match drm plane coordinate space (1x scaling) to display server coordinate space (which may have scaling set by user) */
        region_position->x *= monitor_scale_inverted;
        region_position->y *= monitor_scale_inverted;

        region_size->x *= monitor_scale_inverted;
        region_size->y *= monitor_scale_inverted;
    }

    return GSR_ERROR_OK;
}

static bool capture_source_get_monitor_name(const gsr_capture_source *capture_source, const gsr_window *window, char *monitor_name, size_t monitor_name_size) {
    switch(capture_source->type) {
        case GSR_CAPTURE_SOURCE_TYPE_MONITOR: {
            if(strcmp(capture_source->name, "screen") == 0)
                return get_first_monitor(window, monitor_name, monitor_name_size);

            /* Nvfbc captures the whole x11 screen instead of a monitor connected to a drm card */
            if(strcmp(capture_source->name, "screen-direct") == 0 || strcmp(capture_source->name, "screen-direct-force") == 0)
                return false;

            snprintf(monitor_name, monitor_name_size, "%s", capture_source->name);
            return true;
        }
        case GSR_CAPTURE_SOURCE_TYPE_REGION: {
            vec2i monitor_pos = {0, 0};
            vec2i monitor_size = {0, 0};
            double monitor_scale_inverted = 1.0;
            return get_monitor_by_region_center(window, capture_source->region_pos, capture_source->region_size, monitor_name, monitor_name_size, &monitor_pos, &monitor_size, &monitor_scale_inverted);
        }
        default:
            return false;
    }
}

/* TODO: Support capturing monitors that are connected to different gpus at the same time. That requires sharing gpu buffers between gpus */
bool gsr_capture_sources_get_monitor_to_capture(const gsr_capture_sources *self, const gsr_window *window, char *monitor_name, size_t monitor_name_size) {
    monitor_name[0] = '\0';
    char card_path[GSR_DRI_CARD_PATH_MAX_SIZE];
    card_path[0] = '\0';

    for(size_t i = 0; i < self->num_items; ++i) {
        char name[GSR_CAPTURE_SOURCE_NAME_MAX_SIZE];
        if(!capture_source_get_monitor_name(&self->items[i], window, name, sizeof(name)))
            continue;

        if(monitor_name[0] == '\0') {
            snprintf(monitor_name, monitor_name_size, "%s", name);
            gsr_get_monitor_card_path(window, name, card_path);
            continue;
        }

        char other_card_path[GSR_DRI_CARD_PATH_MAX_SIZE];
        if(gsr_get_monitor_card_path(window, name, other_card_path) && strcmp(other_card_path, card_path) != 0)
            gsr_log(GSR_LOG_LEVEL_WARNING, "the monitor \"%s\" is connected to %s and the monitor \"%s\" is connected to %s. Capturing monitors that are connected to different gpus at the same time is not supported and the capture of \"%s\" will most likely fail", monitor_name, card_path, name, other_card_path, name);
    }

    return monitor_name[0] != '\0';
}

#ifndef _WIN32
static gsr_capture* create_monitor_capture(const gsr_recorder_settings *settings, gsr_egl *egl, gsr_capture_deps *deps, const gsr_capture_source *capture_source, bool prefer_ximage, int *error) {
    (void)prefer_ximage;
    *error = GSR_ERROR_OK;

    if(monitor_capture_use_drm(egl->window, egl->gpu_info.vendor)) {
        if(!deps->kms_client_initialized) {
            deps->kms_client_initialized = true;
            const char *kms_card_path = egl->kms_card_path[0] != '\0' ? egl->kms_card_path : egl->card_path;
            const int kms_init_res = gsr_kms_client_init(&deps->kms_client, kms_card_path);
            if(kms_init_res != 0) {
                *error = kms_init_res < 0 ? GSR_ERROR_GENERIC : -kms_init_res;
                return NULL;
            }
        }

        if(!deps->kde_night_light_initialized && gsr_window_get_display_server(egl->window) == GSR_DISPLAY_SERVER_WAYLAND) {
            deps->kde_night_light_initialized = true;
            deps->kde_night_light = gsr_kde_night_light_create();
        }

        gsr_capture_kms_params kms_params;
        memset(&kms_params, 0, sizeof(kms_params));
        kms_params.egl = egl;
        kms_params.kms_card_path = egl->kms_card_path[0] != '\0' ? egl->kms_card_path : egl->card_path;
        kms_params.kms_response = &deps->kms_response;
        kms_params.kde_night_light = deps->kde_night_light;
        kms_params.display_to_capture = capture_source->name;
        kms_params.record_cursor = settings->record_cursor;
        kms_params.hdr = video_codec_is_hdr(settings->video_codec);
        kms_params.fps = settings->fps;
        kms_params.output_resolution = settings->output_resolution;
        kms_params.region_size = capture_source->region_size;
        kms_params.region_position = capture_source->region_pos;
        return gsr_capture_kms_create(&kms_params);
    }

    *error = GSR_ERROR_UNSUPPORTED;
    return NULL;
}
#endif /* _WIN32 */

#ifdef _WIN32
typedef struct {
    const char *name;
    int want_index;              /* enumeration index, -1 when unused */
    int want_display_index;      /* 0-based "\\\\.\\DISPLAY<n>" index, -1 when unused */
    bool want_primary;
    bool want_device;
    char device[64];
    int seen;
    bool found;
    int index;
    RECT rect;
    bool have_first;
    int first_index;
    RECT first_rect;
} win32_monitor_lookup;

static int win32_display_index_from_device(const char *device) {
    if (!device)
        return -1;
    const char *digits = device;
    while (*digits && (*digits < '0' || *digits > '9'))
        ++digits;
    if (!*digits)
        return -1;
    const int display_number = atoi(digits);
    return display_number > 0 ? display_number - 1 : -1;
}

static BOOL CALLBACK win32_monitor_lookup_cb(HMONITOR hMonitor, HDC hdcMonitor, LPRECT lprcMonitor, LPARAM dwData) {
    (void)hdcMonitor;
    (void)lprcMonitor;
    win32_monitor_lookup *lookup = (win32_monitor_lookup*)dwData;

    MONITORINFOEXA mi;
    memset(&mi, 0, sizeof(mi));
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoA(hMonitor, (LPMONITORINFO)&mi))
        return TRUE;

    const bool is_primary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
    if (!lookup->have_first) {
        lookup->have_first = true;
        lookup->first_index = lookup->seen;
        lookup->first_rect = mi.rcMonitor;
    }

    bool matches = false;
    if (lookup->want_primary)
        matches = is_primary;
    else if (lookup->want_device)
        matches = lstrcmpiA(mi.szDevice, lookup->device) == 0;
    else if (lookup->want_display_index >= 0)
        matches = win32_display_index_from_device(mi.szDevice) == lookup->want_display_index;
    else if (lookup->want_index >= 0)
        matches = lookup->seen == lookup->want_index;

    if (matches) {
        lookup->found = true;
        lookup->index = lookup->seen;
        lookup->rect = mi.rcMonitor;
        return FALSE;
    }

    ++lookup->seen;
    return TRUE;
}

/* Resolve "screen", "\\\\.\\DISPLAY<n>", "monitor:N" and plain numbers to an
   EnumDisplayMonitors index (the index used by the WGC/DXGI backends). */
static bool win32_resolve_monitor_name(const char *name, int *out_index, RECT *out_rect) {
    win32_monitor_lookup lookup;
    memset(&lookup, 0, sizeof(lookup));
    lookup.want_index = -1;
    lookup.want_display_index = -1;
    lookup.name = name;

    const char *n = name ? name : "";
    bool numeric = false;
    int numeric_index = -1;

    if (n[0] == '\0' || lstrcmpiA(n, "screen") == 0) {
        lookup.want_primary = true;
    } else if (strncmp(n, "monitor:", 8) == 0 && n[8] != '\0') {
        char *endp = NULL;
        const long idx = strtol(n + 8, &endp, 10);
        if (endp != n + 8 && *endp == '\0' && idx >= 0) {
            numeric = true;
            numeric_index = (int)idx;
        }
    } else if (strncmp(n, "\\\\.\\DISPLAY", 11) == 0) {
        lookup.want_device = true;
        snprintf(lookup.device, sizeof(lookup.device), "%s", n);
    } else {
        char *endp = NULL;
        const long idx = strtol(n, &endp, 10);
        if (endp != n && *endp == '\0' && idx >= 0) {
            numeric = true;
            numeric_index = (int)idx;
        } else {
            lookup.want_device = true;
            snprintf(lookup.device, sizeof(lookup.device), "%s", n);
        }
    }

    if (numeric) {
        /* Prefer a monitor whose "\\\\.\\DISPLAY<n>" number matches, since that
           is how win32.c names monitors. Fall back to enumeration index. */
        lookup.want_display_index = numeric_index;
        EnumDisplayMonitors(NULL, NULL, win32_monitor_lookup_cb, (LPARAM)&lookup);
        if (!lookup.found) {
            lookup.want_display_index = -1;
            lookup.want_index = numeric_index;
            lookup.seen = 0;
            EnumDisplayMonitors(NULL, NULL, win32_monitor_lookup_cb, (LPARAM)&lookup);
        }
    } else {
        EnumDisplayMonitors(NULL, NULL, win32_monitor_lookup_cb, (LPARAM)&lookup);
    }

    if (!lookup.found) {
        if (!lookup.have_first)
            return false;
        lookup.index = lookup.first_index;
        lookup.rect = lookup.first_rect;
    }

    if (out_index)
        *out_index = lookup.index;
    if (out_rect)
        *out_rect = lookup.rect;
    return true;
}

typedef struct {
    POINT point;
    int seen;
    bool found;
    int index;
    RECT rect;
    bool have_first;
    int first_index;
    RECT first_rect;
} win32_region_lookup;

static BOOL CALLBACK win32_region_lookup_cb(HMONITOR hMonitor, HDC hdcMonitor, LPRECT lprcMonitor, LPARAM dwData) {
    (void)hdcMonitor;
    (void)lprcMonitor;
    win32_region_lookup *lookup = (win32_region_lookup*)dwData;

    MONITORINFOEXA mi;
    memset(&mi, 0, sizeof(mi));
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoA(hMonitor, (LPMONITORINFO)&mi))
        return TRUE;

    if (!lookup->have_first) {
        lookup->have_first = true;
        lookup->first_index = lookup->seen;
        lookup->first_rect = mi.rcMonitor;
    }

    const RECT r = mi.rcMonitor;
    if (lookup->point.x >= r.left && lookup->point.x < r.right &&
        lookup->point.y >= r.top && lookup->point.y < r.bottom) {
        lookup->found = true;
        lookup->index = lookup->seen;
        lookup->rect = r;
        return FALSE;
    }

    ++lookup->seen;
    return TRUE;
}

static bool win32_resolve_region_monitor(vec2i region_pos, vec2i region_size, int *out_index, RECT *out_rect) {
    win32_region_lookup lookup;
    memset(&lookup, 0, sizeof(lookup));
    lookup.point.x = region_pos.x + region_size.x / 2;
    lookup.point.y = region_pos.y + region_size.y / 2;

    EnumDisplayMonitors(NULL, NULL, win32_region_lookup_cb, (LPARAM)&lookup);
    if (!lookup.found) {
        if (!lookup.have_first)
            return false;
        lookup.index = lookup.first_index;
        lookup.rect = lookup.first_rect;
    }

    if (out_index)
        *out_index = lookup.index;
    if (out_rect)
        *out_rect = lookup.rect;
    return true;
}
#endif /* _WIN32 */

static gsr_capture* create_capture_impl(const gsr_recorder_settings *settings, gsr_egl *egl, gsr_capture_deps *deps, gsr_capture_source *capture_source, bool prefer_ximage, int *error) {
    *error = GSR_ERROR_OK;
    gsr_capture *capture = NULL;

#ifdef _WIN32
    (void)egl;
    (void)deps;
    (void)prefer_ximage;
    souris_win_capture_params win_params;
    memset(&win_params, 0, sizeof(win_params));
    win_params.backend = SOURIS_WIN_CAPTURE_WGC;
    win_params.fps = settings->fps;
    win_params.record_cursor = settings->record_cursor;
    win_params.display_name = capture_source->name;
    win_params.scaler_mode = (int)settings->scaler_mode;
    win_params.cas_sharpness = settings->cas_sharpness;
    win_params.output_resolution = settings->output_resolution;
    win_params.full_range = settings->color_range == GSR_COLOR_RANGE_FULL;
    win_params.ten_bit = video_codec_to_bit_depth(settings->video_codec) == GSR_COLOR_DEPTH_10_BITS;
    win_params.content_mode = settings->framerate_mode == GSR_FRAMERATE_MODE_CONTENT;

    if(capture_source->type == GSR_CAPTURE_SOURCE_TYPE_PORTAL) {
        /* Windows 11: show the native GraphicsCapturePicker dialog and capture
           whichever screen or window the user selects. */
        win_params.use_picker = true;
        win_params.owner_hwnd = 0;
        capture = gsr_capture_win_create(&win_params);
        if(!capture) {
            *error = GSR_ERROR_GENERIC;
            return NULL;
        }
        return capture;
    } else if(capture_source->type == GSR_CAPTURE_SOURCE_TYPE_WINDOW) {
        win_params.hwnd = capture_source->window_id > 0 ? (unsigned long long)capture_source->window_id : 0;
        if(win_params.hwnd == 0 && capture_source->name[0] != '\0') {
            const char *name = capture_source->name;
            while(*name == ' ' || *name == '\t')
                ++name;

            /* Accept decimal HWNDs as well as 0x-prefixed hexadecimal ones. */
            char *endp = NULL;
            unsigned long long parsed = strtoull(name, &endp, 0);
            if(endp != name && *endp == '\0' && parsed != 0)
                win_params.hwnd = parsed;
            else
                win_params.hwnd = (unsigned long long)(uintptr_t)FindWindowA(NULL, capture_source->name);
        }
        if(win_params.hwnd == 0) {
            gsr_log(GSR_LOG_LEVEL_ERROR, "gsr_capture_win: target window '%s' not found", capture_source->name);
            *error = GSR_ERROR_CAPTURE_FAILED;
            return NULL;
        }
        capture = gsr_capture_win_create(&win_params);
        if(!capture) {
            *error = GSR_ERROR_GENERIC;
            return NULL;
        }
        return capture;
    } else if(capture_source->type == GSR_CAPTURE_SOURCE_TYPE_FOCUSED_WINDOW) {
        win_params.hwnd = (unsigned long long)(uintptr_t)GetForegroundWindow();
        if(win_params.hwnd == 0) {
            gsr_log(GSR_LOG_LEVEL_ERROR, "gsr_capture_win: no focused foreground window found");
            *error = GSR_ERROR_CAPTURE_FAILED;
            return NULL;
        }
        capture = gsr_capture_win_create(&win_params);
        if(!capture) {
            *error = GSR_ERROR_GENERIC;
            return NULL;
        }
        return capture;
    } else if(capture_source->type == GSR_CAPTURE_SOURCE_TYPE_MONITOR || capture_source->type == GSR_CAPTURE_SOURCE_TYPE_REGION) {
        int mon_idx = 0;
        RECT monitor_rect;
        memset(&monitor_rect, 0, sizeof(monitor_rect));
        bool monitor_resolved = false;

        if(capture_source->type == GSR_CAPTURE_SOURCE_TYPE_REGION) {
            win_params.region_pos = capture_source->region_pos;
            win_params.region_size = capture_source->region_size;

            /* The region is given in virtual-desktop coordinates. Find the
               monitor that contains the region center and make the region
               relative to that monitor's top-left corner. */
            monitor_resolved = win32_resolve_region_monitor(capture_source->region_pos, capture_source->region_size, &mon_idx, &monitor_rect);
            if(monitor_resolved && capture_source->region_size.x > 0 && capture_source->region_size.y > 0) {
                win_params.region_pos.x -= monitor_rect.left;
                win_params.region_pos.y -= monitor_rect.top;
            }
        } else if(capture_source->name[0] != '\0') {
            monitor_resolved = win32_resolve_monitor_name(capture_source->name, &mon_idx, &monitor_rect);
        }

        win_params.monitor_index = mon_idx;
        capture = gsr_capture_win_create(&win_params);
        if(!capture) {
            *error = GSR_ERROR_GENERIC;
            return NULL;
        }
        return capture;
    } else {
        gsr_log(GSR_LOG_LEVEL_ERROR, "capture source type %d is not supported on Windows", (int)capture_source->type);
        *error = GSR_ERROR_UNSUPPORTED;
        return NULL;
    }
#else
    if(capture_source->type == GSR_CAPTURE_SOURCE_TYPE_PORTAL) {
#ifdef GSR_PORTAL
        gsr_capture_portal_params portal_params;
        memset(&portal_params, 0, sizeof(portal_params));
        portal_params.egl = egl;
        portal_params.record_cursor = settings->record_cursor;
        portal_params.restore_portal_session = settings->restore_portal_session;
        portal_params.portal_session_token_filepath = settings->portal_session_token_filepath;
        portal_params.output_resolution = settings->output_resolution;
        capture = gsr_capture_portal_create(&portal_params);
        if(!capture) {
            *error = GSR_ERROR_GENERIC;
            return NULL;
        }
#else
        gsr_log(GSR_LOG_LEVEL_ERROR, "option '-w portal' used but GPU Screen Recorder was compiled without desktop portal support. Please recompile GPU Screen recorder with the -Dportal=true option");
        *error = GSR_ERROR_UNSUPPORTED;
        return NULL;
#endif
    } else if(capture_source->type == GSR_CAPTURE_SOURCE_TYPE_REGION) {
        const int region_result = region_get_data(egl, &capture_source->region_size, &capture_source->region_pos, capture_source->name, sizeof(capture_source->name));
        if(region_result != GSR_ERROR_OK) {
            *error = region_result;
            return NULL;
        }

        capture = create_monitor_capture(settings, egl, deps, capture_source, prefer_ximage, error);
        if(!capture) {
            if(*error == GSR_ERROR_OK)
                *error = GSR_ERROR_GENERIC;
            return NULL;
        }
    } else if(capture_source->type == GSR_CAPTURE_SOURCE_TYPE_MONITOR) {
        char monitor_name[GSR_CAPTURE_SOURCE_NAME_MAX_SIZE];
        const int monitor_result = validate_monitor_get_valid(egl, capture_source->name, monitor_name, sizeof(monitor_name));
        if(monitor_result != GSR_ERROR_OK) {
            *error = monitor_result;
            return NULL;
        }
        snprintf(capture_source->name, sizeof(capture_source->name), "%s", monitor_name);

        capture = create_monitor_capture(settings, egl, deps, capture_source, prefer_ximage, error);
        if(!capture) {
            if(*error == GSR_ERROR_OK)
                *error = GSR_ERROR_GENERIC;
            return NULL;
        }
    } else if(capture_source->type == GSR_CAPTURE_SOURCE_TYPE_V4L2) {
        gsr_capture_v4l2_params v4l2_params;
        memset(&v4l2_params, 0, sizeof(v4l2_params));
        v4l2_params.egl = egl;
        v4l2_params.output_resolution = settings->output_resolution;
        v4l2_params.device_path = capture_source->name;
        v4l2_params.pixfmt = capture_source->v4l2_pixfmt;
        v4l2_params.camera_fps = capture_source->camera_fps;
        v4l2_params.camera_resolution.width = capture_source->camera_resolution.x;
        v4l2_params.camera_resolution.height = capture_source->camera_resolution.y;
        capture = gsr_capture_v4l2_create(&v4l2_params);
        if(!capture) {
            *error = GSR_ERROR_GENERIC;
            return NULL;
        }
    } else {
        gsr_log(GSR_LOG_LEVEL_ERROR, "X11 window capture is no longer supported; record a monitor or use -w portal on Wayland");
        *error = GSR_ERROR_UNSUPPORTED;
        return NULL;
    }
#endif /* _WIN32 */

    return capture;
}

/* The size and position of a capture source can be relative to the video size, in which case it can't be used to calculate the video size */
static bool video_source_size_is_relative_to_video_size(const gsr_video_source *self) {
    return self->capture_source->pos.x_type == VVEC2I_TYPE_SCALAR || self->capture_source->pos.y_type == VVEC2I_TYPE_SCALAR
        || (self->capture_source->size.x_type == VVEC2I_TYPE_SCALAR && self->capture_source->size.x != 100)
        || (self->capture_source->size.y_type == VVEC2I_TYPE_SCALAR && self->capture_source->size.y != 100);
}

static bool video_source_is_camera(const gsr_video_source *self) {
    return self->capture_source->type == GSR_CAPTURE_SOURCE_TYPE_V4L2;
}

/* The video size is the area that all capture sources cover */
static vec2i video_sources_get_total_size(const gsr_video_sources *self, bool include_cameras) {
    vec2i start_pos = {99999, 99999};
    vec2i end_pos = {-99999, -99999};
    for(size_t i = 0; i < self->num_items; ++i) {
        const gsr_video_source *video_source = &self->items[i];
        if(video_source_size_is_relative_to_video_size(video_source) || (!include_cameras && video_source_is_camera(video_source)))
            continue;

        const vec2i video_source_start_pos = {
            video_source->capture_source->pos.x,
            video_source->capture_source->pos.y
        };

        const vec2i video_source_end_pos = {
            video_source_start_pos.x + video_source->metadata.video_size.x,
            video_source_start_pos.y + video_source->metadata.video_size.y
        };

        if(video_source_start_pos.x < start_pos.x)
            start_pos.x = video_source_start_pos.x;
        if(video_source_start_pos.y < start_pos.y)
            start_pos.y = video_source_start_pos.y;

        if(video_source_end_pos.x > end_pos.x)
            end_pos.x = video_source_end_pos.x;
        if(video_source_end_pos.y > end_pos.y)
            end_pos.y = video_source_end_pos.y;
    }

    /* Every capture source is relative to the video size, so use the size of the capture sources themselves as the video size */
    if(end_pos.x <= start_pos.x || end_pos.y <= start_pos.y) {
        start_pos = (vec2i){0, 0};
        end_pos = (vec2i){0, 0};
        for(size_t i = 0; i < self->num_items; ++i) {
            if(!include_cameras && video_source_is_camera(&self->items[i]))
                continue;

            const vec2i capture_size = self->items[i].metadata.video_size;
            if(capture_size.x > end_pos.x)
                end_pos.x = capture_size.x;
            if(capture_size.y > end_pos.y)
                end_pos.y = capture_size.y;
        }
    }

    vec2i video_size = { end_pos.x - start_pos.x, end_pos.y - start_pos.y };
    if(video_size.x < 0)
        video_size.x = 0;
    if(video_size.y < 0)
        video_size.y = 0;

    return video_size;
}

static vec2i video_source_get_expected_recording_size(const gsr_video_source *self, vec2i video_size, vec2i output_resolution) {
    const vvec2i size = self->capture_source->size;
    if(size.x == 0 || size.y == 0)
        return output_resolution;

    const vec2i relative_to = video_size.x > 0 && video_size.y > 0 ? video_size : output_resolution;
    vec2i recording_size = { size.x, size.y };
    if(size.x_type == VVEC2I_TYPE_SCALAR)
        recording_size.x = relative_to.x * ((double)size.x / 100.0);
    if(size.y_type == VVEC2I_TYPE_SCALAR)
        recording_size.y = relative_to.y * ((double)size.y / 100.0);

    if(recording_size.x <= 0 || recording_size.y <= 0)
        return (vec2i){0, 0};

    return recording_size;
}

static int video_source_start(gsr_video_source *self) {
    const int capture_result = gsr_capture_start(self->capture, &self->metadata);
    if(capture_result != 0) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "gsr_capture_start failed");
        return -capture_result;
    }
    return GSR_ERROR_OK;
}

int gsr_video_sources_create(gsr_video_sources *self, const gsr_recorder_settings *settings, gsr_egl *egl, gsr_capture_deps *deps, bool prefer_ximage, gsr_capture_sources *capture_sources, vec2i *video_size) {
    memset(self, 0, sizeof(*self));
    if(capture_sources->num_items == 0)
        return GSR_ERROR_GENERIC;

    self->items = calloc(capture_sources->num_items, sizeof(gsr_video_source));
    if(!self->items) {
        gsr_log(GSR_LOG_LEVEL_ERROR, "failed to allocate video sources");
        return GSR_ERROR_GENERIC;
    }

    for(size_t i = 0; i < capture_sources->num_items; ++i) {
        gsr_capture_source *capture_source = &capture_sources->items[i];
        gsr_video_source *video_source = &self->items[i];

        memset(&video_source->metadata, 0, sizeof(video_source->metadata));
        video_source->metadata.fps = settings->fps;
        video_source->metadata.halign = capture_source->halign;
        video_source->metadata.valign = capture_source->valign;
        video_source->metadata.flip = (gsr_flip)capture_source->flip;
        video_source->capture_source = capture_source;

        int error = GSR_ERROR_OK;
        video_source->capture = create_capture_impl(settings, egl, deps, capture_source, prefer_ximage, &error);
        if(!video_source->capture) {
            gsr_video_sources_deinit(self);
            return error;
        }

        ++self->num_items;
    }

    for(size_t i = 0; i < self->num_items; ++i) {
        if(video_source_is_camera(&self->items[i]))
            continue;

        const int start_result = video_source_start(&self->items[i]);
        if(start_result != GSR_ERROR_OK) {
            gsr_video_sources_deinit(self);
            return start_result;
        }
    }

    const vec2i video_size_without_cameras = video_sources_get_total_size(self, false);
    for(size_t i = 0; i < self->num_items; ++i) {
        if(!video_source_is_camera(&self->items[i]))
            continue;

        self->items[i].metadata.recording_size = video_source_get_expected_recording_size(&self->items[i], video_size_without_cameras, settings->output_resolution);
        const int start_result = video_source_start(&self->items[i]);
        if(start_result != GSR_ERROR_OK) {
            gsr_video_sources_deinit(self);
            return start_result;
        }
    }

    *video_size = video_sources_get_total_size(self, true);

    for(size_t i = 0; i < self->num_items; ++i) {
        self->items[i].metadata.video_size = *video_size;
    }

    return GSR_ERROR_OK;
}

void gsr_video_sources_update_with_real_video_size(gsr_video_sources *self, vec2i video_size) {
    for(size_t i = 0; i < self->num_items; ++i) {
        gsr_video_source *video_source = &self->items[i];
        const gsr_capture_source *capture_source = video_source->capture_source;

        video_source->metadata.recording_size = video_source->metadata.video_size;
        /* TODO: What if this updated resolution is above max resolution? */
        video_source->metadata.video_size = video_size;

        if(capture_source->pos.x != 0 || capture_source->pos.y != 0) {
            video_source->metadata.position.x = capture_source->pos.x;
            video_source->metadata.position.y = capture_source->pos.y;

            if(capture_source->pos.x_type == VVEC2I_TYPE_SCALAR)
                video_source->metadata.position.x = video_source->metadata.video_size.x * ((double)video_source->metadata.position.x / 100.0);

            if(capture_source->pos.y_type == VVEC2I_TYPE_SCALAR)
                video_source->metadata.position.y = video_source->metadata.video_size.y * ((double)video_source->metadata.position.y / 100.0);
        }

        if(capture_source->size.x != 0 || capture_source->size.y != 0) {
            video_source->metadata.recording_size.x = capture_source->size.x;
            video_source->metadata.recording_size.y = capture_source->size.y;

            if(capture_source->size.x_type == VVEC2I_TYPE_SCALAR)
                video_source->metadata.recording_size.x = video_source->metadata.video_size.x * ((double)video_source->metadata.recording_size.x / 100.0);

            if(capture_source->size.y_type == VVEC2I_TYPE_SCALAR)
                video_source->metadata.recording_size.y = video_source->metadata.video_size.y * ((double)video_source->metadata.recording_size.y / 100.0);
        }
    }
}

bool gsr_video_sources_uses_external_image(const gsr_video_sources *self) {
    for(size_t i = 0; i < self->num_items; ++i) {
        if(gsr_capture_uses_external_image(self->items[i].capture))
            return true;
    }
    return false;
}

void gsr_video_sources_deinit(gsr_video_sources *self) {
    for(size_t i = 0; i < self->num_items; ++i) {
        if(self->items[i].capture) {
            gsr_capture_destroy(self->items[i].capture);
            self->items[i].capture = NULL;
        }
    }

    if(self->items) {
        free(self->items);
        self->items = NULL;
    }
    self->num_items = 0;
}
