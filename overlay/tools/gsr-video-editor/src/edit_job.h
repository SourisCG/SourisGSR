#ifndef GSR_EDIT_JOB_H
#define GSR_EDIT_JOB_H

#include "audio_selection.h"
#include "sections.h"
#include "video_transcoder.h"

#include <libavformat/avio.h>

#include <stdbool.h>

typedef struct {
    const char *input_filepath;
    const char *output_filepath;
    const char *device_id;
    bool precise;
    bool report_progress;
    video_transcode_options video;
    AVIOInterruptCB interrupt_callback;
} edit_options;

bool edit_video(const edit_options *options, const audio_selection *audio, cut_sections *sections);

#endif
