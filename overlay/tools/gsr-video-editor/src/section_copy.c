#include "section_copy.h"
#include "packet_list.h"

#include <stdio.h>
#include <stdlib.h>

#define KEYFRAME_SEARCH_INITIAL_BACKOFF_US (2 * (int64_t)AV_TIME_BASE)

typedef struct {
    keyframe at_or_before_start;
    keyframe after_start;
} keyframe_search;

typedef struct {
    bool *done;
    int num_left;
} streams_progress;

typedef struct {
    int64_t cut_pts;
    int64_t audio_start_pts;
    int64_t end_us;
    timestamp_shift shift;
    bool found_keyframe;
    bool started;
    packet_list packets_before_start;
    int64_t next_reference_dts;
    streams_progress streams;
    section_encoders encoders;
} section_state;

typedef enum {
    PACKET_SKIP,
    PACKET_WRITE,
    PACKET_DECODE,
    PACKET_TRANSCODE,
    PACKET_KEEP_UNTIL_START,
    PACKET_START,
    PACKET_MISSED_KEYFRAME,
} packet_action;

static int compare_to_us(int64_t timestamp, AVRational time_base, int64_t time_us) {
    return av_compare_ts(timestamp, time_base, time_us, AV_TIME_BASE_Q);
}

static int64_t frame_duration(const AVStream *stream, const AVPacket *packet) {
    return packet->duration > 0 ? packet->duration : cut_input_frame_duration(stream);
}

static bool scan_keyframes(cut_input *input, AVPacket *packet, int64_t start_us, keyframe_search *search) {
    const AVStream *reference_stream = cut_input_reference_stream(input);
    for (;;) {
        const read_result result = cut_input_read_packet(input, packet);
        if (result != READ_PACKET)
            return result == READ_END;

        const bool is_reference = packet->stream_index == reference_stream->index;
        if (is_reference && (packet->flags & AV_PKT_FLAG_KEY)) {
            const keyframe frame = { .found = true, .pts = packet->pts, .dts = packet_decode_timestamp(packet) };
            if (compare_to_us(packet->pts, reference_stream->time_base, start_us) <= 0)
                search->at_or_before_start = frame;
            else if (!search->after_start.found)
                search->after_start = frame;
        }

        const bool decoded_past_start = is_reference && compare_to_us(packet_decode_timestamp(packet), reference_stream->time_base, start_us) > 0;
        av_packet_unref(packet);
        if (decoded_past_start && (search->at_or_before_start.found || search->after_start.found))
            return true;
    }
}

static bool find_cut_keyframe(cut_input *input, AVPacket *packet, int64_t start_us, keyframe *cut) {
    const AVRational reference_time_base = cut_input_reference_stream(input)->time_base;
    int64_t backoff_us = 0;
    for (;;) {
        const int64_t seek_us = FFMAX(start_us - backoff_us, input->start_time_us);
        const int64_t seek_timestamp = av_rescale_q_rnd(seek_us, AV_TIME_BASE_Q, reference_time_base, AV_ROUND_DOWN);
        keyframe_search search = {0};
        if (!cut_input_seek(input, seek_timestamp) || !scan_keyframes(input, packet, start_us, &search))
            return false;

        if (search.at_or_before_start.found || seek_us == input->start_time_us) {
            *cut = search.at_or_before_start.found ? search.at_or_before_start : search.after_start;
            return true;
        }

        backoff_us = backoff_us == 0 ? KEYFRAME_SEARCH_INITIAL_BACKOFF_US : backoff_us * 2;
    }
}

static void mark_stream_done(section_state *state, int stream_index) {
    state->streams.done[stream_index] = true;
    --state->streams.num_left;
}

static packet_action transcoded_reference_packet_action(section_state *state, const AVPacket *packet, AVRational time_base) {
    if (compare_to_us(packet_decode_timestamp(packet), time_base, state->end_us) >= 0) {
        mark_stream_done(state, packet->stream_index);
        return PACKET_SKIP;
    }
    return PACKET_DECODE;
}

static packet_action reference_packet_action(section_state *state, const AVPacket *packet, AVRational time_base) {
    if (state->encoders.video)
        return transcoded_reference_packet_action(state, packet, time_base);

    if (!state->started) {
        if (!state->found_keyframe) {
            if (!(packet->flags & AV_PKT_FLAG_KEY) || packet->pts < state->cut_pts)
                return PACKET_SKIP;
            if (packet->pts > state->cut_pts)
                return PACKET_MISSED_KEYFRAME;
            state->found_keyframe = true;
        }
        return packet->dts == AV_NOPTS_VALUE ? PACKET_KEEP_UNTIL_START : PACKET_START;
    }

    if (compare_to_us(packet_decode_timestamp(packet), time_base, state->end_us) >= 0) {
        mark_stream_done(state, packet->stream_index);
        return PACKET_SKIP;
    }
    return packet->pts < state->cut_pts ? PACKET_SKIP : PACKET_WRITE;
}

