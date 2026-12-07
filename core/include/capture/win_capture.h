#ifndef SOURIS_WIN_CAPTURE_H
#define SOURIS_WIN_CAPTURE_H

/* SourisGSR — Windows 11 capture (priority) via Windows Graphics Capture.
   DXGI Desktop Duplication only as a monitor fallback.
   On Linux this header exists but the functions return GSR_ERROR_UNSUPPORTED. */

#include "capture.h"
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    SOURIS_WIN_CAPTURE_WGC = 0,   /* default: individual window + monitor */
    SOURIS_WIN_CAPTURE_DXGI = 1,  /* fallback: monitor only */
} souris_win_capture_backend;

typedef struct {
    souris_win_capture_backend backend;
    unsigned long long hwnd; /* HWND as integer; 0 = monitor */
    int monitor_index;
    int fps;
    bool record_cursor;
    bool use_picker;             /* show the native Windows 11 Screen/Window picker */
    unsigned long long owner_hwnd; /* owner for the picker; 0 = helper window */
    const char *display_name;
    vec2i region_pos;
    vec2i region_size;
    /* SourisGSR scaler settings (mirrors gsr_recorder_settings) */
    int scaler_mode;      /* souris_scaler_mode_t */
    float cas_sharpness;  /* 0.0 .. 1.0 */
    /* Requested encoder/capture output size (-s). {0,0} keeps the native
       monitor/window or region crop size. */
    vec2i output_resolution;
    bool full_range;      /* color_range=full */
    bool ten_bit;         /* P010 output for 10-bit encoders */
    bool content_mode;    /* -fm content: keep WGC fingerprint damage */
} souris_win_capture_params;

/* Result of the native Windows screen/window picker, so callers can tell a
   user cancel from a real failure instead of only seeing a null session. */
typedef enum {
    SOURIS_WGC_PICKER_RESULT_OK = 0,
    SOURIS_WGC_PICKER_RESULT_CANCELED = 1,
    SOURIS_WGC_PICKER_RESULT_FAILED = 2,
    SOURIS_WGC_PICKER_RESULT_TIMEOUT = 3,
} souris_wgc_picker_result;

/* Creates and activates the hidden helper window used as the picker owner.
   Returns 1 when the helper is visible, 0 otherwise. |out_foreground| (may be
   NULL) is set to 1 when the helper became the foreground window. */
int souris_wgc_picker_owner_probe(int *out_visible, int *out_foreground);

typedef struct {
    uint64_t frames_captured;
    uint64_t frames_damaged;
    uint64_t scaler_time_ns;
    uint64_t fingerprint_readbacks;
    int output_width;
    int output_height;
    bool using_wgc;
    bool zero_copy_hint;
} souris_win_capture_stats;

/* Snapshot of capture counters, used by the recorder metrics log. */
bool souris_win_capture_get_stats(gsr_capture *cap, souris_win_capture_stats *out_stats);

/* Returns 0 if the backend is available on this OS, negative if not. */
int souris_win_capture_available(souris_win_capture_backend backend);

/* Describe the source for logs/UI. */
const char* souris_win_capture_backend_name(souris_win_capture_backend backend);

/* Create gsr_capture instance for Windows (WGC / DXGI) */
gsr_capture* gsr_capture_win_create(const souris_win_capture_params *params);

#ifdef __cplusplus
}
#endif

#endif /* SOURIS_WIN_CAPTURE_H */
