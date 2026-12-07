#include "../include/codec_query/win.h"
#include "../include/encoder/video/souris_win_encode.h"
#include "../include/recorder/win_encoder_settings.h"
#include <libavcodec/avcodec.h>
#include <libavutil/dict.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

static const char* dict_get(AVDictionary *dict, const char *key) {
    AVDictionaryEntry *entry = av_dict_get(dict, key, NULL, 0);
    return entry ? entry->value : NULL;
}

static void assert_dict_value(AVDictionary *dict, const char *key, const char *expected) {
    const char *actual = dict_get(dict, key);
    if(!actual || strcmp(actual, expected) != 0) {
        fprintf(stderr, "encoder option mismatch: %s expected=%s actual=%s\n",
                key, expected, actual ? actual : "(missing)");
        assert(0 && "encoder option mismatch");
    }
}

static void test_low_latency_options(void) {
    AVDictionary *options = NULL;

    gsr_win_encoder_apply_low_latency(&options, GSR_WIN_VENDOR_NVIDIA, GSR_WIN_CODEC_H264, false, false, false);
    assert_dict_value(options, "preset", "p1");
    assert_dict_value(options, "tune", "ll");
    assert_dict_value(options, "rc-lookahead", "0");
    assert_dict_value(options, "multipass", "disabled");
    assert_dict_value(options, "bf", "0");
    assert_dict_value(options, "surfaces", "12");
    assert_dict_value(options, "delay", "2");
    av_dict_free(&options);

    gsr_win_encoder_apply_low_latency(&options, GSR_WIN_VENDOR_NVIDIA, GSR_WIN_CODEC_H264, false, false, true);
    assert_dict_value(options, "preset", "p1");
    assert_dict_value(options, "surfaces", "4");
    assert_dict_value(options, "delay", "0");
    av_dict_free(&options);

    gsr_win_encoder_apply_low_latency(&options, GSR_WIN_VENDOR_NVIDIA, GSR_WIN_CODEC_HEVC, true, false, false);
    assert_dict_value(options, "preset", "p2");
    av_dict_free(&options);

    gsr_win_encoder_apply_low_latency(&options, GSR_WIN_VENDOR_NVIDIA, GSR_WIN_CODEC_AV1, false, true, false);
    assert_dict_value(options, "preset", "p2");
    av_dict_free(&options);

    gsr_win_encoder_apply_low_latency(&options, GSR_WIN_VENDOR_AMD, GSR_WIN_CODEC_H264, false, false, false);
    assert_dict_value(options, "usage", "ultralowlatency");
    assert_dict_value(options, "quality", "speed");
    assert_dict_value(options, "async_depth", "2");
    assert_dict_value(options, "bf", "0");
    av_dict_free(&options);

    gsr_win_encoder_apply_low_latency(&options, GSR_WIN_VENDOR_AMD, GSR_WIN_CODEC_H264, true, false, false);
    assert_dict_value(options, "async_depth", "1");
    av_dict_free(&options);

    gsr_win_encoder_apply_low_latency(&options, GSR_WIN_VENDOR_INTEL, GSR_WIN_CODEC_H264, false, false, false);
    assert_dict_value(options, "preset", "veryfast");
    assert_dict_value(options, "async_depth", "2");
    assert_dict_value(options, "low_power", "0");
    av_dict_free(&options);

    gsr_win_encoder_apply_low_latency(&options, GSR_WIN_VENDOR_INTEL, GSR_WIN_CODEC_HEVC, true, false, false);
    assert_dict_value(options, "low_power", "1");
    assert_dict_value(options, "async_depth", "1");
    av_dict_free(&options);

    gsr_win_encoder_apply_low_latency(&options, GSR_WIN_VENDOR_OTHER, GSR_WIN_CODEC_H264, false, false, false);
    assert_dict_value(options, "scenario", "display");
    assert_dict_value(options, "quality", "speed");
    av_dict_free(&options);

    printf("Windows encoder low-latency dictionaries: OK\n");
}

