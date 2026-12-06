#include "edit_job.h"
#include "audio_transcoder.h"
#include "cut_input.h"
#include "cut_output.h"
#include "section_copy.h"

#include <math.h>
#include <stdio.h>

#define SAME_FRAME_RATE_TOLERANCE 0.01
#define MAX_FRAME_RATE_DENOMINATOR 1001
#define FIRST_PASS_PROGRESS 15

typedef struct {
    hardware_gpu gpu;
    cut_input input;
    cut_output output;
    audio_transcoders audio;
    video_transcoder video;
    precise_cutter precise;
    section_encoders encoders;
    AVPacket *packet;
} edit_job;

static bool is_cancelled(const edit_options *options) {
    return options->interrupt_callback.callback && options->interrupt_callback.callback(options->interrupt_callback.opaque);
}

static int64_t get_output_duration_us(const cut_sections *sections) {
    int64_t duration_us = 0;
    for (int i = 0; i < sections->count; ++i) {
        duration_us += sections->items[i].end_us - sections->items[i].start_us;
    }
    return duration_us;
}

static int64_t get_copied_audio_bitrate(const cut_input *input) {
    int64_t bitrate = 0;
    for (int i = 0; i < input->num_streams; ++i) {
        if (i == input->reference_stream_index || input->stream_roles[i] != STREAM_COPIED)
            continue;

        const int64_t stream_bitrate = input->format_ctx->streams[i]->codecpar->bit_rate;
        bitrate += stream_bitrate > 0 ? stream_bitrate : DEFAULT_AUDIO_BITRATE;
    }
    return bitrate;
}

static int64_t get_transcoded_audio_bitrate(const audio_transcoders *transcoders) {
    int64_t bitrate = 0;
    for (int i = 0; i < transcoders->count; ++i) {
        bitrate += transcoders->items[i].encoder->bit_rate;
    }
    return bitrate;
}

/* The frame rate ends up in the h264/hevc timing info. A precise fraction like 490000/8153 makes mesa 26.2 (radeonsi) loop forever while parsing the sps */
static AVRational get_sections_frame_rate(edit_job *job, int64_t num_frames, int64_t duration_us) {
    if (num_frames <= 0 || duration_us <= 0)
        return (AVRational){ 0, 0 };

    const double frame_rate = (double)num_frames * AV_TIME_BASE / duration_us;
    const AVRational stream_frame_rate = cut_input_reference_stream(&job->input)->avg_frame_rate;
    if (stream_frame_rate.num > 0 && stream_frame_rate.den > 0 && fabs(frame_rate / av_q2d(stream_frame_rate) - 1.0) < SAME_FRAME_RATE_TOLERANCE)
        return stream_frame_rate;
    return av_d2q(frame_rate, MAX_FRAME_RATE_DENOMINATOR);
}

static int64_t get_bitrate(int64_t num_bytes, int64_t duration_us) {
    if (num_bytes <= 0 || duration_us <= 0)
        return 0;
    return (int64_t)((double)num_bytes * 8.0 * AV_TIME_BASE / duration_us);
}

static void measure_sections_for_target_size(edit_job *job, const cut_sections *sections, transcode_output_info *output_info) {
    sections_measurement measurement;
    if (!cut_input_measure_sections(&job->input, sections, job->packet, &measurement))
        return;

    output_info->frame_rate = get_sections_frame_rate(job, measurement.num_reference_frames, output_info->duration_us);
    output_info->source_video_bitrate = get_bitrate(measurement.reference_bytes, output_info->duration_us);
    output_info->audio_bitrate = get_bitrate(measurement.copied_audio_bytes, output_info->duration_us) + get_transcoded_audio_bitrate(&job->audio);
}

static bool select_device(edit_job *job, const edit_options *options) {
    if (!options->device_id || hardware_gpu_select_device(&job->gpu, options->device_id))
        return true;

    fprintf(stderr, "gsr-video-editor: no device with the id \"%s\" was found\n", options->device_id);
    return false;
}

