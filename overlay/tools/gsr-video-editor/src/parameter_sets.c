#include "parameter_sets.h"

#include <libavutil/intreadwrite.h>
#include <libavutil/mem.h>

#include <string.h>

#define H264_NAL_SPS 7
#define H264_NAL_PPS 8
#define HEVC_NAL_VPS 32
#define HEVC_NAL_SPS 33
#define HEVC_NAL_PPS 34
#define AV1_OBU_SEQUENCE_HEADER 1
#define AV1_OBU_TEMPORAL_DELIMITER 2

typedef struct {
    const uint8_t *data;
    int size;
} byte_span;

typedef struct {
    uint8_t *data;
    int size;
    int capacity;
} byte_writer;

static bool byte_writer_reserve(byte_writer *self, int size) {
    if (self->size + size <= self->capacity)
        return true;

    const int capacity = FFMAX(self->capacity * 2, self->size + size);
    uint8_t *data = av_realloc(self->data, capacity);
    if (!data)
        return false;

    self->data = data;
    self->capacity = capacity;
    return true;
}

static bool byte_writer_append(byte_writer *self, const uint8_t *data, int size) {
    if (size == 0)
        return true;
    if (!byte_writer_reserve(self, size))
        return false;

    memcpy(self->data + self->size, data, size);
    self->size += size;
    return true;
}

static bool byte_writer_append_nal(byte_writer *self, byte_span nal, bitstream_format format) {
    uint8_t prefix[4] = { 0, 0, 0, 1 };
    int prefix_size = 4;
    if (format.length_prefixed) {
        prefix_size = format.nal_length_size;
        if (prefix_size < 4 && (int64_t)nal.size >= ((int64_t)1 << (8 * prefix_size)))
            return false;
        for (int i = 0; i < prefix_size; ++i) {
            prefix[i] = (uint8_t)(nal.size >> (8 * (prefix_size - 1 - i)));
        }
    }
    return byte_writer_append(self, prefix, prefix_size) && byte_writer_append(self, nal.data, nal.size);
}

static void byte_writer_free(byte_writer *self) {
    av_freep(&self->data);
    self->size = 0;
    self->capacity = 0;
}

static bool is_nal_codec(enum AVCodecID codec_id) {
    return codec_id == AV_CODEC_ID_H264 || codec_id == AV_CODEC_ID_HEVC;
}

static bool is_parameter_set_nal(enum AVCodecID codec_id, byte_span nal) {
    if (nal.size < 1)
        return false;

    if (codec_id == AV_CODEC_ID_H264) {
        const int type = nal.data[0] & 0x1f;
        return type == H264_NAL_SPS || type == H264_NAL_PPS;
    }

    const int type = (nal.data[0] >> 1) & 0x3f;
    return type == HEVC_NAL_VPS || type == HEVC_NAL_SPS || type == HEVC_NAL_PPS;
}

static int find_start_code(const uint8_t *data, int size, int offset) {
    for (int i = offset; i + 2 < size; ++i) {
        if (data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 1)
            return i;
    }
    return size;
}

static bool next_annexb_nal(const uint8_t *data, int size, int *offset, byte_span *nal) {
    const int start_code = find_start_code(data, size, *offset);
    if (start_code >= size)
        return false;

    const int nal_start = start_code + 3;
    int nal_end = find_start_code(data, size, nal_start);
    *offset = nal_end;
    while (nal_end > nal_start && data[nal_end - 1] == 0)
        --nal_end;

    *nal = (byte_span){ data + nal_start, nal_end - nal_start };
    return true;
}

static bool is_annexb(const uint8_t *data, int size) {
    return (size >= 3 && AV_RB24(data) == 1) || (size >= 4 && AV_RB32(data) == 1);
}

bitstream_format bitstream_format_from_codecpar(const AVCodecParameters *codecpar) {
    bitstream_format format = { .codec_id = codecpar->codec_id };
    if (!is_nal_codec(codecpar->codec_id) || codecpar->extradata_size < 7 || codecpar->extradata[0] != 1)
        return format;

    const int nal_length_size_index = codecpar->codec_id == AV_CODEC_ID_H264 ? 4 : 21;
    if (codecpar->extradata_size <= nal_length_size_index)
        return format;

    format.length_prefixed = true;
    format.nal_length_size = (codecpar->extradata[nal_length_size_index] & 3) + 1;
    return format;
}