static packet_action other_packet_action(section_state *state, const AVPacket *packet, AVRational time_base, stream_role role) {
    if (!state->started)
        return PACKET_KEEP_UNTIL_START;

    if (compare_to_us(packet->pts, time_base, state->end_us) >= 0) {
        mark_stream_done(state, packet->stream_index);
        return PACKET_SKIP;
    }

    if (role == STREAM_TRANSCODED)
        return PACKET_TRANSCODE;

    const bool after_start = av_compare_ts(packet->pts, time_base, state->audio_start_pts, state->shift.origin_time_base) >= 0;
    return after_start ? PACKET_WRITE : PACKET_SKIP;
}

static packet_action get_packet_action(cut_input *input, section_state *state, const AVPacket *packet) {
    if (state->streams.done[packet->stream_index])
        return PACKET_SKIP;

    const AVRational time_base = input->format_ctx->streams[packet->stream_index]->time_base;
    if (packet->stream_index == input->reference_stream_index)
        return reference_packet_action(state, packet, time_base);
    return other_packet_action(state, packet, time_base, input->stream_roles[packet->stream_index]);
}

static void fill_missing_reference_dts(packet_list *packets, int reference_stream_index, int64_t next_dts, int64_t duration) {
    int num_missing = 0;
    for (int i = 0; i < packets->count; ++i) {
        const AVPacket *packet = packets->items[i];
        num_missing += packet->stream_index == reference_stream_index && packet->dts == AV_NOPTS_VALUE;
    }

    for (int i = 0; i < packets->count; ++i) {
        AVPacket *packet = packets->items[i];
        if (packet->stream_index == reference_stream_index && packet->dts == AV_NOPTS_VALUE)
            packet->dts = next_dts - (num_missing--) * duration;
    }
}

static const AVPacket *first_reference_packet(const packet_list *packets, int reference_stream_index) {
    for (int i = 0; i < packets->count; ++i) {
        if (packets->items[i]->stream_index == reference_stream_index)
            return packets->items[i];
    }
    return NULL;
}

static bool write_packet(cut_input *input, cut_output *output, AVPacket *packet, section_state *state) {
    const AVStream *stream = input->format_ctx->streams[packet->stream_index];
    const bool is_reference = packet->stream_index == input->reference_stream_index;
    if (packet->dts == AV_NOPTS_VALUE)
        packet->dts = is_reference ? state->next_reference_dts : packet->pts;
    if (is_reference)
        state->next_reference_dts = packet->dts + frame_duration(stream, packet);
    if (is_reference && state->encoders.precise && !precise_cutter_prepare_copied_packet(state->encoders.precise, packet))
        return false;
    return cut_output_write_packet(output, packet, stream, &state->shift);
}

static section_window get_section_window(const section_state *state) {
    return (section_window){
        .start_us = av_rescale_q(state->audio_start_pts, state->shift.origin_time_base, AV_TIME_BASE_Q),
        .end_us = state->end_us,
        .shift = state->shift,
    };
}

static bool transcode_packet(cut_output *output, AVPacket *packet, const section_state *state) {
    const section_window window = get_section_window(state);
    const bool transcoded = audio_transcoders_handle_packet(state->encoders.audio, output, packet, &window);
    av_packet_unref(packet);
    return transcoded;
}

static bool end_audio_section(cut_output *output, const section_state *state) {
    const section_window window = get_section_window(state);
    return audio_transcoders_end_section(state->encoders.audio, output, &window);
}

static bool handle_packet(cut_input *input, cut_output *output, AVPacket *packet, section_state *state);

static bool replay_packets_before_start(cut_input *input, cut_output *output, section_state *state) {
    packet_list packets = state->packets_before_start;
    state->packets_before_start = (packet_list){0};
    state->started = true;

    bool success = true;
    for (int i = 0; success && i < packets.count; ++i) {
        success = handle_packet(input, output, packets.items[i], state);
    }
    packet_list_free(&packets);
    return success;
}

static bool start_section(cut_input *input, cut_output *output, section_state *state, int64_t next_reference_dts, int64_t duration) {
    fill_missing_reference_dts(&state->packets_before_start, input->reference_stream_index, next_reference_dts, duration);
    state->shift.origin = first_reference_packet(&state->packets_before_start, input->reference_stream_index)->dts;
    return replay_packets_before_start(input, output, state);
}

