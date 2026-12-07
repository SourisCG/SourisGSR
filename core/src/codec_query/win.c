#ifdef _WIN32

#include "../../include/codec_query/win.h"
#include "../../include/log.h"
#include <windows.h>
#include <stdio.h>
#include <string.h>

#include <libavcodec/avcodec.h>

#ifndef LOAD_LIBRARY_SEARCH_SYSTEM32
#define LOAD_LIBRARY_SEARCH_SYSTEM32 0x00000800
#endif

/* Only look in System32 for vendor/runtime DLLs. This prevents a malicious
   DLL next to the executable (or in the working directory) from being loaded
   by a game/anti-cheat protected process. */
static HMODULE load_system_library(const char *name) {
    return LoadLibraryExA(name, NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
}

/* Make sure the FFmpeg build we link against actually provides an encoder.
   The vendor runtime DLL being present is not enough (for example the AMD
   driver can be installed while the FFmpeg build has no av1_amf encoder). */
static bool ffmpeg_has_encoder(const char *name) {
    return avcodec_find_encoder_by_name(name) != NULL;
}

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
    HMODULE nvenc_dll = load_system_library("nvEncodeAPI64.dll");
    HMODULE cuda_dll = load_system_library("nvcuda.dll");

    if (!nvenc_dll || !cuda_dll) {
        if (nvenc_dll) FreeLibrary(nvenc_dll);
        if (cuda_dll) FreeLibrary(cuda_dll);
        return false;
    }

    // NVIDIA NVENC is supported on this system
    video_codecs->h264.supported = true;
    video_codecs->h264.max_resolution = (vec2i){4096, 4096};
    video_codecs->h264.yuv444.supported = true;

    video_codecs->hevc.supported = true;
    video_codecs->hevc.max_resolution = (vec2i){8192, 8192};
    video_codecs->hevc.yuv444.supported = true;
    video_codecs->hevc_10bit.supported = true;
    video_codecs->hevc_10bit.max_resolution = (vec2i){8192, 8192};
    video_codecs->hevc_10bit.yuv444.supported = true;
    video_codecs->hevc_hdr.supported = true;
    video_codecs->hevc_hdr.max_resolution = (vec2i){8192, 8192};
    video_codecs->hevc_hdr.yuv444.supported = true;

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
        video_codecs->av1.yuv444.supported = true;
        video_codecs->av1_10bit.supported = true;
        video_codecs->av1_10bit.max_resolution = (vec2i){8192, 8192};
        video_codecs->av1_10bit.yuv444.supported = true;
        video_codecs->av1_hdr.supported = true;
        video_codecs->av1_hdr.max_resolution = (vec2i){8192, 8192};
        video_codecs->av1_hdr.yuv444.supported = true;
    } else {
        video_codecs->av1.supported = false;
        video_codecs->av1.yuv444.supported = false;
        video_codecs->av1_10bit.supported = false;
        video_codecs->av1_10bit.yuv444.supported = false;
        video_codecs->av1_hdr.supported = false;
        video_codecs->av1_hdr.yuv444.supported = false;
    }

    FreeLibrary(nvenc_dll);
    FreeLibrary(cuda_dll);
    return true;
}

