#ifdef _WIN32

#define COBJMACROS
#include "../../include/cli/commands.h"
#include "../../include/codec_query/win.h"
#include "../../include/sound.h"
#include "../../include/log.h"
#include <windows.h>
#include <dxgi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef GSR_VERSION
#define GSR_VERSION "0.3.0"
#endif

int version_command(void *userdata) {
    (void)userdata;
    puts(GSR_VERSION);
    fflush(stdout);
    return 0;
}

static BOOL CALLBACK enum_monitors_cb(HMONITOR hMon, HDC hdc, LPRECT rc, LPARAM lp) {
    (void)hdc;
    (void)lp;
    MONITORINFOEXA info;
    info.cbSize = sizeof(info);
    if (GetMonitorInfoA(hMon, (LPMONITORINFO)&info)) {
        int w = rc->right - rc->left;
        int h = rc->bottom - rc->top;
        printf("%s|%dx%d\n", info.szDevice, w, h);
    }
    return TRUE;
}

int list_monitors_command(void *userdata) {
    (void)userdata;
    EnumDisplayMonitors(NULL, NULL, enum_monitors_cb, 0);
    fflush(stdout);
    return 0;
}

int list_audio_devices_command(void *userdata) {
    (void)userdata;
    gsr_audio_devices audio_devices;
    get_pulseaudio_inputs(&audio_devices);

    if (audio_devices.default_output[0] != '\0')
        puts("default_output|Default output");

    if (audio_devices.default_input[0] != '\0')
        puts("default_input|Default input");

    for (size_t i = 0; i < audio_devices.num_items; ++i) {
        printf("%s|%s\n", audio_devices.items[i].name, audio_devices.items[i].description);
    }

    gsr_audio_devices_deinit(&audio_devices);
    fflush(stdout);
    return 0;
}

#define MAX_ENUM_APP_PIDS 256

typedef struct {
    DWORD seen_pids[MAX_ENUM_APP_PIDS];
    size_t num_pids;
} enum_app_audio_ctx;

static BOOL CALLBACK enum_app_audio_cb(HWND hwnd, LPARAM lp) {
    enum_app_audio_ctx *ctx = (enum_app_audio_ctx*)lp;
    if (!IsWindowVisible(hwnd))
        return TRUE;

    char title[256];
    int title_len = GetWindowTextA(hwnd, title, sizeof(title));
    if (title_len <= 0)
        return TRUE;

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == 0)
        return TRUE;

    for (size_t i = 0; i < ctx->num_pids; ++i) {
        if (ctx->seen_pids[i] == pid)
            return TRUE;
    }

    if (ctx->num_pids < MAX_ENUM_APP_PIDS) {
        ctx->seen_pids[ctx->num_pids++] = pid;
        /* Strip newlines/pipes from window title for clean line output */
        for (int i = 0; title[i] != '\0'; ++i) {
            if (title[i] == '\n' || title[i] == '\r' || title[i] == '|')
                title[i] = ' ';
        }
        printf("pid:%lu|%s\n", (unsigned long)pid, title);
    }
    return TRUE;
}

int list_application_audio_command(void *userdata) {
    (void)userdata;
    puts("system");
    enum_app_audio_ctx ctx;
    memset(&ctx, 0, sizeof(ctx));
    EnumWindows(enum_app_audio_cb, (LPARAM)&ctx);
    fflush(stdout);
    return 0;
}

int list_v4l2_devices(void *userdata) {
    (void)userdata;
    // On Windows, webcam devices use MediaFoundation/DirectShow
    fflush(stdout);
    return 0;
}

int list_capture_options_command(const char *card_path, void *userdata) {
    (void)card_path;
    (void)userdata;
    puts("screen");
    puts("window");
    puts("focused");
    puts("region");
    list_monitors_command(NULL);
    fflush(stdout);
    return 0;
}

