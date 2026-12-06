#ifndef GSR_SECTION_HEAD_H
#define GSR_SECTION_HEAD_H

#include "cut_input.h"
#include "packet_list.h"
#include "parameter_sets.h"
#include "video_encoder.h"

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    bool found;
    int64_t pts;
    int64_t dts;
} keyframe;

typedef struct {
    parameter_sets source;
    parameter_sets encoder;
    bool encoder_known;
    bool differ;
} parameter_set_switch;

typedef struct {
    AVCodecContext *decoder;
    bool hardware_decoding_failed;
    video_encoder encoder;
    bool encoder_opened;
    bool encoder_reusable;
} head_codecs;

typedef struct {
    encoder_choice encoder;
    bitstream_format format;
    parameter_set_switch parameter_sets;
    head_codecs codecs;
} precise_cutter;

typedef struct {
    bool needed;
    packet_list packets;
    int64_t start_pts;
    int64_t copy_from_pts;
} section_head;

bool precise_cutter_init(precise_cutter *self, const cut_input *input, const hardware_gpu *gpu);
void precise_cutter_deinit(precise_cutter *self);

bool precise_cutter_prepare_encoded_packet(const precise_cutter *self, AVPacket *packet);
bool precise_cutter_prepare_copied_packet(const precise_cutter *self, AVPacket *packet);

bool encode_section_head(precise_cutter *cutter, cut_input *input, AVPacket *packet, const keyframe *start_keyframe, int64_t start_us, int64_t end_us, section_head *head);
void section_head_free(section_head *self);

#endif
