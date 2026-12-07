#include "../include/args_parser.h"
#include "../include/cli/commands.h"
#include "../include/sound.h"
#include "../include/codec_query/win.h"
#include "../include/recorder/capture_source.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

static int dummy_version(void *userdata) { (void)userdata; return 0; }
static int dummy_info(void *userdata) { (void)userdata; return 0; }
static int dummy_list_audio(void *userdata) { (void)userdata; return 0; }
static int dummy_list_app_audio(void *userdata) { (void)userdata; return 0; }
static int dummy_list_v4l2(void *userdata) { (void)userdata; return 0; }
static int dummy_list_capture_opt(const char *card, void *userdata) { (void)card; (void)userdata; return 0; }
static int dummy_list_monitors(void *userdata) { (void)userdata; return 0; }

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    printf("=== SOURIS WIN32 CLI PARITY STRICT TESTS ===\n");

    args_handlers handlers;
    memset(&handlers, 0, sizeof(handlers));
    handlers.version = dummy_version;
    handlers.info = dummy_info;
    handlers.list_audio_devices = dummy_list_audio;
    handlers.list_application_audio = dummy_list_app_audio;
    handlers.list_v4l2_devices = dummy_list_v4l2;
    handlers.list_capture_options = dummy_list_capture_opt;
    handlers.list_monitors = dummy_list_monitors;

    args_parser parser;
    int cmd_exit = 0;

    // Test 1: Info Command parsing
    printf("Testing CLI flag --info... ");
    char *argv_info[] = {"sgsr", "--info"};
    args_parse_result res = args_parser_parse(&parser, 2, argv_info, &handlers, NULL, &cmd_exit);
    assert(res == ARGS_PARSE_RESULT_COMMAND_HANDLED);
    args_parser_deinit(&parser);
    printf("OK\n");

    // Test 2: List Audio Devices parsing
    printf("Testing CLI flag --list-audio-devices... ");
    char *argv_audio[] = {"sgsr", "--list-audio-devices"};
    res = args_parser_parse(&parser, 2, argv_audio, &handlers, NULL, &cmd_exit);
    assert(res == ARGS_PARSE_RESULT_COMMAND_HANDLED);
    args_parser_deinit(&parser);
    printf("OK\n");

    // Test 3: Version Command parsing
    printf("Testing CLI flag --version... ");
    char *argv_ver[] = {"sgsr", "--version"};
    res = args_parser_parse(&parser, 2, argv_ver, &handlers, NULL, &cmd_exit);
    assert(res == ARGS_PARSE_RESULT_COMMAND_HANDLED);
    args_parser_deinit(&parser);
    printf("OK\n");

    // Test 4: Invalid option handling
    printf("Testing CLI invalid argument rejection... ");
    char *argv_invalid[] = {"sgsr", "--non-existent-option-xyz"};
    res = args_parser_parse(&parser, 2, argv_invalid, &handlers, NULL, &cmd_exit);
    assert(res == ARGS_PARSE_RESULT_ERROR);
    args_parser_deinit(&parser);
    printf("OK (correctly rejected)\n");

    // Test 5: Full recording parameters parsing (Win32 parity with Linux options)
    printf("Testing Full Recording parameter parsing (-w screen -f 60 -c mp4 -k h264 -o test.mp4)... ");
    char *argv_rec[] = {"sgsr", "-w", "screen", "-f", "60", "-c", "mp4", "-k", "h264", "-o", "test.mp4"};
    res = args_parser_parse(&parser, 11, argv_rec, &handlers, NULL, &cmd_exit);
    assert(res == ARGS_PARSE_RESULT_OK);
    assert(parser.settings.fps == 60);
    assert(strcmp(parser.settings.container_format, "mp4") == 0);
    assert(parser.settings.video_codec == GSR_VIDEO_CODEC_H264);
    assert(strcmp(parser.settings.filename, "test.mp4") == 0);
    args_parser_deinit(&parser);
    printf("OK\n");

    // Test 6: Explicit Windows capture targets produced by the overlay picker.
    printf("Testing -w window:<hwnd> and -w monitor:<name> parsing... ");
    char *argv_window[] = {"sgsr", "-w", "window:4660", "-c", "mp4"};
    res = args_parser_parse(&parser, 5, argv_window, &handlers, NULL, &cmd_exit);
    assert(res == ARGS_PARSE_RESULT_OK);
    assert(parser.settings.capture_source != NULL);
    assert(strcmp(parser.settings.capture_source, "window:4660") == 0);

    gsr_capture_sources capture_sources;
    memset(&capture_sources, 0, sizeof(capture_sources));
    vec2i zero_pos = {0, 0};
    vec2i zero_size = {0, 0};
    assert(gsr_capture_sources_parse(&capture_sources, parser.settings.capture_source, zero_pos, zero_size) == 0);
    assert(capture_sources.num_items == 1);
    assert(capture_sources.items[0].type == GSR_CAPTURE_SOURCE_TYPE_WINDOW);
    assert(strcmp(capture_sources.items[0].name, "4660") == 0);
    gsr_capture_sources_deinit(&capture_sources);
    args_parser_deinit(&parser);

    char *argv_monitor[] = {"sgsr", "-w", "monitor:\\\\.\\DISPLAY1", "-c", "mp4"};
    res = args_parser_parse(&parser, 5, argv_monitor, &handlers, NULL, &cmd_exit);
    assert(res == ARGS_PARSE_RESULT_OK);
    assert(strcmp(parser.settings.capture_source, "monitor:\\\\.\\DISPLAY1") == 0);
    assert(gsr_capture_sources_parse(&capture_sources, parser.settings.capture_source, zero_pos, zero_size) == 0);
    assert(capture_sources.num_items == 1);
    assert(capture_sources.items[0].type == GSR_CAPTURE_SOURCE_TYPE_MONITOR);
    assert(strcmp(capture_sources.items[0].name, "\\\\.\\DISPLAY1") == 0);
    gsr_capture_sources_deinit(&capture_sources);
    args_parser_deinit(&parser);
    printf("OK\n");

    // Test 7: WASAPI list_audio_devices_command output verification
    printf("Testing live list_audio_devices_command output on Windows:\n");
    list_audio_devices_command(NULL);

    printf("=== ALL CLI PARITY TESTS PASSED SUCCESSFULLY ===\n");
    return 0;
}
