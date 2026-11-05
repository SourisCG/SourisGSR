#ifdef _WIN32

#include "../../include/codec_query/win.h"
#include "../../include/log.h"
#include <windows.h>
#include <stdio.h>
#include <string.h>

void souris_win_encoder_check_experimental(souris_win_encoder encoder) {
    switch (encoder) {
        case SOURIS_WIN_ENCODER_NVENC:
            gsr_log(GSR_LOG_LEVEL_INFO, "[SourisGSR] Hardware video encoder: NVIDIA NVENC (STABLE, Recommended)");
            break;
        case SOURIS_WIN_ENCODER_AMF:
            gsr_log(GSR_LOG_LEVEL_WARNING, "[SourisGSR WARNING] AMD AMF encoder is EXPERIMENTAL on Windows. NVENC is recommended for production use.");
            break;
        case SOURIS_WIN_ENCODER_QSV:
            gsr_log(GSR_LOG_LEVEL_WARNING, "[SourisGSR WARNING] Intel QuickSync (QSV) encoder is EXPERIMENTAL on Windows. NVENC is recommended for production use.");
            break;
        case SOURIS_WIN_ENCODER_MF:
            gsr_log(GSR_LOG_LEVEL_WARNING, "[SourisGSR WARNING] MediaFoundation (MF) encoder is EXPERIMENTAL on Windows.");
            break;
        case SOURIS_WIN_ENCODER_AUTO:
        default:
            gsr_log(GSR_LOG_LEVEL_INFO, "[SourisGSR] Video encoder: AUTO selection");
            break;
    }
}

static bool check_nvenc_available(gsr_supported_video_codecs *video_codecs) {
    HMODULE nvenc_dll = LoadLibraryA("nvEncodeAPI64.dll");
    HMODULE cuda_dll = LoadLibraryA("nvcuda.dll");

    if (!nvenc_dll || !cuda_dll) {
        if (nvenc_dll) FreeLibrary(nvenc_dll);
        if (cuda_dll) FreeLibrary(cuda_dll);
        return false;
    }

    // NVIDIA NVENC is supported on this system
    video_codecs->h264.supported = true;
    video_codecs->h264.max_resolution = (vec2i){4096, 4096};

    video_codecs->hevc.supported = true;
    video_codecs->hevc.max_resolution = (vec2i){8192, 8192};
    video_codecs->hevc_10bit.supported = true;
    video_codecs->hevc_10bit.max_resolution = (vec2i){8192, 8192};
    video_codecs->hevc_hdr.supported = true;
    video_codecs->hevc_hdr.max_resolution = (vec2i){8192, 8192};

    // AV1 hardware encoding was introduced with Ada Lovelace (RTX 40 series)
    // On Ampere (RTX 30 series, like RTX 3060) and older, AV1 encode is not supported by HW.
    // Query GPU architecture via cuda if possible
    typedef int (__stdcall *cuInit_fn)(unsigned int);
    typedef int (__stdcall *cuDeviceGet_fn)(int *device, int ordinal);
    typedef int (__stdcall *cuDeviceGetAttribute_fn)(int *pi, int attrib, int dev);

    cuInit_fn pCuInit = (cuInit_fn)GetProcAddress(cuda_dll, "cuInit");
    cuDeviceGet_fn pCuDeviceGet = (cuDeviceGet_fn)GetProcAddress(cuda_dll, "cuDeviceGet");
    cuDeviceGetAttribute_fn pCuDeviceGetAttribute = (cuDeviceGetAttribute_fn)GetProcAddress(cuda_dll, "cuDeviceGetAttribute");

    bool has_av1 = false;
    if (pCuInit && pCuDeviceGet && pCuDeviceGetAttribute && pCuInit(0) == 0) {
        int dev = 0;
        if (pCuDeviceGet(&dev, 0) == 0) {
            int major = 0;
            // CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MAJOR = 75
            if (pCuDeviceGetAttribute(&major, 75, dev) == 0) {
                // Compute capability 8.9+ is Ada Lovelace (RTX 40)
                if (major >= 9) {
                    has_av1 = true;
                } else if (major == 8) {
                    int minor = 0;
                    // CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MINOR = 76
                    if (pCuDeviceGetAttribute(&minor, 76, dev) == 0 && minor >= 9) {
                        has_av1 = true;
                    }
                }
            }
        }
    }

    if (has_av1) {
        video_codecs->av1.supported = true;
        video_codecs->av1.max_resolution = (vec2i){8192, 8192};
        video_codecs->av1_10bit.supported = true;
        video_codecs->av1_10bit.max_resolution = (vec2i){8192, 8192};
        video_codecs->av1_hdr.supported = true;
        video_codecs->av1_hdr.max_resolution = (vec2i){8192, 8192};
    } else {
        video_codecs->av1.supported = false;
        video_codecs->av1_10bit.supported = false;
        video_codecs->av1_hdr.supported = false;
    }

    FreeLibrary(nvenc_dll);
    FreeLibrary(cuda_dll);
    return true;
}