static bool open_input(edit_job *job, const edit_options *options, const audio_selection *audio, cut_sections *sections) {
    if (!cut_input_open(&job->input, options->input_filepath, audio, options->interrupt_callback))
        return false;

    const int64_t duration_us = cut_input_duration_us(&job->input);
    if (sections->count == 0) {
        if (duration_us <= 0) {
            fprintf(stderr, "gsr-video-editor: the duration of the video is unknown, the sections have to be set\n");
            return false;
        }
        if (!cut_sections_set_whole(sections, duration_us))
            return false;
    }

    cut_sections_clamp_and_merge(sections, duration_us);
    if (sections->count == 0) {
        fprintf(stderr, "gsr-video-editor: none of the sections are inside the video\n");
        return false;
    }

    if (!cut_input_include_frames_at_section_ends(&job->input, sections, job->packet))
        return false;
    cut_sections_clamp_and_merge(sections, duration_us);
    return true;
}

static bool init_video_transcoding(edit_job *job, const edit_options *options, const cut_sections *sections) {
    transcode_output_info output_info = {
        .duration_us = get_output_duration_us(sections),
        .audio_bitrate = get_copied_audio_bitrate(&job->input) + get_transcoded_audio_bitrate(&job->audio),
    };
    if (options->video.target_size_mib > 0.0)
        measure_sections_for_target_size(job, sections, &output_info);

    job->encoders.video = &job->video;
    return video_transcoder_init(&job->video, &job->input, &options->video, &output_info, job->output.format_ctx->oformat, &job->gpu, job->packet);
}

static bool init_video_encoding(edit_job *job, const edit_options *options, const cut_sections *sections) {
    if (video_transcode_options_enabled(&options->video, cut_input_reference_stream(&job->input)))
        return init_video_transcoding(job, options, sections);

    if (!options->precise)
        return true;

    if (precise_cutter_init(&job->precise, &job->input, &job->gpu))
        job->encoders.precise = &job->precise;
    else
        fprintf(stderr, "gsr-video-editor: precise cutting is not possible for this video, cutting at keyframes instead\n");
    return true;
}

static bool set_rate_control_metadata(AVDictionary **metadata, const rate_control *rate_control) {
    if (!av_dict_get(*metadata, "gsr_bitrate_mode", NULL, 0))
        return true;

    if (rate_control->mode != RATE_CONTROL_QP) {
        return av_dict_set(metadata, "gsr_bitrate_mode", "cbr", 0) >= 0
            && av_dict_set_int(metadata, "gsr_video_bitrate", rate_control->bitrate, 0) >= 0
            && av_dict_set(metadata, "gsr_qp", NULL, 0) >= 0;
    }

    return av_dict_set(metadata, "gsr_bitrate_mode", "qp", 0) >= 0
        && av_dict_set_int(metadata, "gsr_qp", rate_control->qp, 0) >= 0
        && av_dict_set(metadata, "gsr_video_bitrate", NULL, 0) >= 0;
}

static bool add_video_stream(edit_job *job, const AVStream *input_stream) {
    if (!job->encoders.video)
        return cut_output_add_copied_stream(&job->output, input_stream);

    job->video.output_stream_index = cut_output_add_encoded_stream(&job->output, job->video.encoder.codec_ctx, input_stream->metadata);
    if (job->video.output_stream_index < 0 || !set_rate_control_metadata(&job->output.format_ctx->metadata, &job->video.encoder_choice.rate_control))
        return false;
    return cut_output_copy_display_matrix(&job->output, job->video.output_stream_index, input_stream)
        && (video_transcoder_tonemaps(&job->video) || cut_output_copy_hdr_metadata(&job->output, job->video.output_stream_index, input_stream));
}

