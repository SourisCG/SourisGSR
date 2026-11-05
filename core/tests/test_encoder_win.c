#include "../include/codec_query/win.h"
#include "../include/encoder/video/souris_win_encode.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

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
    printf("AV1 supported: %s\n", codecs.av1.supported ? "YES (RTX 40+)" : "NO (Expected on RTX 30 / Ampere)");

    // Since our hardware is an RTX 3060, NVENC and H264+HEVC MUST be supported
    assert(codecs.h264.supported);
    assert(codecs.hevc.supported);
    assert(codecs.hevc_10bit.supported);
    assert(detected_encoder == SOURIS_WIN_ENCODER_NVENC);

    // Test 2: FFmpeg encoder name resolution
    printf("Testing encoder name resolution...\n");
    assert(strcmp(souris_win_ffmpeg_encoder_name(SOURIS_WIN_ENCODER_NVENC, "h264"), "h264_nvenc") == 0);
    assert(strcmp(souris_win_ffmpeg_encoder_name(SOURIS_WIN_ENCODER_NVENC, "hevc"), "hevc_nvenc") == 0);
    assert(strcmp(souris_win_ffmpeg_encoder_name(SOURIS_WIN_ENCODER_NVENC, "av1"), "av1_nvenc") == 0);

    // Experimental fallbacks
    assert(strcmp(souris_win_ffmpeg_encoder_name(SOURIS_WIN_ENCODER_AMF, "h264"), "h264_amf") == 0);
    assert(strcmp(souris_win_ffmpeg_encoder_name(SOURIS_WIN_ENCODER_QSV, "h264"), "h264_qsv") == 0);
    assert(strcmp(souris_win_ffmpeg_encoder_name(SOURIS_WIN_ENCODER_MF, "h264"), "h264_mf") == 0);

    // AUTO selection should map to NVENC on this machine
    const char *auto_h264 = souris_win_ffmpeg_encoder_name(SOURIS_WIN_ENCODER_AUTO, "h264");
    assert(auto_h264 != NULL);
    assert(strcmp(auto_h264, "h264_nvenc") == 0);
    printf("AUTO -> %s: OK\n", auto_h264);

    // Test 3: Check experimental warning output
    printf("Testing experimental warnings for non-NVIDIA encoders...\n");
    souris_win_encoder_check_experimental(SOURIS_WIN_ENCODER_AMF);
    souris_win_encoder_check_experimental(SOURIS_WIN_ENCODER_QSV);
    souris_win_encoder_check_experimental(SOURIS_WIN_ENCODER_MF);
    souris_win_encoder_check_experimental(SOURIS_WIN_ENCODER_NVENC);

    printf("=== ALL VIDEO ENCODER TESTS PASSED SUCCESSFULLY ===\n");
    return 0;
}

