#include "audio_transcoder.h"
#include "volume.h"

#include <libavfilter/buffersink.h>
#include <libavfilter/buffersrc.h>
#include <libavutil/avstring.h>
#include <libavutil/channel_layout.h>
#include <libavutil/samplefmt.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CONTINUITY_TOLERANCE_SECONDS 0.01
#define MAX_OPUS_BITRATE_PER_CHANNEL 256000

static void get_channel_layout(const AVCodecContext *codec_ctx, AVChannelLayout *layout) {
    if (codec_ctx->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC || av_channel_layout_copy(layout, &codec_ctx->ch_layout) < 0)
        av_channel_layout_default(layout, FFMAX(codec_ctx->ch_layout.nb_channels, 1));
}

static void describe_channel_layout(const AVCodecContext *codec_ctx, char *description, size_t description_size) {
    AVChannelLayout layout = {0};
    get_channel_layout(codec_ctx, &layout);
    av_channel_layout_describe(&layout, description, description_size);
    av_channel_layout_uninit(&layout);
}

static AVCodecContext *open_decoder(const AVStream *stream) {
    const AVCodec *codec = avcodec_find_decoder(stream->codecpar->codec_id);
    AVCodecContext *codec_ctx = codec ? avcodec_alloc_context3(codec) : NULL;
    if (!codec_ctx || avcodec_parameters_to_context(codec_ctx, stream->codecpar) < 0) {
        avcodec_free_context(&codec_ctx);
        return NULL;
    }

    codec_ctx->pkt_timebase = stream->time_base;
    if (avcodec_open2(codec_ctx, codec, NULL) < 0)
        avcodec_free_context(&codec_ctx);
    return codec_ctx;
}

static const enum AVSampleFormat *get_sample_formats(const AVCodec *codec) {
#if LIBAVCODEC_VERSION_INT >= AV_VERSION_INT(61, 13, 100)
    const void *formats = NULL;
    int num_formats = 0;
    if (avcodec_get_supported_config(NULL, codec, AV_CODEC_CONFIG_SAMPLE_FORMAT, 0, &formats, &num_formats) < 0)
        return NULL;
    return formats;
#else
    return codec->sample_fmts;
#endif
}

static const int *get_sample_rates(const AVCodec *codec) {
#if LIBAVCODEC_VERSION_INT >= AV_VERSION_INT(61, 13, 100)
    const void *sample_rates = NULL;
    int num_sample_rates = 0;
    if (avcodec_get_supported_config(NULL, codec, AV_CODEC_CONFIG_SAMPLE_RATE, 0, &sample_rates, &num_sample_rates) < 0)
        return NULL;
    return sample_rates;
#else
    return codec->supported_samplerates;
#endif
}

static bool supports_sample_format(const enum AVSampleFormat *formats, enum AVSampleFormat format) {
    for (int i = 0; formats[i] != AV_SAMPLE_FMT_NONE; ++i) {
        if (formats[i] == format)
            return true;
    }
    return false;
}

static enum AVSampleFormat choose_sample_format(const AVCodec *codec, enum AVSampleFormat preferred) {
    const enum AVSampleFormat *formats = get_sample_formats(codec);
    if (!formats || supports_sample_format(formats, preferred))
        return preferred;

    const enum AVSampleFormat alternative = av_get_alt_sample_fmt(preferred, !av_sample_fmt_is_planar(preferred));
    return supports_sample_format(formats, alternative) ? alternative : formats[0];
}

static int choose_sample_rate(const AVCodec *codec, int preferred) {
    const int *sample_rates = get_sample_rates(codec);
    if (!sample_rates || sample_rates[0] == 0)
        return preferred;

    int closest = sample_rates[0];
    for (int i = 0; sample_rates[i] != 0; ++i) {
        if (abs(sample_rates[i] - preferred) < abs(closest - preferred))
            closest = sample_rates[i];
    }
    return closest;
}

static int64_t get_bitrate(const audio_transcoder *transcoder, enum AVCodecID codec_id, int num_channels) {
    int64_t bitrate = 0;
    for (int i = 0; i < transcoder->num_inputs; ++i) {
        bitrate = FFMAX(bitrate, transcoder->inputs[i].stream->codecpar->bit_rate);
    }

    bitrate = bitrate > 0 ? bitrate : DEFAULT_AUDIO_BITRATE;
    return codec_id == AV_CODEC_ID_OPUS ? FFMIN(bitrate, (int64_t)MAX_OPUS_BITRATE_PER_CHANNEL * num_channels) : bitrate;
}

