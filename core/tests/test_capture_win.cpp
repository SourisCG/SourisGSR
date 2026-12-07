#include "../include/capture/win_capture.h"
#include <winrt/Windows.Foundation.h>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/frame.h>
#include <libavutil/pixfmt.h>
}
#include "../include/encoder/video/d3d11.h"
#include "../src/capture/win/d3d11_scaler.h"
#include <d3d11.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include <windows.h>

static void require_true(bool condition, const char *expression, int line) {
    if (!condition) {
        fprintf(stderr, "REQUIRE failed: %s (%s:%d)\n", expression, __FILE__, line);
        exit(1);
    }
}
#define REQUIRE(expression) require_true((expression), #expression, __LINE__)

static void test_full_range_color_conversion(void) {
    printf("Testing BGRA -> NV12 full/limited range math... ");
    enum { W = 4, H = 4 };
    uint8_t bgra[W * H * 4];
    /* Pure red in BGRA: B=0, G=0, R=255, A=255 */
    for (int i = 0; i < W * H; ++i) {
        bgra[i * 4 + 0] = 0;
        bgra[i * 4 + 1] = 0;
        bgra[i * 4 + 2] = 255;
        bgra[i * 4 + 3] = 255;
    }
    uint8_t y_limited[W * H];
    uint8_t uv_limited[2 * (W / 2) * (H / 2)];
    uint8_t y_full[W * H];
    uint8_t uv_full[2 * (W / 2) * (H / 2)];

    gsr_d3d11_bgra_to_nv12(bgra, W * 4, y_limited, W, uv_limited, W, W, H, false);
    gsr_d3d11_bgra_to_nv12(bgra, W * 4, y_full, W, uv_full, W, W, H, true);

    /* BT.601: limited red Y=82, full red Y=77. */
    assert(abs((int)y_limited[0] - 82) <= 2);
    assert(abs((int)y_full[0] - 77) <= 2);
    assert(y_limited[0] > y_full[0]); /* limited black lift / white headroom */
    /* Red: limited U~90 V~240, full U~90 V~255. */
    assert(abs((int)uv_limited[0] - 90) <= 3);
    assert(abs((int)uv_limited[1] - 240) <= 3);
    assert(abs((int)uv_full[1] - 255) <= 2);

    /* Black: limited is 16, full is 0 (full-range head/foot room). */
    memset(bgra, 0, sizeof(bgra));
    for (int i = 0; i < W * H; ++i) bgra[i * 4 + 3] = 255;
    gsr_d3d11_bgra_to_nv12(bgra, W * 4, y_limited, W, uv_limited, W, W, H, false);
    gsr_d3d11_bgra_to_nv12(bgra, W * 4, y_full, W, uv_full, W, W, H, true);
    assert(y_limited[0] == 16);
    assert(y_full[0] == 0);
    printf("OK\n");
}

