#include "section_head.h"
#include "video_decoder.h"

#include <stdio.h>

#define FRAME_TIME_TOLERANCE_US 1000

typedef struct {
    precise_cutter *cutter;
    const AVStream *stream;
    AVCodecContext *decoder;
    bool encoding_started;
    int frames_sent;
    bool frame_decoded;
    bool finished;
    AVFrame *decoded;
    AVFrame *before_start;
    AVPacket *encoded;
    int64_t start_us;
    int64_t end_us;
    int64_t start_keyframe_pts;
    int64_t copy_from_dts;
    section_head *head;
} head_encoding;

bool precise_cutter_init(precise_cutter *self, const cut_input *input, const hardware_gpu *gpu) {
    *self = (precise_cutter){0};
    const AVStream *stream = cut_input_reference_stream(input);
    if (stream->codecpar->codec_type != AVMEDIA_TYPE_VIDEO)
        return false;

    const rate_control rate_control = rate_control_from_metadata(input->format_ctx->metadata, stream->codecpar);
    encoder_target target = encoder_target_from_stream(stream);
    target.low_delay = true;
    if (!encoder_choice_find(&self->encoder, stream, &target, rate_control, gpu))
        return false;

    self->codecs.encoder_reusable = encoder_choice_supports_low_delay(&self->encoder);

    self->format = bitstream_format_from_codecpar(stream->codecpar);
    if (!parameter_sets_from_extradata(&self->parameter_sets.source, stream->codecpar->extradata, stream->codecpar->extradata_size, self->format)) {
        fprintf(stderr, "gsr-video-editor: failed to parse the codec parameters of the video\n");
        precise_cutter_deinit(self);
        return false;
    }
    return true;
}

static void close_head_encoder(head_codecs *codecs) {
    video_encoder_close(&codecs->encoder);
    codecs->encoder_opened = false;
}

void precise_cutter_deinit(precise_cutter *self) {
    close_head_encoder(&self->codecs);
    avcodec_free_context(&self->codecs.decoder);
    encoder_choice_free(&self->encoder);
    parameter_sets_free(&self->parameter_sets.source);
    parameter_sets_free(&self->parameter_sets.encoder);
    *self = (precise_cutter){0};
}

static bool is_keyframe(const AVPacket *packet) {
    return packet->flags & AV_PKT_FLAG_KEY;
}

bool precise_cutter_prepare_encoded_packet(const precise_cutter *self, AVPacket *packet) {
    const parameter_set_switch *sets = &self->parameter_sets;
    if (!sets->differ || !is_keyframe(packet))
        return true;
    return packet_prepend_parameter_sets(packet, &sets->encoder, self->format);
}

bool precise_cutter_prepare_copied_packet(const precise_cutter *self, AVPacket *packet) {
    const parameter_set_switch *sets = &self->parameter_sets;
    const bool known_equal = sets->encoder_known && !sets->differ;
    if (known_equal || !is_keyframe(packet))
        return true;
    return packet_prepend_parameter_sets(packet, &sets->source, self->format);
}

static bool load_encoder_parameter_sets(precise_cutter *cutter, const AVCodecContext *encoder_ctx) {
    parameter_set_switch *sets = &cutter->parameter_sets;
    if (sets->encoder_known)
        return true;

    if (!parameter_sets_from_extradata(&sets->encoder, encoder_ctx->extradata, encoder_ctx->extradata_size, cutter->format)) {
        fprintf(stderr, "gsr-video-editor: failed to parse the codec parameters of the encoder\n");
        return false;
    }

    sets->encoder_known = true;
    sets->differ = !parameter_sets_equal(&sets->source, &sets->encoder);
    return true;
}

static bool is_at_or_before_start(const head_encoding *self, const AVFrame *frame) {
    return av_compare_ts(frame->pts, self->stream->time_base, self->start_us + FRAME_TIME_TOLERANCE_US, AV_TIME_BASE_Q) <= 0;
}

static bool is_before_end(const head_encoding *self, const AVFrame *frame) {
    return av_compare_ts(frame->pts, self->stream->time_base, self->end_us - FRAME_TIME_TOLERANCE_US, AV_TIME_BASE_Q) < 0;
}

static bool receive_encoded_packets(head_encoding *self) {
    for (;;) {
        const int result = video_encoder_receive_packet(&self->cutter->codecs.encoder, self->encoded);
        if (result == AVERROR(EAGAIN) || result == AVERROR_EOF)
            return true;

        if (result < 0) {
            fprintf(stderr, "gsr-video-editor: failed to receive an encoded packet, error: %s\n", av_err2str(result));
            return false;
        }

        if (!packet_convert_from_annexb(self->encoded, self->cutter->format) || !packet_list_push(&self->head->packets, self->encoded)) {
            av_packet_unref(self->encoded);
            return false;
        }
    }
}

