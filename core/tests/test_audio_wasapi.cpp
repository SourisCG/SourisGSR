#include "../include/sound.h"
#include "../include/souris_win_audio.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include <windows.h>
#include <math.h>

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    printf("=== SOURIS WIN32 WASAPI AUDIO SUBSYSTEM STRICT TESTS ===\n");

    HRESULT hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    assert(SUCCEEDED(hr));

    // Test 0: Audio backend availability & kind names
    assert(strcmp(souris_win_audio_kind_name(SOURIS_WIN_AUDIO_SYSTEM_LOOPBACK), "wasapi_loopback") == 0);
    assert(strcmp(souris_win_audio_kind_name(SOURIS_WIN_AUDIO_MIC), "wasapi_mic") == 0);
    assert(strcmp(souris_win_audio_kind_name(SOURIS_WIN_AUDIO_APP_LOOPBACK), "wasapi_app") == 0);
    (void)souris_win_audio_available(SOURIS_WIN_AUDIO_SYSTEM_LOOPBACK);
    (void)souris_win_audio_available(SOURIS_WIN_AUDIO_MIC);
    (void)souris_win_audio_available(SOURIS_WIN_AUDIO_APP_LOOPBACK);

    // Test 1: Audio Device Enumeration
    printf("Enumerating audio endpoints on Windows...\n");
    gsr_audio_devices devices;
    get_pulseaudio_inputs(&devices);

    printf("Default Output: %s\n", devices.default_output);
    printf("Default Input: %s\n", devices.default_input);
    printf("Detected %zu audio endpoint(s):\n", devices.num_items);
    for (size_t i = 0; i < devices.num_items; ++i) {
        printf("  [%zu] %s (Desc: %s)\n", i, devices.items[i].name, devices.items[i].description);
    }
    if (devices.num_items == 0) {
        printf("SKIP: no Windows audio endpoints available (headless environment)\n");
        gsr_audio_devices_deinit(&devices);
        CoUninitialize();
        return 0;
    }

    // Test 2: System Loopback Audio Capture
    printf("Testing System Loopback Audio Capture (Speakers/Headphones)... ");
    SoundDevice loopback_dev;
    memset(&loopback_dev, 0, sizeof(loopback_dev));

    int res = sound_device_get_by_name(&loopback_dev, NULL, "default_output", NULL, 2, 1024, GSR_AUDIO_FORMAT_F32);
    if (res == 0) {
        assert(loopback_dev.handle != NULL);
        assert(loopback_dev.frames == 1024);
        printf("OPENED (1024 frames period)\n");

        sound_device_flush(&loopback_dev);

        // Read 3 chunks of audio
        for (int chunk = 0; chunk < 3; ++chunk) {
            void *buffer = NULL;
            double latency = 0.0;
            int frames = sound_device_read_next_chunk(&loopback_dev, &buffer, 0.2, &latency);
            assert(frames == 1024);
            assert(buffer != NULL);

            // Compute peak amplitude
            float *fbuf = (float*)buffer;
            float max_amp = 0.0f;
            for (int i = 0; i < 1024 * 2; ++i) {
                float val = fabsf(fbuf[i]);
                if (val > max_amp) max_amp = val;
            }
            printf("  Chunk %d: read %d frames (latency: %.4f s, peak: %.4f)\n", chunk, frames, latency, max_amp);
        }

        sound_device_close(&loopback_dev);
        printf("System Loopback audio closed cleanly: OK\n");
    } else {
        printf("Skipping loopback audio test (no render device available)\n");
    }

    // Test 3: Microphone Audio Capture
    printf("Testing Microphone Input Audio Capture... ");
    SoundDevice mic_dev;
    memset(&mic_dev, 0, sizeof(mic_dev));

    res = sound_device_get_by_name(&mic_dev, NULL, "default_input", NULL, 2, 1024, GSR_AUDIO_FORMAT_F32);
    if (res == 0) {
        assert(mic_dev.handle != NULL);
        assert(mic_dev.frames == 1024);
        printf("OPENED (1024 frames period)\n");

        void *buffer = NULL;
        double latency = 0.0;
        int frames = sound_device_read_next_chunk(&mic_dev, &buffer, 0.2, &latency);
        assert(frames == 1024);
        assert(buffer != NULL);

        sound_device_close(&mic_dev);
        printf("Microphone audio closed cleanly: OK\n");
    } else {
        printf("No active microphone found or capture endpoint disabled (OK on some desktop PCs)\n");
    }

    gsr_audio_devices_deinit(&devices);
    CoUninitialize();

    printf("=== ALL WASAPI AUDIO TESTS PASSED SUCCESSFULLY ===\n");
    return 0;
}