static const AVCodec *find_encoder_for_output(enum AVCodecID codec_id, const AVOutputFormat *output_format) {
    if (codec_id == AV_CODEC_ID_NONE || avformat_query_codec(output_format, codec_id, FF_COMPLIANCE_NORMAL) == 0)
        return NULL;
    return avcodec_find_encoder(codec_id);
}

static const AVCodec *choose_encoder(enum AVCodecID requested_codec_id, enum AVCodecID source_codec_id, const AVOutputFormat *output_format) {
    const enum AVCodecID codec_ids[] = { requested_codec_id, source_codec_id, AV_CODEC_ID_OPUS, AV_CODEC_ID_AAC, AV_CODEC_ID_VORBIS };
    for (size_t i = 0; i < FF_ARRAY_ELEMS(codec_ids); ++i) {
        const AVCodec *codec = find_encoder_for_output(codec_ids[i], output_format);
        if (codec)
            return codec;
    }
    return NULL;
}

static bool open_encoder(audio_transcoder *transcoder, enum AVCodecID requested_codec_id, const AVOutputFormat *output_format) {
    const AVCodecContext *first_decoder = transcoder->inputs[0].decoder;
    const AVCodec *codec = choose_encoder(requested_codec_id, transcoder->inputs[0].stream->codecpar->codec_id, output_format);
    if (!codec) {
        fprintf(stderr, "gsr-video-editor: found no audio encoder for the %s format\n", output_format->name);
        return false;
    }

    transcoder->encoder = avcodec_alloc_context3(codec);
    if (!transcoder->encoder)
        return false;

    AVCodecContext *encoder = transcoder->encoder;
    encoder->sample_fmt = choose_sample_format(codec, first_decoder->sample_fmt);
    encoder->sample_rate = choose_sample_rate(codec, first_decoder->sample_rate);
    encoder->time_base = (AVRational){ 1, encoder->sample_rate };
    encoder->strict_std_compliance = FF_COMPLIANCE_EXPERIMENTAL;
    get_channel_layout(first_decoder, &encoder->ch_layout);
    encoder->bit_rate = get_bitrate(transcoder, codec->id, encoder->ch_layout.nb_channels);
    if (output_format->flags & AVFMT_GLOBALHEADER)
        encoder->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;

    if (avcodec_open2(encoder, codec, NULL) < 0) {
        fprintf(stderr, "gsr-video-editor: failed to open the %s audio encoder\n", codec->name);
        return false;
    }
    return true;
}

static AVFilterContext *create_filter(AVFilterGraph *graph, const char *filter_name, const char *name, const char *args) {
    const AVFilter *filter = avfilter_get_by_name(filter_name);
    AVFilterContext *filter_ctx = NULL;
    if (!filter || avfilter_graph_create_filter(&filter_ctx, filter, name, args, NULL, graph) < 0) {
        fprintf(stderr, "gsr-video-editor: failed to create the %s audio filter\n", filter_name);
        return NULL;
    }
    return filter_ctx;
}

static AVFilterContext *create_input_filters(audio_transcoder *transcoder, int input_index) {
    audio_transcoder_input *input = &transcoder->inputs[input_index];
    char channel_layout[64];
    describe_channel_layout(input->decoder, channel_layout, sizeof(channel_layout));

    char name[32];
    char args[256];
    snprintf(name, sizeof(name), "source%d", input_index);
    snprintf(args, sizeof(args), "time_base=1/%d:sample_rate=%d:sample_fmt=%s:channel_layout=%s",
             input->decoder->sample_rate, input->decoder->sample_rate, av_get_sample_fmt_name(input->decoder->sample_fmt), channel_layout);
    input->source = create_filter(transcoder->graph, "abuffer", name, args);

    snprintf(name, sizeof(name), "volume%d", input_index);
    snprintf(args, sizeof(args), "volume=%f", input->gain);
    AVFilterContext *volume = create_filter(transcoder->graph, "volume", name, args);
    if (!input->source || !volume || avfilter_link(input->source, 0, volume, 0) < 0)
        return NULL;
    return volume;
}

static AVFilterContext *create_mix_filter(audio_transcoder *transcoder) {
    char args[64];
#if LIBAVFILTER_VERSION_INT >= AV_VERSION_INT(7, 107, 100)
    snprintf(args, sizeof(args), "inputs=%d:normalize=false", transcoder->num_inputs);
#else
    snprintf(args, sizeof(args), "inputs=%d", transcoder->num_inputs);
    fprintf(stderr, "gsr-video-editor: your ffmpeg version doesn't support disabling normalizing of mixed audio. Volume might be lower than expected\n");
#endif
    return create_filter(transcoder->graph, "amix", "amix", args);
}