static void probe_primary_gpu_dxgi(char *vendor_buf, size_t vendor_sz, char *card_buf, size_t card_sz) {
    snprintf(vendor_buf, vendor_sz, "unknown");
    snprintf(card_buf, card_sz, "\\\\.\\DISPLAY1");

    IDXGIFactory1 *factory = NULL;
    if (FAILED(CreateDXGIFactory1(&IID_IDXGIFactory1, (void**)&factory)) || !factory)
        return;

    IDXGIAdapter1 *adapter = NULL;
    for (UINT i = 0; IDXGIFactory1_EnumAdapters1(factory, i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) {
        DXGI_ADAPTER_DESC1 desc;
        if (SUCCEEDED(IDXGIAdapter1_GetDesc1(adapter, &desc))) {
            if (!(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) {
                if (desc.VendorId == 0x10DE)
                    snprintf(vendor_buf, vendor_sz, "nvidia");
                else if (desc.VendorId == 0x1002 || desc.VendorId == 0x1022)
                    snprintf(vendor_buf, vendor_sz, "amd");
                else if (desc.VendorId == 0x8086)
                    snprintf(vendor_buf, vendor_sz, "intel");

                IDXGIOutput *output = NULL;
                if (SUCCEEDED(IDXGIAdapter1_EnumOutputs(adapter, 0, &output)) && output) {
                    DXGI_OUTPUT_DESC odesc;
                    if (SUCCEEDED(IDXGIOutput_GetDesc(output, &odesc))) {
                        WideCharToMultiByte(CP_UTF8, 0, odesc.DeviceName, -1, card_buf, (int)card_sz, NULL, NULL);
                    }
                    IDXGIOutput_Release(output);
                }
                IDXGIAdapter1_Release(adapter);
                break;
            }
        }
        IDXGIAdapter1_Release(adapter);
    }
    IDXGIFactory1_Release(factory);
}

int info_command(void *userdata) {
    (void)userdata;
    puts("section=system_info");
    puts("display_server|win32");
    puts("supports_app_audio|yes");
    puts("is_steam_deck|no");
    printf("gsr_version|%s\n", GSR_VERSION);

    char gpu_vendor[32];
    char card_path[128];
    probe_primary_gpu_dxgi(gpu_vendor, sizeof(gpu_vendor), card_path, sizeof(card_path));

    puts("section=gpu_info");
    printf("vendor|%s\n", gpu_vendor);
    printf("card_path|%s\n", card_path);

    puts("section=video_codecs");
    gsr_supported_video_codecs supported_video_codecs;
    souris_win_encoder selected = SOURIS_WIN_ENCODER_AUTO;
    gsr_get_supported_video_codecs_win(&supported_video_codecs, &selected);

    if (supported_video_codecs.h264.supported)
        puts("h264");
    puts("h264_software");
    if (supported_video_codecs.hevc.supported)
        puts("hevc");
    if (supported_video_codecs.hevc_hdr.supported)
        puts("hevc_hdr");
    if (supported_video_codecs.hevc_10bit.supported)
        puts("hevc_10bit");
    if (supported_video_codecs.av1.supported)
        puts("av1");
    if (supported_video_codecs.av1_hdr.supported)
        puts("av1_hdr");
    if (supported_video_codecs.av1_10bit.supported)
        puts("av1_10bit");

    puts("section=image_formats");
    puts("jpeg");
    puts("png");

    puts("section=containers");
    puts("mp4");
    puts("mkv");
    puts("webm");
    puts("flv");
    puts("mov");
    puts("ts");
    puts("m3u8");

    puts("section=capture_options");
    puts("screen");
    puts("window");
    puts("focused");
    puts("region");
    list_monitors_command(NULL);

    fflush(stdout);
    return 0;
}

void run_recording_saved_script_async(const char *script_file, const char *video_file, const char *type) {
    if (!script_file || strlen(script_file) == 0) return;
    char cmd[4096];
    snprintf(cmd, sizeof(cmd), "\"%s\" \"%s\" \"%s\"", script_file, video_file, type);
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    memset(&pi, 0, sizeof(pi));
    if (CreateProcessA(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    }
}

#endif // _WIN32