static bool check_amf_available(gsr_supported_video_codecs *video_codecs) {
    HMODULE amf_dll = load_system_library("amfrt64.dll");
    if (!amf_dll) return false;

    video_codecs->h264.supported = true;
    video_codecs->h264.max_resolution = (vec2i){4096, 4096};
    video_codecs->hevc.supported = true;
    video_codecs->hevc.max_resolution = (vec2i){7680, 4320};
    video_codecs->hevc_10bit.supported = true;
    video_codecs->hevc_10bit.max_resolution = (vec2i){7680, 4320};
    video_codecs->hevc_hdr.supported = true;
    video_codecs->hevc_hdr.max_resolution = (vec2i){7680, 4320};

    // AV1 support depends on both the AMD driver and the FFmpeg build.
    if (ffmpeg_has_encoder("av1_amf")) {
        video_codecs->av1.supported = true;
        video_codecs->av1.max_resolution = (vec2i){7680, 4320};
        video_codecs->av1_10bit.supported = true;
        video_codecs->av1_10bit.max_resolution = (vec2i){7680, 4320};
        video_codecs->av1_hdr.supported = true;
        video_codecs->av1_hdr.max_resolution = (vec2i){7680, 4320};
    } else {
        video_codecs->av1.supported = false;
        video_codecs->av1_10bit.supported = false;
        video_codecs->av1_hdr.supported = false;
    }

    FreeLibrary(amf_dll);
    return true;
}

static bool check_qsv_available(gsr_supported_video_codecs *video_codecs) {
    HMODULE qsv_dll = load_system_library("mfx64.dll");
    if (!qsv_dll) qsv_dll = load_system_library("libvpl.dll");
    if (!qsv_dll) return false;

    video_codecs->h264.supported = true;
    video_codecs->h264.max_resolution = (vec2i){4096, 4096};
    video_codecs->hevc.supported = true;
    video_codecs->hevc.max_resolution = (vec2i){7680, 4320};
    video_codecs->hevc_10bit.supported = true;
    video_codecs->hevc_10bit.max_resolution = (vec2i){7680, 4320};
    video_codecs->hevc_hdr.supported = true;
    video_codecs->hevc_hdr.max_resolution = (vec2i){7680, 4320};

    if (ffmpeg_has_encoder("av1_qsv")) {
        video_codecs->av1.supported = true;
        video_codecs->av1.max_resolution = (vec2i){7680, 4320};
        video_codecs->av1_10bit.supported = true;
        video_codecs->av1_10bit.max_resolution = (vec2i){7680, 4320};
        video_codecs->av1_hdr.supported = true;
        video_codecs->av1_hdr.max_resolution = (vec2i){7680, 4320};
    } else {
        video_codecs->av1.supported = false;
        video_codecs->av1_10bit.supported = false;
        video_codecs->av1_hdr.supported = false;
    }

    // VP9 is only available on newer Intel GPUs and only if FFmpeg was built
    // with the QSV VP9 encoder.
    video_codecs->vp9.supported = ffmpeg_has_encoder("vp9_qsv");
    if (video_codecs->vp9.supported) {
        video_codecs->vp9.max_resolution = (vec2i){4096, 4096};
    }

    FreeLibrary(qsv_dll);
    return true;
}

static bool check_mf_available(gsr_supported_video_codecs *video_codecs) {
    HMODULE mf_dll = load_system_library("mfplat.dll");

    // MediaFoundation exists on every Windows install, so the FFmpeg encoder
    // is the real indicator of support.
    const bool has_h264 = ffmpeg_has_encoder("h264_mf");
    if (!mf_dll || !has_h264) {
        if (mf_dll) FreeLibrary(mf_dll);
        return false;
    }

    video_codecs->h264.supported = true;
    video_codecs->h264.max_resolution = (vec2i){3840, 2160};

    if (ffmpeg_has_encoder("hevc_mf")) {
        video_codecs->hevc.supported = true;
        video_codecs->hevc.max_resolution = (vec2i){3840, 2160};
    }

    if (ffmpeg_has_encoder("av1_mf")) {
        video_codecs->av1.supported = true;
        video_codecs->av1.max_resolution = (vec2i){3840, 2160};
        video_codecs->av1_10bit.supported = true;
        video_codecs->av1_10bit.max_resolution = (vec2i){3840, 2160};
        video_codecs->av1_hdr.supported = true;
        video_codecs->av1_hdr.max_resolution = (vec2i){3840, 2160};
    }

    FreeLibrary(mf_dll);
    return true;
}