static AVFilterContext *create_output_filters(audio_transcoder *transcoder) {
    const AVCodecContext *encoder = transcoder->encoder;
    char channel_layout[64];
    describe_channel_layout(encoder, channel_layout, sizeof(channel_layout));

    char args[256];
    snprintf(args, sizeof(args), "sample_fmts=%s:sample_rates=%d:channel_layouts=%s",
             av_get_sample_fmt_name(encoder->sample_fmt), encoder->sample_rate, channel_layout);
    AVFilterContext *format = create_filter(transcoder->graph, "aformat", "aformat", args);
    transcoder->sink = create_filter(transcoder->graph, "abuffersink", "sink", NULL);
    if (!format || !transcoder->sink || avfilter_link(format, 0, transcoder->sink, 0) < 0)
        return NULL;
    return format;
}

static bool create_filter_graph(audio_transcoder *transcoder) {
    transcoder->graph = avfilter_graph_alloc();
    if (!transcoder->graph)
        return false;

    AVFilterContext *output_filters = create_output_filters(transcoder);
    AVFilterContext *mix = transcoder->num_inputs > 1 ? create_mix_filter(transcoder) : NULL;
    if (!output_filters || (transcoder->num_inputs > 1 && (!mix || avfilter_link(mix, 0, output_filters, 0) < 0)))
        return false;

    for (int i = 0; i < transcoder->num_inputs; ++i) {
        AVFilterContext *input_filters = create_input_filters(transcoder, i);
        if (!input_filters || avfilter_link(input_filters, 0, mix ? mix : output_filters, mix ? (unsigned int)i : 0) < 0)
            return false;
    }

    if (avfilter_graph_config(transcoder->graph, NULL) < 0) {
        fprintf(stderr, "gsr-video-editor: failed to configure the audio filters\n");
        return false;
    }

    const AVCodecContext *encoder = transcoder->encoder;
    if (encoder->frame_size > 0 && !(encoder->codec->capabilities & AV_CODEC_CAP_VARIABLE_FRAME_SIZE))
        av_buffersink_set_frame_size(transcoder->sink, (unsigned int)encoder->frame_size);
    return true;
}

static const char *get_stream_title(const AVStream *stream) {
    const AVDictionaryEntry *title = av_dict_get(stream->metadata, "title", NULL, 0);
    if (!title)
        title = av_dict_get(stream->metadata, "name", NULL, 0);
    return title ? title->value : NULL;
}

static bool create_metadata(audio_transcoder *transcoder) {
    if (transcoder->num_inputs == 1)
        return av_dict_copy(&transcoder->metadata, transcoder->inputs[0].stream->metadata, 0) >= 0;

    char title[512] = {0};
    for (int i = 0; i < transcoder->num_inputs; ++i) {
        const char *input_title = get_stream_title(transcoder->inputs[i].stream);
        if (!input_title)
            continue;
        if (title[0] != '\0')
            av_strlcat(title, " + ", sizeof(title));
        av_strlcat(title, input_title, sizeof(title));
    }
    return title[0] == '\0' || av_dict_set(&transcoder->metadata, "title", title, 0) >= 0;
}

static int count_transcoded_streams(const cut_input *input) {
    int count = 0;
    for (int i = 0; i < input->num_streams; ++i) {
        count += input->stream_roles[i] == STREAM_TRANSCODED;
    }
    return count;
}

static bool add_input(audio_transcoder *transcoder, const AVStream *stream, double volume) {
    audio_transcoder_input *input = &transcoder->inputs[transcoder->num_inputs];
    *input = (audio_transcoder_input){ .stream = stream, .gain = volume_to_gain((float)volume) };
    input->decoder = open_decoder(stream);
    if (!input->decoder) {
        fprintf(stderr, "gsr-video-editor: failed to open the decoder for audio stream %d\n", stream->index);
        return false;
    }

    ++transcoder->num_inputs;
    return true;
}

static bool add_inputs(audio_transcoders *self, const cut_input *input, const audio_selection *selection, int num_transcoded_streams) {
    for (int i = 0; i < input->num_streams; ++i) {
        if (input->stream_roles[i] != STREAM_TRANSCODED)
            continue;

        audio_transcoder *transcoder = selection->merge ? &self->items[0] : &self->items[self->count];
        if (!transcoder->inputs) {
            transcoder->inputs = calloc((size_t)(selection->merge ? num_transcoded_streams : 1), sizeof(audio_transcoder_input));
            transcoder->output_stream_index = -1;
            ++self->count;
        }

        if (!transcoder->inputs || !add_input(transcoder, input->format_ctx->streams[i], audio_selection_find(selection, i)->volume))
            return false;
    }
    return true;
}