static bool read_length_prefixed_nal(const uint8_t *data, int size, int *offset, byte_span *nal) {
    if (*offset + 2 > size)
        return false;

    const int nal_size = AV_RB16(data + *offset);
    *offset += 2;
    if (*offset + nal_size > size)
        return false;

    *nal = (byte_span){ data + *offset, nal_size };
    *offset += nal_size;
    return true;
}

static bool append_parameter_set_nal(byte_writer *writer, byte_span nal, bitstream_format format) {
    return !is_parameter_set_nal(format.codec_id, nal) || byte_writer_append_nal(writer, nal, format);
}

static bool append_avcc_parameter_sets(byte_writer *writer, const uint8_t *data, int size, bitstream_format format) {
    if (size < 6)
        return false;

    int offset = 6;
    const int num_sps = data[5] & 0x1f;
    for (int i = 0; i < num_sps; ++i) {
        byte_span nal;
        if (!read_length_prefixed_nal(data, size, &offset, &nal) || !append_parameter_set_nal(writer, nal, format))
            return false;
    }

    if (offset >= size)
        return false;

    const int num_pps = data[offset++];
    for (int i = 0; i < num_pps; ++i) {
        byte_span nal;
        if (!read_length_prefixed_nal(data, size, &offset, &nal) || !append_parameter_set_nal(writer, nal, format))
            return false;
    }
    return true;
}

static bool append_hvcc_parameter_sets(byte_writer *writer, const uint8_t *data, int size, bitstream_format format) {
    if (size < 23)
        return false;

    int offset = 23;
    const int num_arrays = data[22];
    for (int i = 0; i < num_arrays; ++i) {
        if (offset + 3 > size)
            return false;

        const int num_nals = AV_RB16(data + offset + 1);
        offset += 3;
        for (int j = 0; j < num_nals; ++j) {
            byte_span nal;
            if (!read_length_prefixed_nal(data, size, &offset, &nal) || !append_parameter_set_nal(writer, nal, format))
                return false;
        }
    }
    return true;
}

static bool append_annexb_parameter_sets(byte_writer *writer, const uint8_t *data, int size, bitstream_format format) {
    int offset = 0;
    byte_span nal;
    while (next_annexb_nal(data, size, &offset, &nal)) {
        if (!append_parameter_set_nal(writer, nal, format))
            return false;
    }
    return true;
}

static bool read_leb128(const uint8_t *data, int size, int *offset, uint64_t *value) {
    *value = 0;
    for (int i = 0; i < 8; ++i) {
        if (*offset >= size)
            return false;

        const uint8_t byte = data[(*offset)++];
        *value |= (uint64_t)(byte & 0x7f) << (i * 7);
        if (!(byte & 0x80))
            return true;
    }
    return false;
}

static int write_leb128(uint8_t *data, uint64_t value) {
    int size = 0;
    do {
        uint8_t byte = value & 0x7f;
        value >>= 7;
        if (value)
            byte |= 0x80;
        data[size++] = byte;
    } while (value);
    return size;
}

typedef struct {
    int type;
    int header_size;
    byte_span obu;
    byte_span payload;
} av1_obu;

static bool next_av1_obu(const uint8_t *data, int size, int *offset, av1_obu *obu) {
    const int obu_start = *offset;
    if (obu_start >= size)
        return false;

    const uint8_t header = data[obu_start];
    const bool has_extension = header & 0x04;
    const bool has_size_field = header & 0x02;
    int payload_offset = obu_start + 1 + has_extension;

    uint64_t payload_size = 0;
    if (has_size_field) {
        if (!read_leb128(data, size, &payload_offset, &payload_size))
            return false;
    } else {
        if (payload_offset > size)
            return false;
        payload_size = (uint64_t)(size - payload_offset);
    }

    if (payload_offset > size || payload_size > (uint64_t)(size - payload_offset))
        return false;

    obu->type = (header >> 3) & 0x0f;
    obu->header_size = 1 + has_extension;
    obu->obu = (byte_span){ data + obu_start, payload_offset + (int)payload_size - obu_start };
    obu->payload = (byte_span){ data + payload_offset, (int)payload_size };
    *offset = payload_offset + (int)payload_size;
    return true;
}