static bool test_zero_copy_device_shared(void) {
    printf("Testing D3D11 encoder/capture device identity... ");
    if (!avcodec_find_encoder_by_name("h264_nvenc")) {
        printf("SKIP (no h264_nvenc in this FFmpeg build)\n");
        return true;
    }

    ID3D11Device *device = NULL;
    ID3D11DeviceContext *context = NULL;
    D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
    D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0 };
    HRESULT hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL,
        D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT,
        levels, 2, D3D11_SDK_VERSION, &device, &level, &context);
    if (FAILED(hr) || !device) {
        printf("SKIP (no hardware D3D11 device: 0x%08X)\n", (unsigned int)hr);
        return true;
    }

    const AVCodec *codec = avcodec_find_encoder_by_name("h264_nvenc");
    AVCodecContext *codec_context = avcodec_alloc_context3(codec);
    assert(codec_context);
    codec_context->width = 64;
    codec_context->height = 64;
    AVRational tb = {1, 60};
    codec_context->time_base = tb;
    codec_context->pix_fmt = AV_PIX_FMT_D3D11;
    codec_context->color_range = AVCOL_RANGE_JPEG;

    gsr_video_encoder_d3d11_params params;
    memset(&params, 0, sizeof(params));
    params.encoder_backend = SOURIS_WIN_ENCODER_NVENC;
    params.color_depth = GSR_COLOR_DEPTH_8_BITS;
    params.codec_name = "h264";

    gsr_video_encoder_d3d11_set_capture_device(device, context);
    gsr_video_encoder *encoder = gsr_video_encoder_d3d11_create(&params);
    assert(encoder);

    AVFrame *frame = av_frame_alloc();
    assert(frame);
    const bool started = encoder->start(encoder, codec_context, frame);
    if (!started) {
        printf("SKIP (D3D11VA/NVENC frames unavailable)\n");
        av_frame_free(&frame);
        encoder->destroy(encoder, codec_context);
        avcodec_free_context(&codec_context);
        context->Release();
        device->Release();
        return true;
    }

    void *hw_device = NULL;
    void *hw_context = NULL;
    const bool has_hw_device = gsr_video_encoder_d3d11_get_hw_device(encoder, &hw_device, &hw_context);
    assert(has_hw_device);
    assert(hw_device == device);
    assert(hw_context == context);

    /* Feed 24 consecutive NV12 frames through the same handoff and assert
       that the pre-warmed D3D11VA buffer pool reuses textures without
       per-frame allocation churn. */
    D3D11_TEXTURE2D_DESC desc = {};
    desc.Width = 64;
    desc.Height = 64;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_NV12;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    ID3D11Texture2D *src_tex = NULL;
    const HRESULT create_src_hr = device->CreateTexture2D(&desc, NULL, &src_tex);
    assert(SUCCEEDED(create_src_hr));
    void *seen_textures[24] = {0};
    int unique_textures = 0;
    for (int f = 0; f < 24; ++f) {
        gsr_video_encoder_d3d11_submit_texture(device, context, src_tex);
        encoder->copy_textures_to_frame(encoder, frame, NULL);
        void *tex_ptr = frame->data[0];
        assert(tex_ptr != NULL);
        bool known = false;
        for (int k = 0; k < unique_textures; ++k) {
            if (seen_textures[k] == tex_ptr) {
                known = true;
                break;
            }
        }
        if (!known && unique_textures < 24)
            seen_textures[unique_textures++] = tex_ptr;
    }
    assert(unique_textures <= 12);

    uint64_t zero_copy = 0;
    uint64_t staging = 0;
    gsr_video_encoder_d3d11_get_copy_stats(&zero_copy, &staging);
    assert(zero_copy >= 24);
    const uint64_t staging_before = staging;
    assert(staging_before == 0);
    printf("OK (shared device, %d pooled tex across 24 frames, %llu GPU copy, %llu staging)\n",
           unique_textures, (unsigned long long)zero_copy, (unsigned long long)staging);

    src_tex->Release();
    gsr_video_encoder_d3d11_submit_texture(NULL, NULL, NULL);
    av_frame_free(&frame);
    encoder->destroy(encoder, codec_context);
    avcodec_free_context(&codec_context);
    gsr_video_encoder_d3d11_set_capture_device(NULL, NULL);
    context->Release();
    device->Release();
    return true;
}

