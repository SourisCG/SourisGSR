#ifndef GSR_CUT_OUTPUT_H
#define GSR_CUT_OUTPUT_H

#include "cut_input.h"
#include "progress.h"

#include <libavcodec/avcodec.h>

#include <limits.h>
#include <stdbool.h>
#include <stdint.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

typedef struct {
    int64_t origin;
    AVRational origin_time_base;
    int64_t output_offset_us;
} timestamp_shift;

typedef struct {
    int64_t start_us;
    int64_t end_us;
    timestamp_shift shift;
} section_window;

typedef struct {
    AVFormatContext *format_ctx;
    int *stream_map;
    int64_t end_us;
    progress_reporter progress;
    char temp_filepath[PATH_MAX];
    bool finished;
} cut_output;

bool cut_output_create(cut_output *self, const char *filepath, const cut_input *input);
bool cut_output_add_copied_stream(cut_output *self, const AVStream *input_stream);
int cut_output_add_encoded_stream(cut_output *self, const AVCodecContext *encoder, const AVDictionary *metadata);
bool cut_output_copy_display_matrix(cut_output *self, int output_stream_index, const AVStream *input_stream);
bool cut_output_copy_hdr_metadata(cut_output *self, int output_stream_index, const AVStream *input_stream);
bool cut_output_write_header(cut_output *self, const char *filepath);

int64_t timestamp_shift_apply_us(const timestamp_shift *shift, int64_t input_us);
bool cut_output_write_packet(cut_output *self, AVPacket *packet, const AVStream *input_stream, const timestamp_shift *shift);
bool cut_output_write_encoded_packet(cut_output *self, AVPacket *packet, AVRational time_base);
void cut_output_extend_end(cut_output *self, int64_t end_us);
bool cut_output_finish(cut_output *self, const char *filepath);
void cut_output_close(cut_output *self);

#endif