static void assert_encoder_name(souris_win_encoder enc, const char *codec, const char *expected) {
    const char *actual = souris_win_ffmpeg_encoder_name(enc, codec);
    if(!actual || strcmp(actual, expected) != 0) {
        fprintf(stderr, "encoder name mismatch: enc=%d codec=%s expected=%s actual=%s\n",
                (int)enc, codec, expected, actual ? actual : "(null)");
        assert(0 && "encoder name mismatch");
    }
}

static void test_vendor_codec_mappings(souris_win_encoder enc, const char *h264, const char *hevc,
                                       const char *av1, const char *vp9) {
    assert_encoder_name(enc, "h264", h264);
    assert_encoder_name(enc, "hevc", hevc);
    assert_encoder_name(enc, "h265", hevc);
    assert_encoder_name(enc, "hevc_10bit", hevc);
    assert_encoder_name(enc, "hevc_hdr", hevc);

    assert_encoder_name(enc, "av1", av1);
    assert_encoder_name(enc, "av1_10bit", av1);
    assert_encoder_name(enc, "av1_hdr", av1);

    assert_encoder_name(enc, "vp8", "libvpx");
    assert_encoder_name(enc, "vp9", vp9);

    assert_encoder_name(enc, "h264_vulkan", "h264_vulkan");
    assert_encoder_name(enc, "hevc_vulkan", "hevc_vulkan");
    assert_encoder_name(enc, "hevc_10bit_vulkan", "hevc_vulkan");
    assert_encoder_name(enc, "hevc_hdr_vulkan", "hevc_vulkan");
    assert_encoder_name(enc, "av1_vulkan", "av1_vulkan");
    assert_encoder_name(enc, "av1_10bit_vulkan", "av1_vulkan");
    assert_encoder_name(enc, "av1_hdr_vulkan", "av1_vulkan");

    assert_encoder_name(enc, "h264_software", "libx264");
    assert_encoder_name(enc, "libx264", "libx264");
    assert_encoder_name(enc, "libx265", "libx265");
    assert_encoder_name(enc, "libsvtav1", "libsvtav1");
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    printf("=== SOURIS WIN32 VIDEO ENCODER STRICT TESTS ===\n");

    // Test 1: Codec query & GPU detection
    printf("Querying hardware encoders on Windows... ");
    gsr_supported_video_codecs codecs;
    souris_win_encoder detected_encoder = SOURIS_WIN_ENCODER_AUTO;
    bool ok = gsr_get_supported_video_codecs_win(&codecs, &detected_encoder);
    assert(ok);
    printf("SUCCESS\n");

    printf("Primary detected encoder: ");
    switch(detected_encoder) {
        case SOURIS_WIN_ENCODER_NVENC: printf("NVIDIA NVENC (STABLE)\n"); break;
        case SOURIS_WIN_ENCODER_AMF: printf("AMD AMF (EXPERIMENTAL)\n"); break;
        case SOURIS_WIN_ENCODER_QSV: printf("Intel QuickSync (EXPERIMENTAL)\n"); break;
        case SOURIS_WIN_ENCODER_MF: printf("MediaFoundation (EXPERIMENTAL)\n"); break;
        default: printf("CPU / Software fallback\n"); break;
    }

    printf("H264 supported: %s (max %dx%d)\n",
           codecs.h264.supported ? "YES" : "NO",
           codecs.h264.max_resolution.x, codecs.h264.max_resolution.y);
    printf("HEVC supported: %s (max %dx%d)\n",
           codecs.hevc.supported ? "YES" : "NO",
           codecs.hevc.max_resolution.x, codecs.hevc.max_resolution.y);
    printf("HEVC 10-bit supported: %s\n", codecs.hevc_10bit.supported ? "YES" : "NO");
    printf("HEVC HDR supported: %s\n", codecs.hevc_hdr.supported ? "YES" : "NO");
    printf("AV1 supported: %s\n", codecs.av1.supported ? "YES (RTX 40+)" : "NO (Expected on RTX 30 / Ampere)");
    printf("VP8 supported: %s\n", codecs.vp8.supported ? "YES" : "NO");
    printf("VP9 supported: %s\n", codecs.vp9.supported ? "YES" : "NO");

    // Since our hardware is an RTX 3060, NVENC and H264+HEVC MUST be supported
    assert(codecs.h264.supported);
    assert(codecs.hevc.supported);
    assert(codecs.hevc_10bit.supported);
    assert(codecs.hevc_hdr.supported);
    assert(detected_encoder == SOURIS_WIN_ENCODER_NVENC);

    // VP8/VP9 must be reported on every vendor when FFmpeg has libvpx.
    assert(codecs.vp8.supported == (avcodec_find_encoder_by_name("libvpx") != NULL));
    assert(codecs.vp9.supported == ((avcodec_find_encoder_by_name("vp9_qsv") != NULL) ||
                                    (avcodec_find_encoder_by_name("libvpx-vp9") != NULL)));

    // Test 2: FFmpeg encoder name resolution (all vendors, all codecs)
    printf("Testing full encoder name resolution matrix...\n");
    test_vendor_codec_mappings(SOURIS_WIN_ENCODER_NVENC, "h264_nvenc", "hevc_nvenc", "av1_nvenc", "libvpx-vp9");
    test_vendor_codec_mappings(SOURIS_WIN_ENCODER_AMF, "h264_amf", "hevc_amf", "av1_amf", "libvpx-vp9");
    test_vendor_codec_mappings(SOURIS_WIN_ENCODER_QSV, "h264_qsv", "hevc_qsv", "av1_qsv", "vp9_qsv");
    test_vendor_codec_mappings(SOURIS_WIN_ENCODER_MF, "h264_mf", "hevc_mf", "av1_mf", "libvpx-vp9");

    // AUTO delegates to the detected vendor; if there is no hardware encoder it
    // falls back to the CPU encoders.
    if(detected_encoder == SOURIS_WIN_ENCODER_AUTO) {
        assert_encoder_name(SOURIS_WIN_ENCODER_AUTO, "h264", "libx264");
        assert_encoder_name(SOURIS_WIN_ENCODER_AUTO, "hevc", "libx265");
        assert_encoder_name(SOURIS_WIN_ENCODER_AUTO, "hevc_10bit", "libx265");
        assert_encoder_name(SOURIS_WIN_ENCODER_AUTO, "hevc_hdr", "libx265");
        assert_encoder_name(SOURIS_WIN_ENCODER_AUTO, "av1", "libsvtav1");
        assert_encoder_name(SOURIS_WIN_ENCODER_AUTO, "av1_10bit", "libsvtav1");
        assert_encoder_name(SOURIS_WIN_ENCODER_AUTO, "av1_hdr", "libsvtav1");
        assert_encoder_name(SOURIS_WIN_ENCODER_AUTO, "vp8", "libvpx");
        assert_encoder_name(SOURIS_WIN_ENCODER_AUTO, "vp9", "libvpx-vp9");
    } else {
        assert_encoder_name(SOURIS_WIN_ENCODER_AUTO, "h264",
                            souris_win_ffmpeg_encoder_name(detected_encoder, "h264"));
        assert_encoder_name(SOURIS_WIN_ENCODER_AUTO, "hevc",
                            souris_win_ffmpeg_encoder_name(detected_encoder, "hevc"));
        assert_encoder_name(SOURIS_WIN_ENCODER_AUTO, "hevc_10bit",
                            souris_win_ffmpeg_encoder_name(detected_encoder, "hevc_10bit"));
        assert_encoder_name(SOURIS_WIN_ENCODER_AUTO, "hevc_hdr",
                            souris_win_ffmpeg_encoder_name(detected_encoder, "hevc_hdr"));
        assert_encoder_name(SOURIS_WIN_ENCODER_AUTO, "av1",
                            souris_win_ffmpeg_encoder_name(detected_encoder, "av1"));
        assert_encoder_name(SOURIS_WIN_ENCODER_AUTO, "av1_10bit",
                            souris_win_ffmpeg_encoder_name(detected_encoder, "av1_10bit"));
        assert_encoder_name(SOURIS_WIN_ENCODER_AUTO, "av1_hdr",
                            souris_win_ffmpeg_encoder_name(detected_encoder, "av1_hdr"));
        assert_encoder_name(SOURIS_WIN_ENCODER_AUTO, "vp8", "libvpx");
        assert_encoder_name(SOURIS_WIN_ENCODER_AUTO, "vp9", "libvpx-vp9");
    }
    printf("AUTO -> %s: OK\n", souris_win_ffmpeg_encoder_name(SOURIS_WIN_ENCODER_AUTO, "h264"));

    // Explicit software/Vulkan names must never be rewritten to a vendor codec.
    assert_encoder_name(SOURIS_WIN_ENCODER_AUTO, "h264_software", "libx264");
    assert_encoder_name(SOURIS_WIN_ENCODER_AUTO, "libx265", "libx265");
    assert_encoder_name(SOURIS_WIN_ENCODER_AUTO, "libsvtav1", "libsvtav1");
    assert_encoder_name(SOURIS_WIN_ENCODER_AUTO, "h264_vulkan", "h264_vulkan");
    assert_encoder_name(SOURIS_WIN_ENCODER_AUTO, "hevc_vulkan", "hevc_vulkan");
    assert_encoder_name(SOURIS_WIN_ENCODER_AUTO, "av1_vulkan", "av1_vulkan");

    // Test 3: Low-latency encoder option dictionaries.
    test_low_latency_options();

    // Test 4: Vulkan codec query must reflect FFmpeg's compiled-in encoders.    printf("Testing Vulkan hardware codec query...\n");
    gsr_supported_video_codecs vulkan_codecs;
    const bool has_h264_vulkan = avcodec_find_encoder_by_name("h264_vulkan") != NULL;
    const bool has_hevc_vulkan = avcodec_find_encoder_by_name("hevc_vulkan") != NULL;
    const bool has_av1_vulkan = avcodec_find_encoder_by_name("av1_vulkan") != NULL;
    const bool any_vulkan = has_h264_vulkan || has_hevc_vulkan || has_av1_vulkan;
    const bool vulkan_ok = gsr_get_supported_video_codecs_vulkan_win(&vulkan_codecs);
    assert(vulkan_ok == any_vulkan);
    assert(vulkan_codecs.h264.supported == has_h264_vulkan);
    assert(vulkan_codecs.hevc.supported == has_hevc_vulkan);
    assert(vulkan_codecs.hevc_10bit.supported == has_hevc_vulkan);
    assert(vulkan_codecs.hevc_hdr.supported == has_hevc_vulkan);
    assert(vulkan_codecs.av1.supported == has_av1_vulkan);
    assert(vulkan_codecs.av1_10bit.supported == has_av1_vulkan);
    assert(vulkan_codecs.av1_hdr.supported == has_av1_vulkan);
    printf("Vulkan query: %s (h264=%d hevc=%d av1=%d)\n",
           vulkan_ok ? "available" : "unavailable",
           has_h264_vulkan, has_hevc_vulkan, has_av1_vulkan);

    // Test 4: Check experimental warning output
    printf("Testing experimental warnings for non-NVIDIA encoders...\n");
    souris_win_encoder_check_experimental(SOURIS_WIN_ENCODER_AMF);
    souris_win_encoder_check_experimental(SOURIS_WIN_ENCODER_QSV);
    souris_win_encoder_check_experimental(SOURIS_WIN_ENCODER_MF);
    souris_win_encoder_check_experimental(SOURIS_WIN_ENCODER_NVENC);

    printf("=== ALL VIDEO ENCODER TESTS PASSED SUCCESSFULLY ===\n");
    return 0;
}
