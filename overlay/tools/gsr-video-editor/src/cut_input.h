#ifndef GSR_CUT_INPUT_H
#define GSR_CUT_INPUT_H

#include "audio_selection.h"
#include "sections.h"

#include <libavformat/avformat.h>

#include <stdbool.h>
#include <stdint.h>

#define MAX_INTERLEAVE_DISTANCE_US (10 * (int64_t)AV_TIME_BASE)

typedef enum {
    READ_PACKET,
    READ_END,
    READ_ERROR,
} read_result;

typedef enum {
    STREAM_IGNORED,
    STREAM_COPIED,
    STREAM_TRANSCODED,
} stream_role;

typedef struct {
    AVFormatContext *format_ctx;
    int reference_stream_index;
    int64_t start_time_us;
    stream_role *stream_roles;
    int num_streams;
    int num_used_streams;
    bool reads_reference_only;
} cut_input;

typedef struct {
    int64_t num_reference_frames;
    int64_t reference_bytes;
    int64_t copied_audio_bytes;
} sections_measurement;

int64_t packet_decode_timestamp(const AVPacket *packet);
bool cut_input_open(cut_input *self, const char *filepath, const audio_selection *audio, AVIOInterruptCB interrupt_callback);
void cut_input_transcode_unsupported_audio(cut_input *self, const AVOutputFormat *output_format);
void cut_input_close(cut_input *self);

int64_t cut_input_duration_us(const cut_input *self);
const AVStream *cut_input_reference_stream(const cut_input *self);
int64_t cut_input_frame_duration(const AVStream *stream);
bool cut_input_seek(cut_input *self, int64_t reference_timestamp);
void cut_input_set_reads_reference_only(cut_input *self, bool reference_only);
int cut_input_num_read_streams(const cut_input *self);
read_result cut_input_read_packet(cut_input *self, AVPacket *packet);
bool cut_input_measure_sections(cut_input *self, const cut_sections *sections, AVPacket *packet, sections_measurement *measurement);
bool cut_input_include_frames_at_section_ends(cut_input *self, cut_sections *sections, AVPacket *packet);

#endif
