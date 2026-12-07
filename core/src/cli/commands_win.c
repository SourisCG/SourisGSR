#ifdef _WIN32

#define COBJMACROS
#include "../../include/cli/commands.h"
#include "../../include/codec_query/win.h"
#include "../../include/sound.h"
#include "../../include/log.h"
#include <windows.h>
#include <mmdeviceapi.h>
#include <audiopolicy.h>
#include <tlhelp32.h>
#include <dxgi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>

extern int souris_wgc_is_supported(void);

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
#define MAX_ENUM_APP_NAME_SIZE 256

typedef struct {
    DWORD pid;
    char name[MAX_ENUM_APP_NAME_SIZE];
} enum_app_entry;

typedef struct {
    enum_app_entry entries[MAX_ENUM_APP_PIDS];
    size_t num_entries;
} enum_app_ctx;

/* App names are round-tripped through the -a parser, where '|' is the
   delimiter for per-input options (e.g. app:discord.exe|vol=80). Replace it
   with '_' and drop other control characters so names stay parseable. */
static void sanitize_app_name(char *name) {
    char *write = name;
    for(const char *read = name; *read; ++read) {
        const unsigned char c = (unsigned char)*read;
        if(c == '|') {
            *write++ = '_';
        } else if(c >= 0x20 && c != 0x7f) {
            *write++ = *read;
        }
    }
    *write = '\0';
}

static void app_name_from_path(const char *path, char *out_name, size_t out_name_size) {
    const char *base = path;
    for(const char *p = path; *p; ++p) {
        if(*p == '\\' || *p == '/')
            base = p + 1;
    }
    snprintf(out_name, out_name_size, "%s", base);
    sanitize_app_name(out_name);
}