static bool start_transcoded_section(cut_input *input, cut_output *output, section_state *state, int64_t origin) {
    state->shift.origin = origin;
    state->audio_start_pts = origin;
    return replay_packets_before_start(input, output, state);
}

static bool start_transcoded_section_when_origin_known(cut_input *input, cut_output *output, section_state *state) {
    int64_t origin = 0;
    if (state->started || !video_transcoder_get_origin(state->encoders.video, &origin))
        return true;
    return start_transcoded_section(input, output, state, origin);
}

static bool decode_packet(cut_input *input, cut_output *output, AVPacket *packet, section_state *state) {
    const bool decoded = video_transcoder_handle_packet(state->encoders.video, output, packet);
    av_packet_unref(packet);
    return decoded && start_transcoded_section_when_origin_known(input, output, state);
}

static bool end_video_section(cut_input *input, cut_output *output, section_state *state) {
    video_transcoder *video = state->encoders.video;
    if (!video)
        return true;

    if (!video_transcoder_drain(video, output) || !start_transcoded_section_when_origin_known(input, output, state))
        return false;
    if (!state->started && !start_transcoded_section(input, output, state, state->audio_start_pts))
        return false;
    return video_transcoder_end_section(video, output);
}

static bool handle_packet(cut_input *input, cut_output *output, AVPacket *packet, section_state *state) {
    const AVStream *stream = input->format_ctx->streams[packet->stream_index];
    switch (get_packet_action(input, state, packet)) {
    case PACKET_SKIP:
        av_packet_unref(packet);
        return true;
    case PACKET_WRITE:
        return write_packet(input, output, packet, state);
    case PACKET_DECODE:
        return decode_packet(input, output, packet, state);
    case PACKET_TRANSCODE:
        return transcode_packet(output, packet, state);
    case PACKET_KEEP_UNTIL_START:
        return packet_list_push(&state->packets_before_start, packet);
    case PACKET_START: {
        const int64_t next_reference_dts = packet->dts;
        const int64_t duration = frame_duration(stream, packet);
        return packet_list_push(&state->packets_before_start, packet)
            && start_section(input, output, state, next_reference_dts, duration);
    }
    case PACKET_MISSED_KEYFRAME:
        av_packet_unref(packet);
        fprintf(stderr, "gsr-video-editor: seeking to the keyframe of a section failed\n");
        return false;
    }
    return false;
}

static bool start_section_without_known_dts(cut_input *input, cut_output *output, section_state *state) {
    if (state->encoders.video || !state->found_keyframe || state->started)
        return true;

    const AVPacket *keyframe_packet = first_reference_packet(&state->packets_before_start, input->reference_stream_index);
    const int64_t duration = frame_duration(cut_input_reference_stream(input), keyframe_packet);
    return start_section(input, output, state, state->cut_pts, duration);
}

static bool copy_packets(cut_input *input, cut_output *output, AVPacket *packet, section_state *state) {
    while (state->streams.num_left > 0) {
        const read_result result = cut_input_read_packet(input, packet);
        if (result == READ_ERROR)
            return false;
        if (result == READ_END)
            return start_section_without_known_dts(input, output, state);

        const AVStream *stream = input->format_ctx->streams[packet->stream_index];
        if (compare_to_us(packet_decode_timestamp(packet), stream->time_base, state->end_us + MAX_INTERLEAVE_DISTANCE_US) > 0) {
            av_packet_unref(packet);
            return start_section_without_known_dts(input, output, state);
        }

        if (!handle_packet(input, output, packet, state)) {
            av_packet_unref(packet);
            return false;
        }
    }
    return true;
}

static section_state create_section_state(cut_input *input, cut_output *output, int64_t cut_pts, int64_t end_us, const section_encoders *encoders) {
    return (section_state){
        .cut_pts = cut_pts,
        .audio_start_pts = cut_pts,
        .end_us = end_us,
        .shift = {
            .origin_time_base = cut_input_reference_stream(input)->time_base,
            .output_offset_us = output->end_us,
        },
        .streams = {
            .done = calloc((size_t)input->num_streams, sizeof(bool)),
            .num_left = cut_input_num_read_streams(input),
        },
        .encoders = *encoders,
    };
}