static bool add_output_streams(edit_job *job) {
    const cut_input *input = &job->input;
    for (int i = 0; i < input->num_streams; ++i) {
        const AVStream *input_stream = input->format_ctx->streams[i];
        if (i == input->reference_stream_index) {
            if (!add_video_stream(job, input_stream))
                return false;
            continue;
        }

        if (input->stream_roles[i] == STREAM_COPIED && !cut_output_add_copied_stream(&job->output, input_stream))
            return false;

        int input_index = 0;
        audio_transcoder *transcoder = input->stream_roles[i] == STREAM_TRANSCODED ? audio_transcoders_find(&job->audio, i, &input_index) : NULL;
        if (transcoder && input_index == 0) {
            transcoder->output_stream_index = cut_output_add_encoded_stream(&job->output, transcoder->encoder, transcoder->metadata);
            if (transcoder->output_stream_index < 0)
                return false;
        }
    }
    return true;
}

static bool create_output(edit_job *job, const edit_options *options, const audio_selection *audio, const cut_sections *sections) {
    if (!cut_output_create(&job->output, options->output_filepath, &job->input))
        return false;

    cut_input_transcode_unsupported_audio(&job->input, job->output.format_ctx->oformat);
    return audio_transcoders_init(&job->audio, &job->input, audio, job->output.format_ctx->oformat) && init_video_encoding(job, options, sections);
}

static bool uses_two_passes(const edit_job *job) {
    return job->encoders.video && video_transcoder_uses_two_passes(&job->video);
}

static bool copy_sections(edit_job *job, cut_output *output, const cut_sections *sections, const section_encoders *encoders) {
    bool success = true;
    for (int i = 0; success && i < sections->count; ++i) {
        success = copy_section(&job->input, output, &sections->items[i], job->packet, encoders);
    }
    return success;
}

static bool run_first_pass(edit_job *job, const edit_options *options, const cut_sections *sections) {
    if (!uses_two_passes(job))
        return true;

    cut_output first_pass_output = {0};
    progress_reporter_init(&first_pass_output.progress, options->report_progress, get_output_duration_us(sections), (progress_range){ 0, FIRST_PASS_PROGRESS });

    audio_transcoders no_audio = {0};
    const section_encoders encoders = { .video = &job->video, .audio = &no_audio };
    cut_input_set_reads_reference_only(&job->input, true);
    const bool success = copy_sections(job, &first_pass_output, sections, &encoders) && video_transcoder_start_second_pass(&job->video, &first_pass_output);
    cut_input_set_reads_reference_only(&job->input, false);
    return success;
}

static bool open_output(edit_job *job, const edit_options *options, const cut_sections *sections) {
    const progress_range range = { uses_two_passes(job) ? FIRST_PASS_PROGRESS : 0, PROGRESS_MAX };
    progress_reporter_init(&job->output.progress, options->report_progress, get_output_duration_us(sections), range);
    return add_output_streams(job) && cut_output_write_header(&job->output, options->output_filepath);
}

static bool finish_output(edit_job *job, const edit_options *options) {
    return (!job->encoders.video || video_transcoder_finish(&job->video, &job->output))
        && audio_transcoders_finish(&job->audio, &job->output)
        && cut_output_finish(&job->output, options->output_filepath);
}

bool edit_video(const edit_options *options, const audio_selection *audio, cut_sections *sections) {
    edit_job job = {0};
    job.encoders.audio = &job.audio;
    job.packet = av_packet_alloc();

    bool success = job.packet && select_device(&job, options) && open_input(&job, options, audio, sections)
        && create_output(&job, options, audio, sections)
        && run_first_pass(&job, options, sections)
        && open_output(&job, options, sections)
        && copy_sections(&job, &job.output, sections, &job.encoders);

    if (is_cancelled(options)) {
        fprintf(stderr, "gsr-video-editor: cancelled\n");
        success = false;
    }
    success = success && finish_output(&job, options);

    cut_output_close(&job.output);
    video_transcoder_deinit(&job.video);
    audio_transcoders_deinit(&job.audio);
    precise_cutter_deinit(&job.precise);
    cut_input_close(&job.input);
    av_packet_free(&job.packet);
    return success;
}
