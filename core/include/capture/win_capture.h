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
} souris_win_capture_params;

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
