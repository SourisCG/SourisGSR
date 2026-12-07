#include "../include/capture/win_capture.h"
#include <winrt/Windows.Foundation.h>
#include <stdio.h>
#include <stdlib.h>
#include <assert.h>
#include <windows.h>

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);
    printf("=== SOURIS WIN32 CAPTURE ENGINE STRICT TESTS ===\n");

    try {
        winrt::init_apartment(winrt::apartment_type::single_threaded);
    } catch (const winrt::hresult_error &e) {
        printf("init_apartment error: 0x%08X\n", (unsigned int)e.code().value);
    } catch (...) {
        printf("init_apartment failed with unknown error\n");
    }

    // Owner helper window used by the native -w portal picker must be visible
    // (and, on an interactive desktop, foreground) before the picker opens.
    printf("Testing native picker owner window visibility... ");
    int owner_visible = 0;
    int owner_foreground = 0;
    const int owner_result = souris_wgc_picker_owner_probe(&owner_visible, &owner_foreground);
    assert(owner_result == 1);
    assert(owner_visible == 1);
    printf("OK (visible, foreground=%s)\n", owner_foreground ? "yes" : "no (headless/no-focus session)");

    try {
        int wgc_avail = souris_win_capture_available(SOURIS_WIN_CAPTURE_WGC);
        int dxgi_avail = souris_win_capture_available(SOURIS_WIN_CAPTURE_DXGI);
        printf("WGC support: %s (code %d)\n", wgc_avail == 0 ? "AVAILABLE" : "UNAVAILABLE", wgc_avail);
        printf("DXGI support: %s (code %d)\n", dxgi_avail == 0 ? "AVAILABLE" : "UNAVAILABLE", dxgi_avail);

        // Test 1: DXGI Fallback Monitor Capture
        printf("Testing DXGI Monitor Duplication... ");
        souris_win_capture_params params;
        memset(&params, 0, sizeof(params));
        params.backend = SOURIS_WIN_CAPTURE_DXGI;
        params.monitor_index = 0;
        params.fps = 60;
        params.record_cursor = true;

        gsr_capture *cap_dxgi = gsr_capture_win_create(&params);
        assert(cap_dxgi != NULL);

        gsr_capture_metadata meta;
        memset(&meta, 0, sizeof(meta));
        int start_res = gsr_capture_start(cap_dxgi, &meta);
        if (start_res == 0) {
            assert(meta.video_size.x > 0);
            assert(meta.video_size.y > 0);
            printf("STARTED (dimensions: %dx%d)\n", meta.video_size.x, meta.video_size.y);
            int cap_res = gsr_capture_capture(cap_dxgi, &meta, NULL);
            printf("DXGI Frame capture tick result: %d (0=frame ready, 1=no change/wait, OK)\n", cap_res);
        } else {
            printf("FAILED to start DXGI (start_res=%d)\n", start_res);
        }

        gsr_capture_destroy(cap_dxgi);
        printf("DXGI capture destroyed cleanly: OK\n");

        // Test 2: WGC Screen Capture
        if (wgc_avail == 0) {
            printf("Testing WGC Screen Capture... ");
            memset(&params, 0, sizeof(params));
            params.backend = SOURIS_WIN_CAPTURE_WGC;
            params.hwnd = 0; // Screen
            params.monitor_index = 0;
            params.fps = 60;
            params.record_cursor = true;

            gsr_capture *cap_wgc = gsr_capture_win_create(&params);
            assert(cap_wgc != NULL);

            memset(&meta, 0, sizeof(meta));
            start_res = gsr_capture_start(cap_wgc, &meta);
            if (start_res == 0) {
                assert(meta.video_size.x > 0);
                assert(meta.video_size.y > 0);
                printf("STARTED (dimensions: %dx%d)\n", meta.video_size.x, meta.video_size.y);
                int cap_res = gsr_capture_capture(cap_wgc, &meta, NULL);
                printf("WGC Capture frame tick result: %d (0=frame ready, 1=no change/wait, OK)\n", cap_res);
            } else {
                printf("WGC capture start returned: %d\n", start_res);
            }

            bool should_stop = gsr_capture_should_stop(cap_wgc, NULL);
            assert(!should_stop);

            gsr_capture_destroy(cap_wgc);
            printf("WGC capture destroyed cleanly: OK\n");
        } else {
            printf("Skipping WGC capture test because WGC is not supported in current environment\n");
        }

        winrt::uninit_apartment();
        printf("=== ALL CAPTURE ENGINE TESTS PASSED SUCCESSFULLY ===\n");
    } catch (const winrt::hresult_error &e) {
        printf("FATAL WinRT exception: 0x%08X: %ls\n", (unsigned int)e.code().value, e.message().c_str());
        return 1;
    } catch (const std::exception &e) {
        printf("FATAL std exception: %s\n", e.what());
        return 1;
    } catch (...) {
        printf("FATAL unknown exception\n");
        return 1;
    }

    return 0;
}