/* VP8/VP9 are container-codec (WebM) requirements rather than vendor
   features. Every vendor path must report them when FFmpeg can encode them
   with libvpx so that .webm output has 1:1 parity on all GPUs. */
static void add_webm_video_codecs(gsr_supported_video_codecs *video_codecs) {
    if (ffmpeg_has_encoder("libvpx")) {
        video_codecs->vp8.supported = true;
        video_codecs->vp8.max_resolution = (vec2i){4096, 4096};
    }

    // QSV may already have populated vp9 (vp9_qsv); only fall back to libvpx-vp9
    // when it did not.
    if (!video_codecs->vp9.supported && ffmpeg_has_encoder("libvpx-vp9")) {
        video_codecs->vp9.supported = true;
        video_codecs->vp9.max_resolution = (vec2i){4096, 4096};
    }
}

bool gsr_get_supported_video_codecs_vulkan_win(gsr_supported_video_codecs *video_codecs) {
    if (!video_codecs) return false;
    memset(video_codecs, 0, sizeof(*video_codecs));

    const bool has_h264 = ffmpeg_has_encoder("h264_vulkan");
    const bool has_hevc = ffmpeg_has_encoder("hevc_vulkan");
    const bool has_av1 = ffmpeg_has_encoder("av1_vulkan");

    if (has_h264) {
        video_codecs->h264.supported = true;
        video_codecs->h264.max_resolution = (vec2i){4096, 4096};
    }

    if (has_hevc) {
        video_codecs->hevc.supported = true;
        video_codecs->hevc.max_resolution = (vec2i){8192, 8192};
        video_codecs->hevc_10bit.supported = true;
        video_codecs->hevc_10bit.max_resolution = (vec2i){8192, 8192};
        video_codecs->hevc_hdr.supported = true;
        video_codecs->hevc_hdr.max_resolution = (vec2i){8192, 8192};
    }

    if (has_av1) {
        video_codecs->av1.supported = true;
        video_codecs->av1.max_resolution = (vec2i){8192, 8192};
        video_codecs->av1_10bit.supported = true;
        video_codecs->av1_10bit.max_resolution = (vec2i){8192, 8192};
        video_codecs->av1_hdr.supported = true;
        video_codecs->av1_hdr.max_resolution = (vec2i){8192, 8192};
    }

    return has_h264 || has_hevc || has_av1;
}

bool gsr_get_supported_video_codecs_win(gsr_supported_video_codecs *video_codecs, souris_win_encoder *out_selected_encoder) {
    if (!video_codecs) return false;
    memset(video_codecs, 0, sizeof(*video_codecs));

    souris_win_encoder selected = SOURIS_WIN_ENCODER_AUTO;

    // 1. Nvidia NVENC (STABLE - Primary target)
    // 2. AMD AMF (EXPERIMENTAL fallback)
    // 3. Intel QuickSync (EXPERIMENTAL fallback)
    // 4. Windows MediaFoundation (EXPERIMENTAL fallback)
    // 5. Software CPU libx264 (Universal fallback)
    if (check_nvenc_available(video_codecs)) {
        selected = SOURIS_WIN_ENCODER_NVENC;
    } else if (check_amf_available(video_codecs)) {
        selected = SOURIS_WIN_ENCODER_AMF;
    } else if (check_qsv_available(video_codecs)) {
        selected = SOURIS_WIN_ENCODER_QSV;
    } else if (check_mf_available(video_codecs)) {
        selected = SOURIS_WIN_ENCODER_MF;
    } else {
        video_codecs->h264.supported = true;
        video_codecs->h264.max_resolution = (vec2i){4096, 4096};
        selected = SOURIS_WIN_ENCODER_AUTO;
    }

    // Container-driven codecs are independent of the selected vendor.
    add_webm_video_codecs(video_codecs);

    if (out_selected_encoder) *out_selected_encoder = selected;
    return true;
}

#endif /* _WIN32 */
