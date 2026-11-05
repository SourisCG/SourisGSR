#ifdef _WIN32

#include "../../../include/capture/win_capture.h"
#include "../../../include/log.h"
#include <windows.h>
#include <d3d11.h>
#include <stdlib.h>
#include <string.h>

extern "C" {

struct souris_wgc_session;
int souris_wgc_is_supported(void);
souris_wgc_session* souris_wgc_session_create(unsigned long long hwnd, int monitor_index, int *out_width, int *out_height);
void souris_wgc_session_start(souris_wgc_session *s);
void* souris_wgc_session_acquire(souris_wgc_session *s);
void souris_wgc_texture_release(void *texture);
void souris_wgc_session_destroy(souris_wgc_session *s);

struct souris_dxgi_session;
souris_dxgi_session* souris_dxgi_session_create(int monitor_index, int *out_width, int *out_height);
void* souris_dxgi_session_acquire(souris_dxgi_session *s, int timeout_ms);
void souris_dxgi_frame_release(void *texture);
void souris_dxgi_session_destroy(souris_dxgi_session *s);

typedef struct {
    souris_win_capture_params params;
    souris_wgc_session *wgc;
    souris_dxgi_session *dxgi;
    int width;
    int height;
    bool using_wgc;
} gsr_capture_win_priv;

static int gsr_capture_win_start(gsr_capture *cap, gsr_capture_metadata *capture_metadata) {
    gsr_capture_win_priv *priv = (gsr_capture_win_priv*)cap->priv;
    priv->width = 0;
    priv->height = 0;
    priv->using_wgc = false;

    if (priv->params.backend == SOURIS_WIN_CAPTURE_WGC && souris_wgc_is_supported() == 0) {
        priv->wgc = souris_wgc_session_create(priv->params.hwnd, priv->params.monitor_index, &priv->width, &priv->height);
        if (priv->wgc) {
            souris_wgc_session_start(priv->wgc);
            priv->using_wgc = true;
            gsr_log(GSR_LOG_LEVEL_INFO, "gsr_capture_win: started WGC capture (%dx%d, hwnd=%llu, monitor=%d)",
                    priv->width, priv->height, priv->params.hwnd, priv->params.monitor_index);
        }
    }

    if (!priv->wgc) {
        /* Fallback to DXGI for monitors */
        if (priv->params.hwnd != 0) {
            gsr_log(GSR_LOG_LEVEL_ERROR, "gsr_capture_win: window capture requires WGC which failed to initialize");
            return -1;
        }
        priv->dxgi = souris_dxgi_session_create(priv->params.monitor_index, &priv->width, &priv->height);
        if (!priv->dxgi) {
            gsr_log(GSR_LOG_LEVEL_ERROR, "gsr_capture_win: both WGC and DXGI capture failed to start");
            return -1;
        }
        priv->using_wgc = false;
        gsr_log(GSR_LOG_LEVEL_INFO, "gsr_capture_win: started DXGI desktop duplication (%dx%d, monitor=%d)",
                priv->width, priv->height, priv->params.monitor_index);
    }

    capture_metadata->video_size.x = priv->width;
    capture_metadata->video_size.y = priv->height;
    capture_metadata->recording_size = capture_metadata->video_size;
    cap->started = true;
    return 0;
}

static int gsr_capture_win_capture(gsr_capture *cap, gsr_capture_metadata *capture_metadata, gsr_color_conversion *color_conversion) {
    (void)capture_metadata;
    (void)color_conversion;
    gsr_capture_win_priv *priv = (gsr_capture_win_priv*)cap->priv;
    void *texture = NULL;

    if (priv->using_wgc && priv->wgc) {
        texture = souris_wgc_session_acquire(priv->wgc);
        if (!texture) {
            return 1; /* No frame available yet */
        }
        souris_wgc_texture_release(texture);
        return 0;
    } else if (priv->dxgi) {
        texture = souris_dxgi_session_acquire(priv->dxgi, 16);
        if (!texture) {
            return 1; /* Timeout / no new frame */
        }
        return 0;
    }
    return -1;
}

static bool gsr_capture_win_should_stop(gsr_capture *cap, bool *err) {
    gsr_capture_win_priv *priv = (gsr_capture_win_priv*)cap->priv;
    if (priv->params.hwnd != 0) {
        if (!IsWindow((HWND)priv->params.hwnd)) {
            gsr_log(GSR_LOG_LEVEL_INFO, "gsr_capture_win: target window closed, stopping capture");
            if (err) *err = false;
            return true;
        }
    }
    return false;
}

static void gsr_capture_win_destroy(gsr_capture *cap) {
    if (!cap) return;
    gsr_capture_win_priv *priv = (gsr_capture_win_priv*)cap->priv;
    if (priv) {
        if (priv->wgc) {
            souris_wgc_session_destroy(priv->wgc);
            priv->wgc = NULL;
        }
        if (priv->dxgi) {
            souris_dxgi_session_destroy(priv->dxgi);
            priv->dxgi = NULL;
        }
        free(priv);
    }
    free(cap);
}

gsr_capture* gsr_capture_win_create(const souris_win_capture_params *params) {
    if (!params) return NULL;
    gsr_capture *cap = (gsr_capture*)calloc(1, sizeof(gsr_capture));
    if (!cap) return NULL;

    gsr_capture_win_priv *priv = (gsr_capture_win_priv*)calloc(1, sizeof(gsr_capture_win_priv));
    if (!priv) {
        free(cap);
        return NULL;
    }

    priv->params = *params;
    cap->priv = priv;
    cap->start = gsr_capture_win_start;
    cap->capture = gsr_capture_win_capture;
    cap->should_stop = gsr_capture_win_should_stop;
    cap->destroy = gsr_capture_win_destroy;
    return cap;
}

} // extern "C"

#endif // _WIN32