static bool process_name_from_pid(DWORD pid, char *out_name, size_t out_name_size) {
    out_name[0] = '\0';
    if(pid == 0 || out_name_size == 0)
        return false;

    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if(process) {
        char path[MAX_PATH];
        DWORD path_size = (DWORD)sizeof(path);
        if(QueryFullProcessImageNameA(process, 0, path, &path_size)) {
            app_name_from_path(path, out_name, out_name_size);
            CloseHandle(process);
            return out_name[0] != '\0';
        }
        CloseHandle(process);
    }

    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if(snapshot == INVALID_HANDLE_VALUE)
        return false;

    PROCESSENTRY32W entry;
    memset(&entry, 0, sizeof(entry));
    entry.dwSize = sizeof(entry);
    bool found = false;
    if(Process32FirstW(snapshot, &entry)) {
        do {
            if(entry.th32ProcessID == pid) {
                WideCharToMultiByte(CP_UTF8, 0, entry.szExeFile, -1, out_name, (int)out_name_size, NULL, NULL);
                sanitize_app_name(out_name);
                found = out_name[0] != '\0';
                break;
            }
        } while(Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return found;
}

static void enum_app_add(enum_app_ctx *ctx, DWORD pid, const char *fallback_name) {
    if(pid == 0)
        return;

    for(size_t i = 0; i < ctx->num_entries; ++i) {
        if(ctx->entries[i].pid == pid)
            return;
    }
    if(ctx->num_entries >= MAX_ENUM_APP_PIDS)
        return;

    enum_app_entry *entry = &ctx->entries[ctx->num_entries++];
    entry->pid = pid;
    if(!process_name_from_pid(pid, entry->name, sizeof(entry->name))) {
        snprintf(entry->name, sizeof(entry->name), "%s", fallback_name ? fallback_name : "unknown");
        sanitize_app_name(entry->name);
    }
}

static BOOL CALLBACK enum_app_window_cb(HWND hwnd, LPARAM lp) {
    enum_app_ctx *ctx = (enum_app_ctx*)lp;
    if(!IsWindowVisible(hwnd))
        return TRUE;

    char title[256];
    int title_len = GetWindowTextA(hwnd, title, sizeof(title));
    if(title_len <= 0)
        return TRUE;

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    enum_app_add(ctx, pid, title);
    return TRUE;
}

/* CLSID/IIDs defined locally so the C build doesn't depend on uuid.lib
   providing the audio session interface IIDs. */
static const GUID g_clsid_mmdevice_enumerator = {0xBCDE0395, 0xE52F, 0x467C, {0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E}};
static const GUID g_iid_mmdevice_enumerator = {0xA95664D2, 0x9614, 0x4F35, {0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6}};
static const GUID g_iid_audio_session_manager2 = {0x77AA99A0, 0x1BD6, 0x484F, {0x8B, 0xC7, 0x2C, 0x65, 0x4C, 0x9A, 0x9B, 0x6F}};
static const GUID g_iid_audio_session_control2 = {0xbfb7ff88, 0x7239, 0x4fc9, {0x8f, 0xa2, 0x07, 0xc9, 0x50, 0xbe, 0x9c, 0x6d}};

static void enum_app_audio_sessions(enum_app_ctx *ctx) {
    IMMDeviceEnumerator *enumerator = NULL;
    if(FAILED(CoCreateInstance(&g_clsid_mmdevice_enumerator, NULL, CLSCTX_ALL, &g_iid_mmdevice_enumerator, (void**)&enumerator)) || !enumerator)
        return;

    IMMDevice *device = NULL;
    if(FAILED(IMMDeviceEnumerator_GetDefaultAudioEndpoint(enumerator, eRender, eConsole, &device)) || !device) {
        IMMDeviceEnumerator_Release(enumerator);
        return;
    }

    IAudioSessionManager2 *manager = NULL;
    if(FAILED(IMMDevice_Activate(device, &g_iid_audio_session_manager2, CLSCTX_ALL, NULL, (void**)&manager)) || !manager) {
        IMMDevice_Release(device);
        IMMDeviceEnumerator_Release(enumerator);
        return;
    }

    IAudioSessionEnumerator *sessions = NULL;
    if(SUCCEEDED(IAudioSessionManager2_GetSessionEnumerator(manager, &sessions)) && sessions) {
        int session_count = 0;
        if(SUCCEEDED(IAudioSessionEnumerator_GetCount(sessions, &session_count))) {
            for(int i = 0; i < session_count; ++i) {
                IAudioSessionControl *control = NULL;
                if(FAILED(IAudioSessionEnumerator_GetSession(sessions, i, &control)) || !control)
                    continue;

                IAudioSessionControl2 *control2 = NULL;
                if(SUCCEEDED(IAudioSessionControl_QueryInterface(control, &g_iid_audio_session_control2, (void**)&control2)) && control2) {
                    DWORD pid = 0;
                    if(SUCCEEDED(IAudioSessionControl2_GetProcessId(control2, &pid)))
                        enum_app_add(ctx, pid, "audio-session");
                    IAudioSessionControl2_Release(control2);
                }
                IAudioSessionControl_Release(control);
            }
        }
        IAudioSessionEnumerator_Release(sessions);
    }

    IAudioSessionManager2_Release(manager);
    IMMDevice_Release(device);
    IMMDeviceEnumerator_Release(enumerator);
}

int list_application_audio_command(void *userdata) {
    (void)userdata;

    const HRESULT com_hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);

    enum_app_ctx ctx;
    memset(&ctx, 0, sizeof(ctx));
    /* Apps that are producing audio... */
    enum_app_audio_sessions(&ctx);
    /* ...plus every visible window (deduplicated by pid) so idle apps can be
       picked for per-app audio too. */
    EnumWindows(enum_app_window_cb, (LPARAM)&ctx);

    /* Print one clean app name per executable. The UI passes these back as
       app:<name> (optionally app:<name>|vol=NN), and the WASAPI process
       loopback resolves them by exe name, so '|' must never appear here. */
    for(size_t i = 0; i < ctx.num_entries; ++i) {
        const char *name = ctx.entries[i].name;
        if(name[0] == '\0')
            continue;

        bool duplicate = false;
        for(size_t j = 0; j < i; ++j) {
            if(ctx.entries[j].name[0] != '\0' && _stricmp(ctx.entries[j].name, name) == 0) {
                duplicate = true;
                break;
            }
        }
        if(!duplicate)
            puts(name);
    }

    if(com_hr == S_OK || com_hr == S_FALSE)
        CoUninitialize();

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
    if(souris_wgc_is_supported() == 0)
        puts("portal");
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

    gsr_supported_video_codecs supported_video_codecs;
    souris_win_encoder selected = SOURIS_WIN_ENCODER_AUTO;
    gsr_get_supported_video_codecs_win(&supported_video_codecs, &selected);

    gsr_supported_video_codecs supported_video_codecs_vulkan;
    gsr_get_supported_video_codecs_vulkan_win(&supported_video_codecs_vulkan);

    const bool h264_software_supported = (avcodec_find_encoder_by_name("libx264") != NULL);
    gsr_supported_video_codec h264_software_codec;
    memset(&h264_software_codec, 0, sizeof(h264_software_codec));
    h264_software_codec.supported = h264_software_supported;
    h264_software_codec.yuv444.supported = h264_software_supported;

    struct {
        const char *name;
        const gsr_supported_video_codec *codec;
    } const video_codecs[] = {
        { "h264",              &supported_video_codecs.h264 },
        { "h264_software",     &h264_software_codec },
        { "hevc",              &supported_video_codecs.hevc },
        { "hevc_hdr",          &supported_video_codecs.hevc_hdr },
        { "hevc_10bit",        &supported_video_codecs.hevc_10bit },
        { "av1",               &supported_video_codecs.av1 },
        { "av1_hdr",           &supported_video_codecs.av1_hdr },
        { "av1_10bit",         &supported_video_codecs.av1_10bit },
        { "vp8",               &supported_video_codecs.vp8 },
        { "vp9",               &supported_video_codecs.vp9 },
        { "h264_vulkan",       &supported_video_codecs_vulkan.h264 },
        { "hevc_vulkan",       &supported_video_codecs_vulkan.hevc },
        { "hevc_hdr_vulkan",   &supported_video_codecs_vulkan.hevc_hdr },
        { "hevc_10bit_vulkan", &supported_video_codecs_vulkan.hevc_10bit },
        { "av1_vulkan",        &supported_video_codecs_vulkan.av1 },
        { "av1_hdr_vulkan",    &supported_video_codecs_vulkan.av1_hdr },
        { "av1_10bit_vulkan",  &supported_video_codecs_vulkan.av1_10bit },
    };
    const int num_video_codecs = (int)(sizeof(video_codecs) / sizeof(video_codecs[0]));

    puts("section=video_codecs");
    for (int i = 0; i < num_video_codecs; ++i) {
        if (video_codecs[i].codec->supported)
            puts(video_codecs[i].name);
    }

    puts("section=video_yuv444");
    for (int i = 0; i < num_video_codecs; ++i) {
        if (video_codecs[i].codec->supported && video_codecs[i].codec->yuv444.supported)
            puts(video_codecs[i].name);
    }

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
    if (av_guess_format("whip", NULL, NULL))
        puts("whip");

    puts("section=capture_options");
    puts("screen");
    puts("window");
    puts("focused");
    puts("region");
    if(souris_wgc_is_supported() == 0)
        puts("portal");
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
