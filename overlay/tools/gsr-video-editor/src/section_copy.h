#ifndef GSR_SECTION_COPY_H
#define GSR_SECTION_COPY_H

#include "audio_transcoder.h"
#include "cut_input.h"
#include "cut_output.h"
#include "sections.h"
#include "section_head.h"
#include "video_transcoder.h"

typedef struct {
    precise_cutter *precise;
    video_transcoder *video;
    audio_transcoders *audio;
} section_encoders;

bool copy_section(cut_input *input, cut_output *output, const cut_section *section, AVPacket *packet, const section_encoders *encoders);

#endif