static bool open_head_encoder(head_encoding *self, const AVFrame *first_frame) {
    head_codecs *codecs = &self->cutter->codecs;
    if (codecs->encoder_opened && !video_encoder_accepts_frame(&codecs->encoder, first_frame))
        close_head_encoder(codecs);

    if (codecs->encoder_opened)
        return true;

    if (!video_encoder_open(&codecs->encoder, &self->cutter->encoder, self->stream, first_frame)) {
        close_head_encoder(codecs);
        return false;
    }

    codecs->encoder_opened = true;
    return true;
}

static bool start_encoding(head_encoding *self, const AVFrame *first_frame) {
    if (first_frame->pts == self->start_keyframe_pts) {
        self->head->needed = false;
        self->finished = true;
        return true;
    }

    if (!open_head_encoder(self, first_frame))
        return false;

    self->encoding_started = true;
    self->head->needed = true;
    self->head->start_pts = first_frame->pts;
    return load_encoder_parameter_sets(self->cutter, self->cutter->codecs.encoder.codec_ctx);
}

static bool send_frame_to_encoder(head_encoding *self, AVFrame *frame) {
    video_encoder *encoder = &self->cutter->codecs.encoder;
    const bool sent = self->frames_sent == 0 ? video_encoder_send_keyframe(encoder, frame) : video_encoder_send_frame(encoder, frame);
    ++self->frames_sent;
    return sent && receive_encoded_packets(self);
}

static bool encode_frame(head_encoding *self, AVFrame *frame) {
    const bool started = self->encoding_started || start_encoding(self, frame);
    const bool encoded = started && (self->finished || send_frame_to_encoder(self, frame));
    av_frame_unref(frame);
    return encoded;
}

static bool handle_decoded_frame(head_encoding *self, AVFrame *frame) {
    self->frame_decoded = true;
    frame->pts = frame->best_effort_timestamp;
    if (frame->pts == AV_NOPTS_VALUE || !is_before_end(self, frame)) {
        av_frame_unref(frame);
        return true;
    }

    if (is_at_or_before_start(self, frame)) {
        av_frame_unref(self->before_start);
        av_frame_move_ref(self->before_start, frame);
        return true;
    }

    if (self->before_start->buf[0] && !encode_frame(self, self->before_start)) {
        av_frame_unref(frame);
        return false;
    }

    if (self->finished) {
        av_frame_unref(frame);
        return true;
    }
    return encode_frame(self, frame);
}

static bool receive_decoded_frames(head_encoding *self) {
    while (!self->finished) {
        const int result = avcodec_receive_frame(self->decoder, self->decoded);
        if (result == AVERROR(EAGAIN) || result == AVERROR_EOF)
            return true;
        if (result < 0)
            return true;
        if (!handle_decoded_frame(self, self->decoded))
            return false;
    }
    return true;
}

static bool decode_head_packets(head_encoding *self, cut_input *input, AVPacket *packet) {
    bool found_start_keyframe = false;
    while (!self->finished) {
        const read_result result = cut_input_read_packet(input, packet);
        if (result == READ_ERROR)
            return false;
        if (result == READ_END)
            break;

        if (packet->stream_index != input->reference_stream_index) {
            av_packet_unref(packet);
            continue;
        }

        if (!found_start_keyframe) {
            found_start_keyframe = is_keyframe(packet) && packet->pts == self->start_keyframe_pts;
            if (!found_start_keyframe) {
                av_packet_unref(packet);
                continue;
            }
        } else if (is_keyframe(packet)) {
            if (av_compare_ts(packet->pts, self->stream->time_base, self->end_us, AV_TIME_BASE_Q) < 0) {
                self->head->copy_from_pts = packet->pts;
                self->copy_from_dts = packet->dts;
            }
            av_packet_unref(packet);
            break;
        }

        if (av_compare_ts(packet_decode_timestamp(packet), self->stream->time_base, self->end_us, AV_TIME_BASE_Q) >= 0) {
            av_packet_unref(packet);
            break;
        }

        avcodec_send_packet(self->decoder, packet);
        av_packet_unref(packet);
        if (!receive_decoded_frames(self))
            return false;
    }

    if (!found_start_keyframe) {
        fprintf(stderr, "gsr-video-editor: seeking to the keyframe of a section failed\n");
        return false;
    }

    avcodec_send_packet(self->decoder, NULL);
    return receive_decoded_frames(self);
}

