#define _GNU_SOURCE

#include "sections.h"
#include "audio_selection.h"
#include "edit_job.h"
#include "progress.h"
#include "gpu_names.h"

#include "driver_setup.h"
#include "gpu_device.h"

#include <libavutil/log.h>

#include <errno.h>
#include <math.h>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <sched.h>
#include <signal.h>
#include <unistd.h>
#endif
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CANCEL_EXIT_TIMEOUT_SECONDS 5

#ifdef _WIN32
static volatile LONG cancelled = 0;

static BOOL WINAPI console_ctrl_handler(DWORD control_type) {
    (void)control_type;
    InterlockedExchange(&cancelled, 1);
    return TRUE;
}
#else
static volatile sig_atomic_t cancelled = 0;

static void cancel(int signal_number) {
    (void)signal_number;
    cancelled = 1;
    alarm(CANCEL_EXIT_TIMEOUT_SECONDS);
}
#endif

static int is_cancelled(void *opaque) {
    (void)opaque;
    return cancelled;
}

typedef struct {
    const char *sections;
    const char *audio_streams;
    bool merge_audio;
    enum AVCodecID audio_codec;
    edit_options edit;
} arguments;

typedef struct {
    const char *name;
    enum AVCodecID codec_id;
} video_codec_name;

static const video_codec_name video_codec_names[] = {
    { "h264", AV_CODEC_ID_H264 },
    { "hevc", AV_CODEC_ID_HEVC },
    { "av1",  AV_CODEC_ID_AV1 },
    { "vp8",  AV_CODEC_ID_VP8 },
    { "vp9",  AV_CODEC_ID_VP9 },
};

static bool parse_video_codec(const char *str, enum AVCodecID *codec_id) {
    for (size_t i = 0; i < sizeof(video_codec_names) / sizeof(video_codec_names[0]); ++i) {
        if (strcmp(str, video_codec_names[i].name) == 0) {
            *codec_id = video_codec_names[i].codec_id;
            return true;
        }
    }
    fprintf(stderr, "gsr-video-editor: invalid video codec \"%s\", expected h264, hevc, av1, vp8 or vp9\n", str);
    return false;
}

static bool parse_audio_codec(const char *str, enum AVCodecID *codec_id) {
    if (strcmp(str, "opus") == 0) {
        *codec_id = AV_CODEC_ID_OPUS;
        return true;
    }
    if (strcmp(str, "aac") == 0) {
        *codec_id = AV_CODEC_ID_AAC;
        return true;
    }

    fprintf(stderr, "gsr-video-editor: invalid audio codec \"%s\", expected opus or aac\n", str);
    return false;
}

static bool parse_target_size(const char *str, double *target_size_mib) {
    char *end = NULL;
    *target_size_mib = strtod(str, &end);
    if (end != str && *end == '\0' && isfinite(*target_size_mib) && *target_size_mib > 0.0)
        return true;

    fprintf(stderr, "gsr-video-editor: invalid target size \"%s\", expected a size in MiB larger than 0\n", str);
    return false;
}

static bool parse_resolution(const char *str, int *width, int *height) {
    char extra = '\0';
    if (sscanf(str, "%dx%d%c", width, height, &extra) == 2 && *width > 0 && *height > 0)
        return true;

    fprintf(stderr, "gsr-video-editor: invalid resolution \"%s\", expected <width>x<height>\n", str);
    return false;
}

static bool parse_option_value(int argc, char **argv, int *i, const char **value) {
    if (*i + 1 >= argc)
        return false;
    *value = argv[++*i];
    return true;
}

static bool parse_arguments(int argc, char **argv, arguments *args) {
    const char *filepaths[2];
    int num_filepaths = 0;
    for (int i = 1; i < argc; ++i) {
        const char *value = NULL;
        if (strcmp(argv[i], "--precise") == 0) {
            args->edit.precise = true;
        } else if (strcmp(argv[i], "--progress") == 0) {
            args->edit.report_progress = true;
        } else if (strcmp(argv[i], "--merge-audio") == 0) {
            args->merge_audio = true;
        } else if (strcmp(argv[i], "--tonemap") == 0) {
            args->edit.video.force_tonemap = true;
        } else if (strcmp(argv[i], "--yuv420") == 0) {
            args->edit.video.force_yuv420 = true;
        } else if (strcmp(argv[i], "--device") == 0) {
            if (!parse_option_value(argc, argv, &i, &args->edit.device_id))
                return false;
        } else if (strcmp(argv[i], "--sections") == 0) {
            if (!parse_option_value(argc, argv, &i, &args->sections))
                return false;
        } else if (strcmp(argv[i], "--audio-streams") == 0) {
            if (!parse_option_value(argc, argv, &i, &args->audio_streams))
                return false;
        } else if (strcmp(argv[i], "--audio-codec") == 0) {
            if (!parse_option_value(argc, argv, &i, &value) || !parse_audio_codec(value, &args->audio_codec))
                return false;
        } else if (strcmp(argv[i], "--video-codec") == 0) {
            if (!parse_option_value(argc, argv, &i, &value) || !parse_video_codec(value, &args->edit.video.codec_id))
                return false;
        } else if (strcmp(argv[i], "--target-size") == 0) {
            if (!parse_option_value(argc, argv, &i, &value) || !parse_target_size(value, &args->edit.video.target_size_mib))
                return false;
        } else if (strcmp(argv[i], "--resolution") == 0) {
            if (!parse_option_value(argc, argv, &i, &value) || !parse_resolution(value, &args->edit.video.max_width, &args->edit.video.max_height))
                return false;
        } else if (num_filepaths < 2) {
            filepaths[num_filepaths++] = argv[i];
        } else {
            return false;
        }
    }

    if (num_filepaths != 2)
        return false;

    args->edit.input_filepath = filepaths[0];
    args->edit.output_filepath = filepaths[1];
    args->edit.interrupt_callback = (AVIOInterruptCB){ .callback = is_cancelled };
    return true;
}