bool audio_transcoders_init(audio_transcoders *self, const cut_input *input, const audio_selection *selection, const AVOutputFormat *output_format) {
    *self = (audio_transcoders){0};
    const int num_transcoded_streams = count_transcoded_streams(input);
    if (num_transcoded_streams == 0)
        return true;

    self->items = calloc((size_t)num_transcoded_streams, sizeof(audio_transcoder));
    self->decoded = av_frame_alloc();
    self->trimmed = av_frame_alloc();
    self->filtered = av_frame_alloc();
    self->encoded = av_packet_alloc();
    if (!self->items || !self->decoded || !self->trimmed || !self->filtered || !self->encoded || !add_inputs(self, input, selection, num_transcoded_streams))
        return false;

    for (int i = 0; i < self->count; ++i) {
        audio_transcoder *transcoder = &self->items[i];
        if (!open_encoder(transcoder, selection->codec, output_format) || !create_metadata(transcoder) || !create_filter_graph(transcoder))
            return false;
    }
    return true;
}

void audio_transcoders_deinit(audio_transcoders *self) {
    for (int i = 0; i < self->count; ++i) {
        audio_transcoder *transcoder = &self->items[i];
        for (int j = 0; j < transcoder->num_inputs; ++j) {
            avcodec_free_context(&transcoder->inputs[j].decoder);
        }
        free(transcoder->inputs);
        avfilter_graph_free(&transcoder->graph);
        avcodec_free_context(&transcoder->encoder);
        av_dict_free(&transcoder->metadata);
    }
    free(self->items);
    av_frame_free(&self->decoded);
    av_frame_free(&self->trimmed);
    av_frame_free(&self->filtered);
    av_packet_free(&self->encoded);
    *self = (audio_transcoders){0};
}

audio_transcoder *audio_transcoders_find(audio_transcoders *self, int stream_index, int *input_index) {
    for (int i = 0; i < self->count; ++i) {
        for (int j = 0; j < self->items[i].num_inputs; ++j) {
            if (self->items[i].inputs[j].stream->index == stream_index) {
                *input_index = j;
                return &self->items[i];
            }
        }
    }
    return NULL;
}

static bool send_samples(audio_transcoders *self, audio_transcoder_input *input, const AVFrame *frame, int first_sample, int num_samples) {
    const AVCodecContext *decoder = input->decoder;
    AVFrame *samples = self->trimmed;
    av_frame_unref(samples);
    samples->format = decoder->sample_fmt;
    samples->sample_rate = decoder->sample_rate;
    samples->nb_samples = num_samples;
    get_channel_layout(decoder, &samples->ch_layout);
    if (av_frame_get_buffer(samples, 0) < 0)
        return false;

    const int num_channels = samples->ch_layout.nb_channels;
    if (frame)
        av_samples_copy(samples->extended_data, frame->extended_data, 0, first_sample, num_samples, num_channels, decoder->sample_fmt);
    else
        av_samples_set_silence(samples->extended_data, 0, num_samples, num_channels, decoder->sample_fmt);

    samples->pts = input->next_sample;
    input->next_sample += num_samples;
    return av_buffersrc_add_frame(input->source, samples) >= 0;
}

static bool send_silence(audio_transcoders *self, audio_transcoder_input *input, int64_t num_samples) {
    while (num_samples > 0) {
        const int chunk_samples = (int)FFMIN(num_samples, input->decoder->sample_rate);
        if (!send_samples(self, input, NULL, 0, chunk_samples))
            return false;
        num_samples -= chunk_samples;
    }
    return true;
}

static bool add_decoded_frame(audio_transcoders *self, audio_transcoder_input *input, const AVFrame *frame, const section_window *window) {
    const int64_t timestamp = frame->best_effort_timestamp;
    if (timestamp == AV_NOPTS_VALUE || frame->nb_samples <= 0)
        return true;

    const int sample_rate = input->decoder->sample_rate;
    const int64_t frame_us = av_rescale_q(timestamp, input->stream->time_base, AV_TIME_BASE_Q);
    int64_t first_sample = frame_us < window->start_us ? av_rescale(window->start_us - frame_us, sample_rate, AV_TIME_BASE) : 0;
    const int64_t end_sample = FFMIN(frame->nb_samples, av_rescale(window->end_us - frame_us, sample_rate, AV_TIME_BASE));
    if (end_sample <= first_sample)
        return true;

    const int64_t output_sample = av_rescale(timestamp_shift_apply_us(&window->shift, frame_us), sample_rate, AV_TIME_BASE) + first_sample;
    const int64_t tolerance = (int64_t)(CONTINUITY_TOLERANCE_SECONDS * sample_rate);
    const int64_t gap = output_sample - input->next_sample;
    if (gap > tolerance && !send_silence(self, input, gap))
        return false;
    if (gap < -tolerance)
        first_sample -= gap;

    if (end_sample <= first_sample)
        return true;
    return send_samples(self, input, frame, (int)first_sample, (int)(end_sample - first_sample));
}

