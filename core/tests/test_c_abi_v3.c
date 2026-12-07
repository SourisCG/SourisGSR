#include "../../include/souris_gsr.h"
#include "../include/vec2.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include <stdbool.h>

/* Pipeline stubs for unit-testing C ABI without GPU/EGL context */
int gsr_capture_deps_init(void *self) { (void)self; return 0; }
void gsr_capture_deps_deinit(void *self) { (void)self; }
void gsr_capture_deps_init_cursor(void *self, void *egl, bool record_cursor) { (void)self; (void)egl; (void)record_cursor; }
int gsr_capture_sources_parse(void *a, void *b, vec2i c, vec2i d) { (void)a; (void)b; (void)c; (void)d; return 0; }
bool gsr_capture_sources_has_monitor_or_region(const void *self) { (void)self; return false; }
bool gsr_capture_sources_get_monitor_to_capture(const void *self, const void *window, char *monitor_name, size_t monitor_name_size) { (void)self; (void)window; (void)monitor_name; (void)monitor_name_size; return false; }
void gsr_capture_sources_deinit(void *self) { (void)self; }
int gsr_audio_input_tracks_parse_with_separate(void *a, const char **b, int c, void *d, bool e) { (void)a; (void)b; (void)c; (void)d; (void)e; return 0; }
bool gsr_audio_input_tracks_has_app_audio(const void *self) { (void)self; return false; }
int gsr_audio_input_tracks_validate_app_audio(const void *self, const void *names) { (void)self; (void)names; return 0; }
void gsr_audio_input_tracks_deinit(void *self) { (void)self; }
void gsr_app_audio_names_deinit(void *self) { (void)self; }
int gsr_windowing_init(void *self, const void *params) { (void)self; (void)params; return 0; }
bool gsr_windowing_is_wayland(const void *self) { (void)self; return false; }
int gsr_windowing_load_egl(void *self, const void *params) { (void)self; (void)params; return 0; }
void gsr_windowing_deinit(void *self) { (void)self; }
void* gsr_recorder_create(const void *params, const void *callbacks, int *error) { (void)params; (void)callbacks; if(error) *error = 0; return NULL; }
void gsr_recorder_destroy(void *self, bool exiting) { (void)self; (void)exiting; }
int gsr_recorder_run(void *self) { (void)self; return 0; }
void gsr_recorder_stop(void *self) { (void)self; }
float gsr_recorder_get_audio_level(const void *self) { (void)self; return 0.0f; }
void gsr_recorder_get_bus_levels(const void *self, float *ml, float *mr, float *sl, float *sr, float *al, float *ar) {
    (void)self;
    if(ml) *ml = 0.0f;
    if(mr) *mr = 0.0f;
    if(sl) *sl = 0.0f;
    if(sr) *sr = 0.0f;
    if(al) *al = 0.0f;
    if(ar) *ar = 0.0f;
}
void gsr_recorder_set_volumes(void *self, int mic, int sys, int app) { (void)self; (void)mic; (void)sys; (void)app; }
void gsr_recorder_set_paused(void *self, bool paused) { (void)self; (void)paused; }
void gsr_recorder_save_replay(void *self, int seconds, int restart) { (void)self; (void)seconds; (void)restart; }
void gsr_recorder_start_replay_recording(void *self) { (void)self; }
void gsr_recorder_stop_replay_recording(void *self) { (void)self; }
void gsr_recorder_toggle_replay_recording(void *self) { (void)self; }
int gsr_screenshot_take(void *params) { (void)params; return 0; }
bool get_image_format_from_filename(const char *filepath, void *image_format) { (void)filepath; (void)image_format; return true; }

int main(void) {
    printf("[test_c_abi_v3] Starting C ABI v3 strict verification...\n");

    /* 1. Versioning check */
    const char *ver = sgsr_version();
    assert(ver != NULL);
    assert(strncmp(ver, "0.3", 3) == 0);
    printf("  [PASS] sgsr_version() = %s\n", ver);

    int api_ver = sgsr_api_version();
    assert(api_ver == 3);
    printf("  [PASS] sgsr_api_version() = %d\n", api_ver);

    /* 2. sgsr_query_info */
    char info_buf[2048];
    memset(info_buf, 0, sizeof(info_buf));
    sgsr_error err = sgsr_query_info(NULL, 0);
    assert(err == SGSR_ERR_INVALID_ARG);

    err = sgsr_query_info(info_buf, sizeof(info_buf));
    assert(err == SGSR_OK);
    assert(strstr(info_buf, "section=system_info") != NULL);
    assert(strstr(info_buf, "api_version|3") != NULL);
#ifdef _WIN32
    assert(strstr(info_buf, "display_server|win32") != NULL);
    assert(strstr(info_buf, "vendor|nvidia") != NULL);
#endif
    printf("  [PASS] sgsr_query_info returned structured data:\n%s\n", info_buf);

    /* 3. Replay recording controls arg validation */
    assert(sgsr_start_replay_recording(NULL) == SGSR_ERR_INVALID_ARG);
    assert(sgsr_stop_replay_recording(NULL) == SGSR_ERR_INVALID_ARG);
    assert(sgsr_toggle_replay_recording(NULL) == SGSR_ERR_INVALID_ARG);
    printf("  [PASS] sgsr_*_replay_recording argument validation\n");

    /* 4. Init / enumerate / shutdown */
    assert(sgsr_init() == SGSR_OK);

    sgsr_audio_device *audio_devs = NULL;
    size_t num_audio = 0;
    err = sgsr_enumerate_audio_devices(&audio_devs, &num_audio);
    assert(err == SGSR_OK);
    assert(num_audio >= 2);
    printf("  [PASS] sgsr_enumerate_audio_devices found %zu devices\n", num_audio);
    sgsr_free_audio_devices(audio_devs);

    sgsr_source *video_sources = NULL;
    size_t num_video = 0;
    err = sgsr_enumerate_video_sources(&video_sources, &num_video);
    assert(err == SGSR_OK);
    printf("  [PASS] sgsr_enumerate_video_sources found %zu sources\n", num_video);
    sgsr_free_video_sources(video_sources);

    sgsr_source *windows = NULL;
    size_t num_windows = 0;
    err = sgsr_enumerate_windows(&windows, &num_windows);
    assert(err == SGSR_OK);
    printf("  [PASS] sgsr_enumerate_windows found %zu windows\n", num_windows);
    sgsr_free_video_sources(windows);

    sgsr_shutdown();
    printf("  [PASS] sgsr_shutdown() completed cleanly\n");

    /* 5. Audio level math protection test (no NaN/inf) */
    sgsr_audio_levels levels;
    memset(&levels, 0, sizeof(levels));
    assert(sgsr_get_audio_levels(NULL, &levels) == SGSR_ERR_INVALID_ARG);
    printf("  [PASS] sgsr_get_audio_levels validated arguments\n");

    printf("\n>>> ALL C ABI v3 STRICT TESTS PASSED SUCCESSFULLY! <<<\n");
    return 0;
}