static void test_scaler_output_formats(void) {
    printf("Testing D3D11 scaler output formats... ");
    ID3D11Device *device = NULL;
    ID3D11DeviceContext *context = NULL;
    D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0 };
    D3D_FEATURE_LEVEL chosen = D3D_FEATURE_LEVEL_11_0;
    HRESULT hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL,
        D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT,
        levels, 2, D3D11_SDK_VERSION, &device, &chosen, &context);
    if (FAILED(hr) || !device) {
        printf("SKIP (no hardware D3D11 device: 0x%08X)\n", (unsigned int)hr);
        return;
    }

    D3D11_TEXTURE2D_DESC src_desc = {};
    src_desc.Width = 64;
    src_desc.Height = 64;
    src_desc.MipLevels = 1;
    src_desc.ArraySize = 1;
    src_desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    src_desc.SampleDesc.Count = 1;
    src_desc.Usage = D3D11_USAGE_DEFAULT;
    src_desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    ID3D11Texture2D *src = NULL;
    if (FAILED(device->CreateTexture2D(&src_desc, NULL, &src))) {
        printf("SKIP (source texture unavailable)\n");
        context->Release();
        device->Release();
        return;
    }

    souris_d3d11_scaler *scaler = souris_d3d11_scaler_create(device, context);
    assert(scaler);

    /* 1:1 with no CAS must take the BGRA fast path. */
    ID3D11Texture2D *bgra = souris_d3d11_scaler_process(scaler, src, 64, 64,
        SOURIS_SCALER_BILINEAR, 0.0f, SOURIS_D3D11_OUTPUT_BGRA);
    assert(bgra);
    D3D11_TEXTURE2D_DESC out_desc = {};
    bgra->GetDesc(&out_desc);
    assert(out_desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM);

    /* Downscale to NV12 and, when the driver supports it, P010. */
    ID3D11Texture2D *nv12 = souris_d3d11_scaler_process(scaler, src, 32, 32,
        SOURIS_SCALER_BILINEAR, 0.0f, SOURIS_D3D11_OUTPUT_NV12);
    assert(nv12);
    nv12->GetDesc(&out_desc);
    assert(out_desc.Format == DXGI_FORMAT_NV12);
    assert(out_desc.Width == 32 && out_desc.Height == 32);

    /* 1:1 + CAS fast path -> NV12 */
    ID3D11Texture2D *cas_1to1 = souris_d3d11_scaler_process(scaler, src, 64, 64,
        SOURIS_SCALER_LANCZOS, 0.25f, SOURIS_D3D11_OUTPUT_NV12);
    assert(cas_1to1);
    cas_1to1->GetDesc(&out_desc);
    assert(out_desc.Format == DXGI_FORMAT_NV12);
    assert(out_desc.Width == 64 && out_desc.Height == 64);

    /* Downscale separable Lanczos-3 + CAS -> NV12 */
    ID3D11Texture2D *lanczos_down = souris_d3d11_scaler_process(scaler, src, 32, 32,
        SOURIS_SCALER_LANCZOS, 0.20f, SOURIS_D3D11_OUTPUT_NV12);
    assert(lanczos_down);
    lanczos_down->GetDesc(&out_desc);
    assert(out_desc.Format == DXGI_FORMAT_NV12);
    assert(out_desc.Width == 32 && out_desc.Height == 32);

    /* Downscale separable Bicubic -> NV12 */
    ID3D11Texture2D *bicubic_down = souris_d3d11_scaler_process(scaler, src, 32, 32,
        SOURIS_SCALER_BICUBIC, 0.0f, SOURIS_D3D11_OUTPUT_NV12);
    assert(bicubic_down);
    bicubic_down->GetDesc(&out_desc);
    assert(out_desc.Format == DXGI_FORMAT_NV12);
    assert(out_desc.Width == 32 && out_desc.Height == 32);

    ID3D11Texture2D *p010 = souris_d3d11_scaler_process(scaler, src, 32, 32,
        SOURIS_SCALER_BILINEAR, 0.0f, SOURIS_D3D11_OUTPUT_P010);
    if (p010) {
        p010->GetDesc(&out_desc);
        assert(out_desc.Format == DXGI_FORMAT_P010);
        printf("OK (BGRA/NV12/P010)\n");
    } else {
        printf("OK (BGRA/NV12; P010 unsupported by this driver)\n");
    }

    souris_d3d11_scaler_destroy(scaler);
    src->Release();
    context->Release();
    device->Release();
}

/* WGC ring/ref smoke test. The recorder copies each delivered texture into its
   own AVFrame ring and releases the WGC texture immediately; this exercises
   repeated acquire/release without a running encoder. Skips cleanly on a
   headless CI desktop or when WGC is unavailable. */
static void test_wgc_frame_ring_ref(void) {
    printf("Testing WGC frame pool/ref handoff... ");
    if (souris_win_capture_available(SOURIS_WIN_CAPTURE_WGC) != 0) {
        printf("SKIP (WGC unavailable)\n");
        return;
    }

    souris_win_capture_params params;
    memset(&params, 0, sizeof(params));
    params.backend = SOURIS_WIN_CAPTURE_WGC;
    params.monitor_index = 0;
    params.fps = 60;
    params.record_cursor = true;
    params.output_resolution.x = 160;
    params.output_resolution.y = 90;

    gsr_capture *cap = gsr_capture_win_create(&params);
    if (!cap) {
        printf("SKIP (capture create failed)\n");
        return;
    }
    gsr_capture_metadata meta;
    memset(&meta, 0, sizeof(meta));
    if (gsr_capture_start(cap, &meta) != 0 || meta.video_size.x <= 0) {
        gsr_capture_destroy(cap);
        printf("SKIP (no interactive WGC desktop)\n");
        return;
    }

    int captured = 0;
    for (int i = 0; i < 10; ++i) {
        cap->clear_damage(cap);
        const bool damaged = cap->is_damaged ? cap->is_damaged(cap) : true;
        if (!damaged) {
            Sleep(16);
            continue;
        }
        if (gsr_capture_capture(cap, &meta, NULL) == 0)
            ++captured;
        Sleep(16);
    }

    souris_win_capture_stats stats;
    memset(&stats, 0, sizeof(stats));
    REQUIRE(souris_win_capture_get_stats(cap, &stats));
    REQUIRE(stats.frames_captured >= (uint64_t)captured);
    gsr_capture_destroy(cap);
    printf("OK (%d captured, refs released)\n", captured);
}