static bool receive_decoded_frames(audio_transcoders *self, audio_transcoder_input *input, const section_window *window) {
    while (avcodec_receive_frame(input->decoder, self->decoded) >= 0) {
        const bool added = add_decoded_frame(self, input, self->decoded, window);
        av_frame_unref(self->decoded);
        if (!added)
            return false;
    }
    return true;
}

static bool align_inputs(audio_transcoders *self, audio_transcoder *transcoder) {
    int64_t end_us = 0;
    for (int i = 0; i < transcoder->num_inputs; ++i) {
        const audio_transcoder_input *input = &transcoder->inputs[i];
        end_us = FFMAX(end_us, av_rescale(input->next_sample, AV_TIME_BASE, input->decoder->sample_rate));
    }

    for (int i = 0; i < transcoder->num_inputs; ++i) {
        audio_transcoder_input *input = &transcoder->inputs[i];
        const int64_t end_sample = av_rescale(end_us, input->decoder->sample_rate, AV_TIME_BASE);
        if (!send_silence(self, input, end_sample - input->next_sample))
            return false;
    }
    return true;
}

static bool write_encoded_packets(audio_transcoders *self, audio_transcoder *transcoder, cut_output *output) {
    while (avcodec_receive_packet(transcoder->encoder, self->encoded) >= 0) {
        self->encoded->stream_index = transcoder->output_stream_index;
        if (!cut_output_write_encoded_packet(output, self->encoded, transcoder->encoder->time_base))
            return false;
    }
    return true;
}

static bool encode_filtered_frames(audio_transcoders *self, audio_transcoder *transcoder, cut_output *output) {
    for (;;) {
        const int result = av_buffersink_get_frame(transcoder->sink, self->filtered);
        if (result == AVERROR(EAGAIN))
            return true;

        if (result == AVERROR_EOF) {
            avcodec_send_frame(transcoder->encoder, NULL);
            return write_encoded_packets(self, transcoder, output);
        }

        if (result < 0)
            return false;

        self->filtered->pts = av_rescale_q(self->filtered->pts, av_buffersink_get_time_base(transcoder->sink), transcoder->encoder->time_base);
        const int send_result = avcodec_send_frame(transcoder->encoder, self->filtered);
        av_frame_unref(self->filtered);
        if (send_result < 0) {
            fprintf(stderr, "gsr-video-editor: failed to encode audio, error: %s\n", av_err2str(send_result));
            return false;
        }

        if (!write_encoded_packets(self, transcoder, output))
            return false;
    }
}

bool audio_transcoders_handle_packet(audio_transcoders *self, cut_output *output, const AVPacket *packet, const section_window *window) {
    int input_index = 0;
    audio_transcoder *transcoder = audio_transcoders_find(self, packet->stream_index, &input_index);
    if (!transcoder)
        return true;

    audio_transcoder_input *input = &transcoder->inputs[input_index];
    if (avcodec_send_packet(input->decoder, packet) < 0)
        return true;
    return receive_decoded_frames(self, input, window) && encode_filtered_frames(self, transcoder, output);
}

bool audio_transcoders_end_section(audio_transcoders *self, cut_output *output, const section_window *window) {
    for (int i = 0; i < self->count; ++i) {
        audio_transcoder *transcoder = &self->items[i];
        for (int j = 0; j < transcoder->num_inputs; ++j) {
            audio_transcoder_input *input = &transcoder->inputs[j];
            avcodec_send_packet(input->decoder, NULL);
            const bool received = receive_decoded_frames(self, input, window);
            avcodec_flush_buffers(input->decoder);
            if (!received)
                return false;
        }

        if (!align_inputs(self, transcoder) || !encode_filtered_frames(self, transcoder, output))
            return false;
    }
    return true;
}

bool audio_transcoders_finish(audio_transcoders *self, cut_output *output) {
    for (int i = 0; i < self->count; ++i) {
        audio_transcoder *transcoder = &self->items[i];
        for (int j = 0; j < transcoder->num_inputs; ++j) {
            if (av_buffersrc_add_frame(transcoder->inputs[j].source, NULL) < 0)
                return false;
        }

        if (!encode_filtered_frames(self, transcoder, output))
            return false;
    }
    return true;
}
