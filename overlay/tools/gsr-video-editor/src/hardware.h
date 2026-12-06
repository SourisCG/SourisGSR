#ifndef GSR_HARDWARE_H
#define GSR_HARDWARE_H

#include "gpu_device.h"

#include <libavutil/buffer.h>
#include <libavutil/hwcontext.h>
#include <libavutil/pixfmt.h>

#include <stdbool.h>

typedef struct {
    bool selected;
    bool cpu_only;
    char render_node_path[GPU_DEVICE_PATH_MAX];
    int cuda_ordinal;
} hardware_gpu;

bool hardware_gpu_select_device(hardware_gpu *self, const char *device_id);

enum AVPixelFormat hardware_pixel_format(enum AVHWDeviceType device_type);
enum AVHWDeviceType hardware_device_type(const AVBufferRef *device_ctx);
AVBufferRef *hardware_device_create(enum AVHWDeviceType device_type, const hardware_gpu *gpu);
int hardware_vaapi_best_quality_level(const AVBufferRef *device_ctx);
int silence_ffmpeg_log(void);

#endif