static void print_gpus(void) {
    gpu_device gpus[GPU_DEVICE_MAX_DEVICES];
    const int num_gpus = gpu_device_list(gpus, GPU_DEVICE_MAX_DEVICES);
    for (int i = 0; i < num_gpus; ++i) {
        char id[GPU_DEVICE_ID_MAX];
        char name[GPU_NAME_MAX];
        gpu_device_get_id(&gpus[i], id, sizeof(id));
        gpu_device_get_name(&gpus[i], name, sizeof(name));
        printf("%s|%s\n", id, name);
    }
}

#ifndef _WIN32
static void use_idle_cpu_priority(void) {
    const struct sched_param param = {0};
    if (sched_setscheduler(0, SCHED_IDLE, &param) != 0)
        fprintf(stderr, "gsr-video-editor: warning: failed to set the cpu priority to idle, error: %s\n", strerror(errno));
}
#else
static void use_idle_cpu_priority(void) {
    /* Windows has no SCHED_IDLE equivalent; the encoder threads are already low priority. */
}
#endif

static void print_usage(const char *program_name) {
    fprintf(stderr, "usage: %s [--precise] [--progress] [--audio-streams <streams>] [--merge-audio] [--audio-codec <codec>] [--video-codec <codec>] [--target-size <size>] [--resolution <resolution>] [--tonemap] [--yuv420] [--device <id>] [--sections <sections>] <input-filepath> <output-filepath>\n", program_name);
    fprintf(stderr, "       %s --list-gpus\n", program_name);
    fprintf(stderr, "  Cuts the sections out of the input and joins them in the output.\n");
    fprintf(stderr, "  --sections       The sections to keep, in seconds and separated by ';'. The whole video is kept if this isn't set.\n");
    fprintf(stderr, "  --audio-streams  The audio streams to keep, separated by ','. Each stream is <stream-index>[:<volume>] where volume is between 0 and 1 (1 by default).\n");
    fprintf(stderr, "                   All audio streams are kept if this isn't set. Audio streams with a volume other than 1 are re-encoded.\n");
    fprintf(stderr, "  --merge-audio    Mix the kept audio streams into one audio stream. The audio is re-encoded.\n");
    fprintf(stderr, "  --audio-codec    Re-encode the audio with this codec. Should be opus or aac. Audio that the output format doesn't support is always re-encoded.\n");
    fprintf(stderr, "  --precise        Cut at the exact frames. Only the frames before the first keyframe of each section are re-encoded.\n");
    fprintf(stderr, "                   Without this the sections are cut at keyframes without re-encoding.\n");
    fprintf(stderr, "  --progress       Print the progress to stdout, one line per update in the format <progress> <size>. The progress is between 0 and %d\n", PROGRESS_MAX);
    fprintf(stderr, "                   and the size is the number of bytes written to the output file so far.\n");
    fprintf(stderr, "  --video-codec    Re-encode the video with this codec. Should be h264, hevc, av1, vp8 or vp9.\n");
    fprintf(stderr, "  --target-size    Re-encode the video so that the output is about this size, in MiB (1 MiB = 1048576 bytes).\n");
    fprintf(stderr, "  --resolution     Re-encode the video scaled down to fit inside this resolution while keeping the aspect ratio, in the format <width>x<height>.\n");
    fprintf(stderr, "  --tonemap        Re-encode HDR video as SDR. This is always done for codecs that don't support HDR (h264 and vp8).\n");
    fprintf(stderr, "  --yuv420         Re-encode Y'UV 4:4:4 video as Y'UV 4:2:0. Otherwise 4:4:4 is kept when the video codec and an encoder support it.\n");
    fprintf(stderr, "                   The video is cut at the exact frames when it's re-encoded.\n");
    fprintf(stderr, "  --device         Decode and encode the video with this device, either cpu or a gpu id from --list-gpus. The device is picked automatically if this isn't set.\n");
    fprintf(stderr, "  --list-gpus      Print the gpus, one per line in the format <id>|<name>. The id is the value for --device.\n");
    fprintf(stderr, "  Example: %s --precise --sections \"0-10;30-35.5\" input.mp4 output.mp4\n", program_name);
}

int main(int argc, char **argv) {
    if (argc == 2 && strcmp(argv[1], "--list-gpus") == 0) {
        print_gpus();
        return 0;
    }

    arguments args = {0};
    if (!parse_arguments(argc, argv, &args)) {
        print_usage(argv[0]);
        return 1;
    }

    use_idle_cpu_priority();
    set_environment_variables();
    install_cuda_no_stable_perf_limit("gsr-video-editor");

    av_log_set_level(AV_LOG_ERROR);
#ifdef _WIN32
    _putenv_s("SVT_LOG", "1");
    SetConsoleCtrlHandler(console_ctrl_handler, TRUE);
#else
    setenv("SVT_LOG", "1", false);
    signal(SIGINT, cancel);
    signal(SIGTERM, cancel);
    signal(SIGPIPE, SIG_IGN);
#endif

    cut_sections sections = {0};
    audio_selection audio = {0};
    const bool success = (!args.sections || cut_sections_parse(&sections, args.sections))
        && audio_selection_parse(&audio, args.audio_streams, args.merge_audio, args.audio_codec)
        && edit_video(&args.edit, &audio, &sections);
    audio_selection_free(&audio);
    cut_sections_free(&sections);
    return success ? 0 : 1;
}