static bool append_av1_sequence_header(byte_writer *writer, const uint8_t *data, int size) {
    const bool is_av1c = size >= 4 && (data[0] & 0x80);
    int offset = is_av1c ? 4 : 0;
    av1_obu obu;
    while (next_av1_obu(data, size, &offset, &obu)) {
        if (obu.type != AV1_OBU_SEQUENCE_HEADER)
            continue;

        uint8_t header[1 + 1 + 8];
        int header_size = 0;
        header[header_size++] = obu.obu.data[0] | 0x02;
        if (obu.header_size == 2)
            header[header_size++] = obu.obu.data[1];
        header_size += write_leb128(header + header_size, (uint64_t)obu.payload.size);
        return byte_writer_append(writer, header, header_size) && byte_writer_append(writer, obu.payload.data, obu.payload.size);
    }
    return true;
}

bool parameter_sets_from_extradata(parameter_sets *self, const uint8_t *extradata, int extradata_size, bitstream_format format) {
    *self = (parameter_sets){0};
    if (!extradata || extradata_size <= 0)
        return true;

    byte_writer writer = {0};
    bool success = true;
    if (format.codec_id == AV_CODEC_ID_AV1)
        success = append_av1_sequence_header(&writer, extradata, extradata_size);
    else if (!is_nal_codec(format.codec_id))
        success = true;
    else if (is_annexb(extradata, extradata_size))
        success = append_annexb_parameter_sets(&writer, extradata, extradata_size, format);
    else if (format.codec_id == AV_CODEC_ID_H264)
        success = append_avcc_parameter_sets(&writer, extradata, extradata_size, format);
    else
        success = append_hvcc_parameter_sets(&writer, extradata, extradata_size, format);

    if (!success) {
        byte_writer_free(&writer);
        return false;
    }

    self->data = writer.data;
    self->size = writer.size;
    return true;
}

bool parameter_sets_equal(const parameter_sets *a, const parameter_sets *b) {
    return a->size == b->size && (a->size == 0 || memcmp(a->data, b->data, a->size) == 0);
}

void parameter_sets_free(parameter_sets *self) {
    av_freep(&self->data);
    self->size = 0;
}

static bool replace_packet_data(AVPacket *packet, byte_writer *writer) {
    AVBufferRef *buffer = av_buffer_alloc(writer->size + AV_INPUT_BUFFER_PADDING_SIZE);
    if (!buffer) {
        byte_writer_free(writer);
        return false;
    }

    memcpy(buffer->data, writer->data, writer->size);
    memset(buffer->data + writer->size, 0, AV_INPUT_BUFFER_PADDING_SIZE);
    av_buffer_unref(&packet->buf);
    packet->buf = buffer;
    packet->data = buffer->data;
    packet->size = writer->size;
    byte_writer_free(writer);
    return true;
}

static int av1_temporal_delimiter_size(const AVPacket *packet) {
    int offset = 0;
    av1_obu obu;
    if (next_av1_obu(packet->data, packet->size, &offset, &obu) && obu.type == AV1_OBU_TEMPORAL_DELIMITER)
        return offset;
    return 0;
}

bool packet_prepend_parameter_sets(AVPacket *packet, const parameter_sets *sets, bitstream_format format) {
    if (sets->size == 0)
        return true;

    const int insert_offset = format.codec_id == AV_CODEC_ID_AV1 ? av1_temporal_delimiter_size(packet) : 0;
    byte_writer writer = {0};
    const bool built = byte_writer_append(&writer, packet->data, insert_offset)
        && byte_writer_append(&writer, sets->data, sets->size)
        && byte_writer_append(&writer, packet->data + insert_offset, packet->size - insert_offset);
    if (!built) {
        byte_writer_free(&writer);
        return false;
    }
    return replace_packet_data(packet, &writer);
}

bool packet_convert_from_annexb(AVPacket *packet, bitstream_format format) {
    if (!format.length_prefixed || !is_annexb(packet->data, packet->size))
        return true;

    byte_writer writer = {0};
    int offset = 0;
    byte_span nal;
    while (next_annexb_nal(packet->data, packet->size, &offset, &nal)) {
        if (!byte_writer_append_nal(&writer, nal, format)) {
            byte_writer_free(&writer);
            return false;
        }
    }
    return replace_packet_data(packet, &writer);
}