static bool finish_encoding(head_encoding *self) {
    if (self->before_start->buf[0] && !self->finished && !encode_frame(self, self->before_start))
        return false;

    if (!self->encoding_started || self->finished)
        return true;

    head_codecs *codecs = &self->cutter->codecs;
    if (!codecs->encoder_reusable)
        return video_encoder_send_frame(&codecs->encoder, NULL) && receive_encoded_packets(self);

    if (!receive_encoded_packets(self))
        return false;

    if (self->head->packets.count != self->frames_sent) {
        fprintf(stderr, "gsr-video-editor: the encoder didn't output all frames of the start of a section\n");
        return false;
    }
    return true;
}

static void set_head_timestamps(section_head *head, int64_t copy_from_dts, int64_t default_duration) {
    const bool copies_after_head = head->copy_from_pts != INT64_MAX;
    const int64_t reorder_delay = copies_after_head && copy_from_dts != AV_NOPTS_VALUE ? FFMAX(head->copy_from_pts - copy_from_dts, 0) : 0;
    for (int i = 0; i < head->packets.count; ++i) {
        AVPacket *packet = head->packets.items[i];
        const bool is_last = i + 1 == head->packets.count;
        const int64_t next_pts = !is_last ? head->packets.items[i + 1]->pts : (copies_after_head ? head->copy_from_pts : packet->pts + default_duration);
        packet->duration = next_pts > packet->pts ? next_pts - packet->pts : default_duration;
        packet->dts = packet->pts - reorder_delay;
    }
}

static AVCodecContext *get_head_decoder(precise_cutter *cutter, const AVStream *stream, bool hardware_decoding) {
    head_codecs *codecs = &cutter->codecs;
    const bool is_hardware = codecs->decoder && codecs->decoder->hw_device_ctx;
    if (codecs->decoder && is_hardware != hardware_decoding)
        avcodec_free_context(&codecs->decoder);

    if (codecs->decoder)
        avcodec_flush_buffers(codecs->decoder);
    else
        codecs->decoder = video_decoder_open(stream, hardware_decoding ? cutter->encoder.device_ctx : NULL);
    return codecs->decoder;
}

static bool encode_head(head_encoding *self, cut_input *input, AVPacket *packet, const keyframe *start_keyframe, bool hardware_decoding) {
    self->decoder = get_head_decoder(self->cutter, self->stream, hardware_decoding);
    if (!self->decoder)
        return false;

    return cut_input_seek(input, FFMIN(start_keyframe->pts, start_keyframe->dts))
        && decode_head_packets(self, input, packet)
        && finish_encoding(self);
}

static void reset_head_encoding(head_encoding *self, section_head *head) {
    av_frame_unref(self->decoded);
    av_frame_unref(self->before_start);
    section_head_free(head);
    head->copy_from_pts = INT64_MAX;
    self->encoding_started = false;
    self->frames_sent = 0;
    self->frame_decoded = false;
    self->finished = false;
    self->copy_from_dts = AV_NOPTS_VALUE;
}

bool encode_section_head(precise_cutter *cutter, cut_input *input, AVPacket *packet, const keyframe *start_keyframe, int64_t start_us, int64_t end_us, section_head *head) {
    head_encoding self = {
        .cutter = cutter,
        .stream = cut_input_reference_stream(input),
        .decoded = av_frame_alloc(),
        .before_start = av_frame_alloc(),
        .encoded = av_packet_alloc(),
        .start_us = start_us,
        .end_us = end_us,
        .start_keyframe_pts = start_keyframe->pts,
        .head = head,
    };

    bool success = self.decoded && self.before_start && self.encoded;
    if (success) {
        reset_head_encoding(&self, head);
        const bool hardware_decoding = cutter->encoder.device_type != AV_HWDEVICE_TYPE_NONE && !cutter->codecs.hardware_decoding_failed;
        success = encode_head(&self, input, packet, start_keyframe, hardware_decoding);
        if (hardware_decoding && (!success || !self.frame_decoded)) {
            cutter->codecs.hardware_decoding_failed = true;
            close_head_encoder(&cutter->codecs);
            reset_head_encoding(&self, head);
            success = encode_head(&self, input, packet, start_keyframe, false);
        }
    }

    if (success && head->needed)
        set_head_timestamps(head, self.copy_from_dts, cut_input_frame_duration(self.stream));

    if (!success || !cutter->codecs.encoder_reusable)
        close_head_encoder(&cutter->codecs);

    av_frame_free(&self.decoded);
    av_frame_free(&self.before_start);
    av_packet_free(&self.encoded);
    return success && (!head->needed || head->packets.count > 0);
}

void section_head_free(section_head *self) {
    packet_list_free(&self->packets);
    self->needed = false;
}
