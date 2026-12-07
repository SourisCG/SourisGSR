#include "hardware.h"
#include "cuda_loader.h"

#include <libavutil/log.h>

#include <stdio.h>
#include <string.h>

#ifndef _WIN32
#include <libavutil/hwcontext_vaapi.h>
#include <va/va.h>
#endif

#define CPU_DEVICE_ID "cpu"

static bool find_gpu_device(const char *gpu_id, gpu_device *gpu) {
    gpu_device devices[GPU_DEVICE_MAX_DEVICES];
    const int num_devices = gpu_device_list(devices, GPU_DEVICE_MAX_DEVICES);
    for (int i = 0; i < num_devices; ++i) {
        char device_id[GPU_DEVICE_ID_MAX];
        gpu_device_get_id(&devices[i], device_id, sizeof(device_id));
        if (strcmp(device_id, gpu_id) == 0) {
            *gpu = devices[i];
            return true;
        }
    }
    return false;
}

static int find_cuda_ordinal(const gpu_device *gpu) {
    if (!gpu->is_pci || gpu->pci_vendor_id != PCI_VENDOR_ID_NVIDIA)
        return -1;

    cuda_loader cuda;
    if (!cuda_loader_init(&cuda))
        return -1;

#ifdef _WIN32
    /* DXGI doesn't expose the PCI bus address, so use the first CUDA device
       of the selected NVIDIA adapter. */
    int ordinal = 0;
    int num_devices = 0;
    if (cuda.cuDeviceGetCount(&num_devices) != CUDA_SUCCESS || num_devices <= 0)
        ordinal = -1;
#else
    int ordinal = -1;
    if (!cuda_loader_find_device_ordinal(&cuda, gpu->pci, &ordinal))
        ordinal = -1;
#endif
    cuda_loader_deinit(&cuda);
    return ordinal;
}

bool hardware_gpu_select_device(hardware_gpu *self, const char *device_id) {
    if (strcmp(device_id, CPU_DEVICE_ID) == 0) {
        *self = (hardware_gpu){ .cpu_only = true };
        return true;
    }

    gpu_device gpu;
    if (!find_gpu_device(device_id, &gpu))
        return false;

    *self = (hardware_gpu){ .selected = true, .cuda_ordinal = find_cuda_ordinal(&gpu) };
    snprintf(self->render_node_path, sizeof(self->render_node_path), "%s", gpu.render_node_path);
    return true;
}

enum AVPixelFormat hardware_pixel_format(enum AVHWDeviceType device_type) {
    switch (device_type) {
    case AV_HWDEVICE_TYPE_VAAPI:   return AV_PIX_FMT_VAAPI;
    case AV_HWDEVICE_TYPE_CUDA:    return AV_PIX_FMT_CUDA;
    case AV_HWDEVICE_TYPE_D3D11VA: return AV_PIX_FMT_D3D11;
    default:                       return AV_PIX_FMT_NONE;
    }
}

enum AVHWDeviceType hardware_device_type(const AVBufferRef *device_ctx) {
    return device_ctx ? ((const AVHWDeviceContext*)device_ctx->data)->type : AV_HWDEVICE_TYPE_NONE;
}

int silence_ffmpeg_log(void) {
    const int log_level = av_log_get_level();
    av_log_set_level(AV_LOG_QUIET);
    return log_level;
}

AVBufferRef *hardware_device_create(enum AVHWDeviceType device_type, const hardware_gpu *gpu) {
    if (!gpu || gpu->cpu_only)
        return NULL;

    char cuda_device[16];
    const char *device = NULL;
    if (gpu->selected && device_type == AV_HWDEVICE_TYPE_VAAPI) {
        device = gpu->render_node_path;
    } else if (gpu->selected && device_type == AV_HWDEVICE_TYPE_CUDA) {
        if (gpu->cuda_ordinal < 0)
            return NULL;
        snprintf(cuda_device, sizeof(cuda_device), "%d", gpu->cuda_ordinal);
        device = cuda_device;
    } else if (device_type == AV_HWDEVICE_TYPE_D3D11VA) {
        /* A NULL device lets ffmpeg pick the default D3D11 adapter. */
        device = NULL;
    }

    const int log_level = silence_ffmpeg_log();

    AVBufferRef *device_ctx = NULL;
    if (av_hwdevice_ctx_create(&device_ctx, device_type, device, NULL, 0) < 0)
        device_ctx = NULL;

    av_log_set_level(log_level);
    return device_ctx;
}

int hardware_vaapi_best_quality_level(const AVBufferRef *device_ctx) {
#ifdef _WIN32
    (void)device_ctx;
    return -1;
#else
    const AVVAAPIDeviceContext *vaapi = ((const AVHWDeviceContext*)device_ctx->data)->hwctx;
    const char *vendor = vaQueryVendorString(vaapi->display);
    if (!vendor)
        return -1;

    /* Mesa radeonsi reads the quality level as bit flags: 4 = quality preset, 8 = pre-encoding, 16 = VBAQ. 1 is a special case that enables VBAQ, which lowers the quality */
    if (strstr(vendor, "Mesa Gallium") && strstr(vendor, "radeonsi"))
        return 4 | 8;
    if (strstr(vendor, "Intel iHD"))
        return 1;
    return -1;
#endif
}