static bool check_amf_available(gsr_supported_video_codecs *video_codecs) {
    HMODULE amf_dll = LoadLibraryA("amfrt64.dll");
    if (!amf_dll) return false;

    video_codecs->h264.supported = true;
    video_codecs->h264.max_resolution = (vec2i){4096, 4096};
    video_codecs->hevc.supported = true;
    video_codecs->hevc.max_resolution = (vec2i){7680, 4320};

    FreeLibrary(amf_dll);
    return true;
}

static bool check_qsv_available(gsr_supported_video_codecs *video_codecs) {
    HMODULE qsv_dll = LoadLibraryA("mfx64.dll");
    if (!qsv_dll) qsv_dll = LoadLibraryA("libvpl.dll");
    if (!qsv_dll) return false;

    video_codecs->h264.supported = true;
    video_codecs->h264.max_resolution = (vec2i){4096, 4096};
    video_codecs->hevc.supported = true;
    video_codecs->hevc.max_resolution = (vec2i){7680, 4320};

    FreeLibrary(qsv_dll);
    return true;
}

static bool check_mf_available(gsr_supported_video_codecs *video_codecs) {
    HMODULE mf_dll = LoadLibraryA("mfplat.dll");
    if (!mf_dll) return false;

    video_codecs->h264.supported = true;
    video_codecs->h264.max_resolution = (vec2i){3840, 2160};

    FreeLibrary(mf_dll);
    return true;
}

bool gsr_get_supported_video_codecs_win(gsr_supported_video_codecs *video_codecs, souris_win_encoder *out_selected_encoder) {
    if (!video_codecs) return false;
    memset(video_codecs, 0, sizeof(*video_codecs));

    souris_win_encoder selected = SOURIS_WIN_ENCODER_AUTO;

    // 1. Nvidia NVENC (STABLE - Primary target)
    if (check_nvenc_available(video_codecs)) {
        selected = SOURIS_WIN_ENCODER_NVENC;
        if (out_selected_encoder) *out_selected_encoder = selected;
        return true;
    }

    // 2. AMD AMF (EXPERIMENTAL fallback)
    if (check_amf_available(video_codecs)) {
        selected = SOURIS_WIN_ENCODER_AMF;
        if (out_selected_encoder) *out_selected_encoder = selected;
        return true;
    }

    // 3. Intel QuickSync (EXPERIMENTAL fallback)
    if (check_qsv_available(video_codecs)) {
        selected = SOURIS_WIN_ENCODER_QSV;
        if (out_selected_encoder) *out_selected_encoder = selected;
        return true;
    }

    // 4. Windows MediaFoundation (EXPERIMENTAL fallback)
    if (check_mf_available(video_codecs)) {
        selected = SOURIS_WIN_ENCODER_MF;
        if (out_selected_encoder) *out_selected_encoder = selected;
        return true;
    }

    // 5. Software CPU libx264 (Universal fallback)
    video_codecs->h264.supported = true;
    video_codecs->h264.max_resolution = (vec2i){4096, 4096};
    selected = SOURIS_WIN_ENCODER_AUTO;
    if (out_selected_encoder) *out_selected_encoder = selected;
    return true;
}

#endif /* _WIN32 */

