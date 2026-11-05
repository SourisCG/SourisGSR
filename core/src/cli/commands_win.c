#ifdef _WIN32

#include "../../include/cli/commands.h"
#include "../../include/codec_query/win.h"
#include "../../include/sound.h"
#include "../../include/log.h"
#include <windows.h>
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

int list_application_audio_command(void *userdata) {
    (void)userdata;
    puts("system");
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

int info_command(void *userdata) {
    (void)userdata;
    puts("section=system_info");
    puts("display_server|win32");
    puts("supports_app_audio|yes");
    puts("is_steam_deck|no");
    printf("gsr_version|%s\n", GSR_VERSION);

    puts("section=gpu_info");
    puts("vendor|nvidia");
    puts("card_path|\\\\.\\DISPLAY1");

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
