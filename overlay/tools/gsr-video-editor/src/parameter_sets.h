#ifndef GSR_PARAMETER_SETS_H
#define GSR_PARAMETER_SETS_H

#include <libavcodec/avcodec.h>

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    enum AVCodecID codec_id;
    bool length_prefixed;
    int nal_length_size;
} bitstream_format;

typedef struct {
    uint8_t *data;
    int size;
} parameter_sets;

bitstream_format bitstream_format_from_codecpar(const AVCodecParameters *codecpar);

bool parameter_sets_from_extradata(parameter_sets *self, const uint8_t *extradata, int extradata_size, bitstream_format format);
bool parameter_sets_equal(const parameter_sets *a, const parameter_sets *b);
void parameter_sets_free(parameter_sets *self);

bool packet_prepend_parameter_sets(AVPacket *packet, const parameter_sets *sets, bitstream_format format);
bool packet_convert_from_annexb(AVPacket *packet, bitstream_format format);

#endif