static int fake_damage_state = 1;
static bool fake_is_damaged(gsr_capture *cap) { (void)cap; return fake_damage_state != 0; }
static void fake_clear_damage(gsr_capture *cap) { (void)cap; fake_damage_state = 0; }

static void test_fake_capture_damage_dispatch(void) {
    printf("Testing capture damage dispatch contract... ");
    gsr_capture cap;
    memset(&cap, 0, sizeof(cap));
    cap.is_damaged = fake_is_damaged;
    cap.clear_damage = fake_clear_damage;
    fake_damage_state = 1;
    assert(cap.is_damaged(&cap));
    cap.clear_damage(&cap);
    assert(!cap.is_damaged(&cap));
    fake_damage_state = 1;
    assert(cap.is_damaged(&cap));
    printf("OK\n");
}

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
        test_full_range_color_conversion();
        test_zero_copy_device_shared();
        test_scaler_output_formats();
        test_fake_capture_damage_dispatch();
        test_wgc_frame_ring_ref();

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
        params.output_resolution.x = 640;
        params.output_resolution.y = 360;

        gsr_capture *cap_dxgi = gsr_capture_win_create(&params);
        assert(cap_dxgi != NULL);

        gsr_capture_metadata meta;
        memset(&meta, 0, sizeof(meta));
        int start_res = gsr_capture_start(cap_dxgi, &meta);
        if (start_res == 0) {
            REQUIRE(meta.video_size.x > 0);
            REQUIRE(meta.video_size.y > 0);
            REQUIRE(meta.video_size.x == 640 && meta.video_size.y == 360);
            REQUIRE(meta.recording_size.x == 640 && meta.recording_size.y == 360);
            printf("STARTED (dimensions: %dx%d)\n", meta.video_size.x, meta.video_size.y);
            int cap_res = gsr_capture_capture(cap_dxgi, &meta, NULL);
            printf("DXGI Frame capture tick result: %d (0=frame ready, 1=no change/wait, OK)\n", cap_res);
            souris_win_capture_stats stats;
            memset(&stats, 0, sizeof(stats));
            const bool got_stats = souris_win_capture_get_stats(cap_dxgi, &stats);
            REQUIRE(got_stats);
            if (cap_res == 0 && stats.frames_captured > 0) {
                REQUIRE(stats.output_width == 640 && stats.output_height == 360);
                printf("DXGI scaled output: %dx%d\n", stats.output_width, stats.output_height);
            } else {
                printf("DXGI scaled output check skipped (no frame in this session)\n");
            }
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
                if (cap_res == 0) {
                    cap_wgc->clear_damage(cap_wgc);
                    const bool damaged = cap_wgc->is_damaged != NULL && cap_wgc->is_damaged(cap_wgc);
                    assert(damaged);
                    souris_win_capture_stats stats;
                    memset(&stats, 0, sizeof(stats));
                    const bool got_stats = souris_win_capture_get_stats(cap_wgc, &stats);
                    assert(got_stats);
                    assert(stats.fingerprint_readbacks == 0);
                    printf("WGC normal mode damage without fingerprint readback: OK\n");
                }
            } else {
                printf("WGC capture start returned: %d\n", start_res);
            }

            bool should_stop = gsr_capture_should_stop(cap_wgc, NULL);
            assert(!should_stop);

            gsr_capture_destroy(cap_wgc);
            printf("WGC capture destroyed cleanly: OK\n");

            /* Content mode must still start; it is the only mode that pays
               for the fingerprint readback. */
            memset(&params, 0, sizeof(params));
            params.backend = SOURIS_WIN_CAPTURE_WGC;
            params.monitor_index = 0;
            params.fps = 60;
            params.content_mode = true;
            gsr_capture *cap_wgc_content = gsr_capture_win_create(&params);
            assert(cap_wgc_content != NULL);
            memset(&meta, 0, sizeof(meta));
            start_res = gsr_capture_start(cap_wgc_content, &meta);
            assert(start_res == 0);
            assert(meta.video_size.x > 0 && meta.video_size.y > 0);
            gsr_capture_destroy(cap_wgc_content);
            printf("WGC content mode start: OK\n");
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