static bool copy_with_state(cut_input *input, cut_output *output, AVPacket *packet, section_state *state) {
    const bool copied = state->streams.done && copy_packets(input, output, packet, state) && end_video_section(input, output, state) && end_audio_section(output, state);
    packet_list_free(&state->packets_before_start);
    free(state->streams.done);
    return copied;
}

static bool copy_section_from_keyframe(cut_input *input, cut_output *output, AVPacket *packet, const keyframe *cut, int64_t end_us, const section_encoders *encoders) {
    if (!cut_input_seek(input, FFMIN(cut->pts, cut->dts)))
        return false;

    section_state state = create_section_state(input, output, cut->pts, end_us, encoders);
    return copy_with_state(input, output, packet, &state);
}

static bool write_head_packets(cut_input *input, cut_output *output, section_head *head, section_state *state) {
    const AVStream *stream = cut_input_reference_stream(input);
    for (int i = 0; i < head->packets.count; ++i) {
        AVPacket *head_packet = head->packets.items[i];
        head_packet->stream_index = input->reference_stream_index;
        state->next_reference_dts = head_packet->dts + head_packet->duration;
        if (!precise_cutter_prepare_encoded_packet(state->encoders.precise, head_packet) || !cut_output_write_packet(output, head_packet, stream, &state->shift))
            return false;
    }
    return true;
}

static bool copy_section_with_head(cut_input *input, cut_output *output, AVPacket *packet, const keyframe *start_keyframe, int64_t end_us, section_head *head, const section_encoders *encoders) {
    if (!cut_input_seek(input, FFMIN(start_keyframe->pts, start_keyframe->dts)))
        return false;

    section_state state = create_section_state(input, output, head->copy_from_pts, end_us, encoders);
    state.audio_start_pts = head->start_pts;
    state.shift.origin = head->packets.count > 0 ? FFMIN(head->start_pts, head->packets.items[0]->dts) : head->start_pts;
    state.found_keyframe = true;
    state.started = true;
    if (state.streams.done && !write_head_packets(input, output, head, &state)) {
        free(state.streams.done);
        return false;
    }
    return copy_with_state(input, output, packet, &state);
}

static bool copy_section_precisely(cut_input *input, cut_output *output, AVPacket *packet, const keyframe *start_keyframe, int64_t start_us, int64_t end_us, const section_encoders *encoders) {
    section_head head = {0};
    if (!encode_section_head(encoders->precise, input, packet, start_keyframe, start_us, end_us, &head)) {
        fprintf(stderr, "gsr-video-editor: failed to re-encode the start of a section, cutting it at the keyframe instead\n");
        section_head_free(&head);
        return copy_section_from_keyframe(input, output, packet, start_keyframe, end_us, encoders);
    }

    const bool copied = head.needed
        ? copy_section_with_head(input, output, packet, start_keyframe, end_us, &head, encoders)
        : copy_section_from_keyframe(input, output, packet, start_keyframe, end_us, encoders);
    section_head_free(&head);
    return copied;
}

static bool copy_section_transcoded(cut_input *input, cut_output *output, AVPacket *packet, const keyframe *start_keyframe, int64_t start_us, int64_t end_us, const section_encoders *encoders) {
    if (!cut_input_seek(input, FFMIN(start_keyframe->pts, start_keyframe->dts)))
        return false;

    section_state state = create_section_state(input, output, start_keyframe->pts, end_us, encoders);
    state.audio_start_pts = av_rescale_q(start_us, AV_TIME_BASE_Q, state.shift.origin_time_base);
    state.shift.origin = state.audio_start_pts;
    state.found_keyframe = true;

    const section_window window = get_section_window(&state);
    video_transcoder_start_section(encoders->video, &window);
    return copy_with_state(input, output, packet, &state);
}

bool copy_section(cut_input *input, cut_output *output, const cut_section *section, AVPacket *packet, const section_encoders *encoders) {
    const int64_t start_us = input->start_time_us + section->start_us;
    const int64_t end_us = input->start_time_us + section->end_us;

    keyframe cut = {0};
    if (!find_cut_keyframe(input, packet, start_us, &cut))
        return false;

    if (!cut.found) {
        fprintf(stderr, "gsr-video-editor: no keyframe found for the section %.3f-%.3f, skipping it\n",
                section->start_us / (double)AV_TIME_BASE, section->end_us / (double)AV_TIME_BASE);
        return true;
    }
    if (encoders->video)
        return copy_section_transcoded(input, output, packet, &cut, start_us, end_us, encoders);
    if (encoders->precise)
        return copy_section_precisely(input, output, packet, &cut, start_us, end_us, encoders);
    return copy_section_from_keyframe(input, output, packet, &cut, end_us, encoders);
}
