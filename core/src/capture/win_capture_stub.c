/* SourisGSR — cross-platform stub for Windows capture.
   On Linux it compiles and returns "unsupported" to keep the build green. */

#include "../../include/capture/win_capture.h"

#ifdef _WIN32
int souris_wgc_is_supported(void);
#endif

int souris_win_capture_available(souris_win_capture_backend backend) {
#ifdef _WIN32
    if(backend == SOURIS_WIN_CAPTURE_WGC)
        return souris_wgc_is_supported();
    if(backend == SOURIS_WIN_CAPTURE_DXGI)
        return 0;
    return -1;
#else
    (void)backend;
    return -1;
#endif
}

const char* souris_win_capture_backend_name(souris_win_capture_backend backend) {
    switch(backend) {
        case SOURIS_WIN_CAPTURE_WGC: return "wgc";
        case SOURIS_WIN_CAPTURE_DXGI: return "dxgi";
        default: return "unknown";
    }
}
