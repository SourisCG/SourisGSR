#include "../../include/encoder/encoder.h"
#include "../../include/log.h"
#include "../../include/utils.h"
#include "../../include/ffmpeg_utils.h"

#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <inttypes.h>
#include <time.h>
#include <errno.h>

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>

#ifdef _WIN32
#define strdup _strdup
#endif

#ifndef _WIN32
static uint64_t clock_gettime_microseconds(clockid_t clock_id) {
    struct timespec ts;
    ts.tv_sec = 0;
    ts.tv_nsec = 0;
    clock_gettime(clock_id, &ts);
    return (uint64_t)ts.tv_sec * 1000000ULL + (uint64_t)ts.tv_nsec / 1000ULL;
}
#endif

static void gsr_write_first_frame_timestamp_file(const char *filepath) {
#ifdef _WIN32
    const uint64_t evdev_compatible_ts = (uint64_t)(platform_clock_get_monotonic_seconds() * 1000000.0);
    struct timespec ts = {0, 0};
    timespec_get(&ts, TIME_UTC);
    const uint64_t unix_time_microsec = (uint64_t)ts.tv_sec * 1000000ULL + (uint64_t)ts.tv_nsec / 1000ULL;
#else
    const uint64_t evdev_compatible_ts = clock_gettime_microseconds(CLOCK_MONOTONIC);
    const uint64_t unix_time_microsec = clock_gettime_microseconds(CLOCK_REALTIME);
#endif

    FILE *file = fopen(filepath, "w");
    if(!file) {
        gsr_log(GSR_LOG_LEVEL_WARNING, "failed to open timestamp file '%s': %s", filepath, strerror(errno));
        return;
    }

    fputs("monotonic_microsec\trealtime_microsec\n", file);
    fprintf(file, "%" PRIu64 "\t%" PRIu64 "\n", evdev_compatible_ts, unix_time_microsec);
    fclose(file);
}

static void gsr_encoder_write_packet_to_destinations(gsr_encoder *self, AVCodecContext *codec_context,
                                                    AVPacket *av_packet, int stream_index,
                                                    int64_t fallback_pts);

static void* gsr_encoder_writer_thread(void *userdata) {
    gsr_encoder *self = (gsr_encoder*)userdata;
    for (;;) {
        gsr_queued_packet queued;
        if (!gsr_packet_queue_pop(self->write_queue, &queued, 100)) {
            if (atomic_load(&self->writer_stop) && gsr_packet_queue_depth(self->write_queue) == 0)
                break;
            continue;
        }

        atomic_store(&self->writer_in_flight, 1);
        const uint64_t start_ns = (uint64_t)(platform_clock_get_monotonic_seconds() * 1e9);
        if (queued.packet) {
            gsr_encoder_write_packet_to_destinations(self, queued.codec_context, queued.packet,
                                                     queued.stream_index, queued.fallback_pts);
            av_packet_free(&queued.packet);
        }
        const uint64_t end_ns = (uint64_t)(platform_clock_get_monotonic_seconds() * 1e9);
        atomic_fetch_add_explicit(&self->mux_ns, end_ns - start_ns, memory_order_relaxed);
        atomic_store(&self->writer_in_flight, 0);
    }
    return NULL;
}

bool gsr_encoder_init(gsr_encoder *self, gsr_replay_storage replay_storage, size_t replay_buffer_num_packets, double replay_buffer_time, const char *replay_directory) {    memset(self, 0, sizeof(*self));
    self->num_recording_destinations = 0;
    self->recording_destination_id_counter = 0;
    self->first_pts = -1;
    atomic_init(&self->writer_stop, 0);
    atomic_init(&self->writer_in_flight, 0);
    atomic_init(&self->mux_ns, 0);
    atomic_init(&self->writer_dropped, 0);

    platform_mutex_init(&self->file_write_mutex);
    self->file_write_mutex_created = true;

    platform_mutex_init(&self->replay_mutex);
    self->replay_mutex_created = true;

    /* Bounded so a stopped disk cannot grow memory without limit. The queue
       holds several seconds of 1080p60 packets; overflow drops the oldest
       packet instead of stalling the capture thread. */
    self->write_queue = gsr_packet_queue_create(4096, 256u * 1024u * 1024u);
    if (self->write_queue) {
        if (platform_thread_create(&self->write_thread, gsr_encoder_writer_thread, self))
            self->write_thread_created = true;
        else
            gsr_log(GSR_LOG_LEVEL_WARNING, "gsr_encoder_init: failed to create writer thread, muxing on the capture thread");
    }

    if(replay_buffer_num_packets > 0) {
        self->replay_buffer = gsr_replay_buffer_create(replay_storage, replay_directory, replay_buffer_time, replay_buffer_num_packets);
        if(!self->replay_buffer) {
            gsr_log(GSR_LOG_LEVEL_ERROR, "gsr_encoder_init: failed to create replay buffer");
            gsr_encoder_deinit(self, false);
            return false;
        }
    }

    return true;
}

void gsr_encoder_deinit(gsr_encoder *self, bool exiting)  {
    /* Drain muxer writes before destinations are torn down. */
    gsr_encoder_flush(self);

    if(self->write_thread_created) {
        atomic_store(&self->writer_stop, 1);
        gsr_packet_queue_shutdown(self->write_queue);
        platform_thread_join(self->write_thread, NULL);
        self->write_thread_created = false;
    }
    if(self->write_queue) {
        gsr_packet_queue_destroy(self->write_queue);
        self->write_queue = NULL;
    }

    if(self->file_write_mutex_created)
        platform_mutex_lock(&self->file_write_mutex);
    for(size_t i = 0; i < self->num_recording_destinations; ++i) {
        free(self->recording_destinations[i].first_frame_ts_filepath);
        self->recording_destinations[i].first_frame_ts_filepath = NULL;
        self->recording_destinations[i].first_frame_ts_written = false;
        if(self->recording_destinations[i].write_mutex_created) {
            self->recording_destinations[i].write_mutex_created = false;
            platform_mutex_destroy(&self->recording_destinations[i].write_mutex);
        }
    }
    if(self->file_write_mutex_created)
        platform_mutex_unlock(&self->file_write_mutex);

    if(self->replay_buffer) {
        platform_mutex_lock(&self->replay_mutex);
        if(exiting)
            gsr_replay_buffer_destroy_at_exit(self->replay_buffer);
        else
            gsr_replay_buffer_destroy(self->replay_buffer);
        self->replay_buffer = NULL;
        platform_mutex_unlock(&self->replay_mutex);
    }

    if(self->file_write_mutex_created) {
        self->file_write_mutex_created = false;
        platform_mutex_destroy(&self->file_write_mutex);
    }

    if(self->replay_mutex_created) {
        self->replay_mutex_created = false;
        platform_mutex_destroy(&self->replay_mutex);
    }

    self->num_recording_destinations = 0;
    self->recording_destination_id_counter = 0;
    self->first_pts = -1;
}

/* The streams of a recording all write to the same output file, so the format context identifies the streams that belong to the same recording.
   Every stream counts its pts from the time the capture started, which makes it possible to convert the video pts to the time base of the other streams */
static void gsr_encoder_recording_group_set_first_pts(gsr_encoder *self, const gsr_encoder_recording_destination *video_destination, AVRational video_time_base) {
    for(size_t i = 0; i < self->num_recording_destinations; ++i) {
        gsr_encoder_recording_destination *recording_destination = &self->recording_destinations[i];
        if(recording_destination->format_context != video_destination->format_context || recording_destination->first_pts != GSR_RECORDING_FIRST_PTS_NEXT_KEYFRAME)
            continue;

        recording_destination->first_pts = av_rescale_q(video_destination->first_pts, video_time_base, recording_destination->codec_context->time_base);
    }
}

/* Video encoders such as libx264 output the packet of a frame that was sent to it several frames earlier */
static int64_t gsr_encoder_get_packet_timestamp(const AVCodecContext *codec_context, int64_t packet_timestamp, int64_t sent_frame_pts) {
    if(codec_context->codec_type == AVMEDIA_TYPE_VIDEO && packet_timestamp != AV_NOPTS_VALUE)
        return packet_timestamp;
    return sent_frame_pts;
}

static void gsr_encoder_write_packet_to_destinations(gsr_encoder *self, AVCodecContext *codec_context,
                                                    AVPacket *av_packet, int stream_index,
                                                    int64_t fallback_pts) {
    const int64_t packet_pts_timestamp = gsr_encoder_get_packet_timestamp(codec_context, av_packet->pts, fallback_pts);
    const int64_t packet_dts_timestamp = gsr_encoder_get_packet_timestamp(codec_context, av_packet->dts, fallback_pts);

    platform_mutex_lock(&self->file_write_mutex);
    const bool is_keyframe = av_packet->flags & AV_PKT_FLAG_KEY;
    for(size_t i = 0; i < self->num_recording_destinations; ++i) {
        gsr_encoder_recording_destination *recording_destination = &self->recording_destinations[i];
        if(recording_destination->codec_context != codec_context)
            continue;

        if(is_keyframe)
            recording_destination->has_received_keyframe = true;
        else if(!recording_destination->has_received_keyframe)
            continue;

        if(recording_destination->first_pts == GSR_RECORDING_FIRST_PTS_NEXT_KEYFRAME) {
            /* A recording starts at a video keyframe, which can be up to one key interval after the recording was started.
               Every stream of the recording starts at that keyframe, otherwise the audio is out of sync with the video */
            if(codec_context->codec_type != AVMEDIA_TYPE_VIDEO)
                continue;

            recording_destination->first_pts = packet_dts_timestamp;
            gsr_encoder_recording_group_set_first_pts(self, recording_destination, codec_context->time_base);
        }

        const int64_t packet_pts = packet_pts_timestamp - recording_destination->first_pts;
        const int64_t packet_dts = packet_dts_timestamp - recording_destination->first_pts;
        /* Audio that was captured before the first video keyframe of the recording */
        if(packet_pts < 0)
            continue;

        if(recording_destination->first_frame_ts_filepath && !recording_destination->first_frame_ts_written) {
            gsr_write_first_frame_timestamp_file(recording_destination->first_frame_ts_filepath);
            recording_destination->first_frame_ts_written = true;
        }

        av_packet->stream_index = stream_index;
        av_packet->pts = packet_pts;
        av_packet->dts = packet_dts;

        av_packet_rescale_ts(av_packet, codec_context->time_base, recording_destination->stream->time_base);
        // TODO: Is av_interleaved_write_frame needed?. Answer: might be needed for mkv but dont use it! it causes frames to be inconsistent, skipping frames and duplicating frames.
        // TODO: av_interleaved_write_frame might be needed for cfr, or always for flv
        if(recording_destination->write_mutex_created)
            platform_mutex_lock(&recording_destination->write_mutex);
        const int ret = av_write_frame(recording_destination->format_context, av_packet);
        if(recording_destination->write_mutex_created)
            platform_mutex_unlock(&recording_destination->write_mutex);
        if(ret >= 0)
            gsr_av_format_context_mark_packet_written(recording_destination->format_context);
        if(ret < 0) {
            char error_buffer[AV_ERROR_MAX_STRING_SIZE];
            if(av_strerror(ret, error_buffer, sizeof(error_buffer)) < 0)
                snprintf(error_buffer, sizeof(error_buffer), "Unknown error");
            gsr_log(GSR_LOG_LEVEL_ERROR, "gsr_encoder_receive_packets: failed to write frame index %d to muxer, reason: %s (%d)", av_packet->stream_index, error_buffer, ret);
        }
    }
    platform_mutex_unlock(&self->file_write_mutex);
}

void gsr_encoder_receive_packets(gsr_encoder *self, AVCodecContext *codec_context, int64_t pts, int stream_index) {
    for(;;) {
        AVPacket *av_packet = av_packet_alloc();
        if(!av_packet)
            break;

        av_packet->data = NULL;
        av_packet->size = 0;
        int res = avcodec_receive_packet(codec_context, av_packet);
        if(res == 0) { // we have a packet, send the packet to the muxer
            const int64_t packet_pts_timestamp = gsr_encoder_get_packet_timestamp(codec_context, av_packet->pts, pts);
            const int64_t packet_dts_timestamp = gsr_encoder_get_packet_timestamp(codec_context, av_packet->dts, pts);

            /* first_pts is shared by all encoder streams and may be updated
               from audio and video threads concurrently. Only the timestamp
               normalization needs the lock; the queue push must not wait on
               the muxer/disk. */
            platform_mutex_lock(&self->file_write_mutex);
            if(self->first_pts == -1)
                self->first_pts = packet_dts_timestamp;

            /* The writer thread must see the raw encoder timestamps so it can
               pick the recording's first keyframe. Replay packets keep the
               normalized timestamps they had before. */
            const int64_t fallback_pts = pts;
            const int64_t normalized_pts = packet_pts_timestamp - self->first_pts;
            const int64_t normalized_dts = packet_dts_timestamp - self->first_pts;
            platform_mutex_unlock(&self->file_write_mutex);
            av_packet->stream_index = stream_index;

            bool queued = false;
            if(self->write_thread_created && self->write_queue) {
                /* Never block the encoder thread on a slow disk/network. On
                   overflow the queue drops the oldest packet, which is
                   reported separately from CFR timeline gaps. */
                queued = gsr_packet_queue_push(self->write_queue, av_packet, codec_context, stream_index,
                                               av_packet->pts, av_packet->dts,
                                               normalized_pts, normalized_dts,
                                               fallback_pts, 0);
            }

            /* Flushing the encoder drains several packets at once, which all have to get their own timestamp.
               |frame_size| is 0 for video, which uses the timestamp of the packet instead */
            pts += codec_context->frame_size;

            av_packet->pts = normalized_pts;
            av_packet->dts = normalized_dts;

            if(self->replay_buffer) {
                platform_mutex_lock(&self->replay_mutex);
                const double time_now = clock_get_monotonic_seconds();
                if(!gsr_replay_buffer_append(self->replay_buffer, av_packet, time_now))
                    gsr_log(GSR_LOG_LEVEL_ERROR, "gsr_encoder_receive_packets: failed to add replay buffer data");
                platform_mutex_unlock(&self->replay_mutex);
            }

            if(!queued) {
                /* Either the writer thread failed to start or the queue
                   rejected the packet: write synchronously as a safety net. */
                if(!self->write_thread_created)
                    gsr_encoder_write_packet_to_destinations(self, codec_context, av_packet, stream_index, fallback_pts);
            }

            av_packet_free(&av_packet);
        } else if (res == AVERROR(EAGAIN)) { // we have no packet
                                             // fprintf(stderr, "No packet!\n");
            av_packet_free(&av_packet);
            break;
        } else if (res == AVERROR_EOF) { // this is the end of the stream
            av_packet_free(&av_packet);
            break;
        } else {
            av_packet_free(&av_packet);
            gsr_log(GSR_LOG_LEVEL_ERROR, "gsr_encoder_receive_packets: unexpected error: %d", res);
            break;
        }
    }
}

void gsr_encoder_flush(gsr_encoder *self) {
    if(!self || !self->write_queue || !self->write_thread_created)
        return;

    /* Wait for both the queue and the in-flight write to drain. Two empty
       checks protect against the tiny window between pop and setting the
       in-flight flag. */
    int empty_checks = 0;
    const int max_iterations = 5000;
    for(int i = 0; i < max_iterations; ++i) {
        if(gsr_packet_queue_depth(self->write_queue) == 0 &&
           atomic_load_explicit(&self->writer_in_flight, memory_order_relaxed) == 0) {
            if(++empty_checks >= 2)
                return;
        } else {
            empty_checks = 0;
        }
        platform_sleep_seconds(0.001);
    }
    gsr_log(GSR_LOG_LEVEL_WARNING, "gsr_encoder_flush: timed out waiting for the muxer writer");
}

size_t gsr_encoder_get_queue_depth(gsr_encoder *self) {
    return self && self->write_queue ? gsr_packet_queue_depth(self->write_queue) : 0;
}

uint64_t gsr_encoder_get_dropped_packets(gsr_encoder *self) {
    if(!self)
        return 0;
    const uint64_t queue_dropped = self->write_queue ? gsr_packet_queue_dropped(self->write_queue) : 0;
    return queue_dropped + atomic_load_explicit(&self->writer_dropped, memory_order_relaxed);
}

uint64_t gsr_encoder_get_mux_time_ns(gsr_encoder *self) {
    return self ? atomic_load_explicit(&self->mux_ns, memory_order_relaxed) : 0;
}

size_t gsr_encoder_add_recording_destination(gsr_encoder *self, AVCodecContext *codec_context, AVFormatContext *format_context, AVStream *stream, int64_t first_pts) {
    platform_mutex_lock(&self->file_write_mutex);
    if(self->num_recording_destinations >= GSR_MAX_RECORDING_DESTINATIONS) {
        platform_mutex_unlock(&self->file_write_mutex);
        gsr_log(GSR_LOG_LEVEL_ERROR, "gsr_encoder_add_recording_destination: failed to add destination, reached the max amount of recording destinations (%d)", GSR_MAX_RECORDING_DESTINATIONS);
        return (size_t)-1;
    }

    for(size_t i = 0; i < self->num_recording_destinations; ++i) {
        if(self->recording_destinations[i].stream == stream) {
            platform_mutex_unlock(&self->file_write_mutex);
            gsr_log(GSR_LOG_LEVEL_ERROR, "gsr_encoder_add_recording_destination: failed to add destination, the stream %p already exists as an output", (void*)stream);
            return (size_t)-1;
        }
    }

    gsr_encoder_recording_destination *recording_destination = &self->recording_destinations[self->num_recording_destinations];
    recording_destination->id = self->recording_destination_id_counter;
    recording_destination->codec_context = codec_context;
    recording_destination->format_context = format_context;
    recording_destination->stream = stream;
    recording_destination->first_pts = first_pts;
    recording_destination->has_received_keyframe = false;
    recording_destination->first_frame_ts_filepath = NULL;
    recording_destination->first_frame_ts_written = false;
    platform_mutex_init(&recording_destination->write_mutex);
    recording_destination->write_mutex_created = true;

    ++self->recording_destination_id_counter;
    ++self->num_recording_destinations;
    platform_mutex_unlock(&self->file_write_mutex);

    return recording_destination->id;
}

bool gsr_encoder_remove_recording_destination(gsr_encoder *self, size_t id) {
    bool found = false;
    /* The destination's format context is closed by the caller right after
       this returns, so make sure no queued packet still references it. */
    gsr_encoder_flush(self);
    platform_mutex_lock(&self->file_write_mutex);
    for(size_t i = 0; i < self->num_recording_destinations; ++i) {
        if(self->recording_destinations[i].id == id) {
            free(self->recording_destinations[i].first_frame_ts_filepath);
            self->recording_destinations[i].first_frame_ts_filepath = NULL;
            self->recording_destinations[i].first_frame_ts_written = false;
            if(self->recording_destinations[i].write_mutex_created) {
                self->recording_destinations[i].write_mutex_created = false;
                platform_mutex_destroy(&self->recording_destinations[i].write_mutex);
            }
            self->recording_destinations[i] = self->recording_destinations[self->num_recording_destinations - 1];
            --self->num_recording_destinations;
            found = true;
            break;
        }
    }
    platform_mutex_unlock(&self->file_write_mutex);
    return found;
}

bool gsr_encoder_set_recording_destination_first_frame_ts_filepath(gsr_encoder *self, size_t id, const char *filepath) {
    if(!filepath)
        return false;

    bool found = false;
    platform_mutex_lock(&self->file_write_mutex);
    for(size_t i = 0; i < self->num_recording_destinations; ++i) {
        if(self->recording_destinations[i].id == id) {
            char *filepath_copy = strdup(filepath);
            if(!filepath_copy)
                break;

            free(self->recording_destinations[i].first_frame_ts_filepath);
            self->recording_destinations[i].first_frame_ts_filepath = filepath_copy;
            self->recording_destinations[i].first_frame_ts_written = false;
            found = true;
            break;
        }
    }
    platform_mutex_unlock(&self->file_write_mutex);
    return found;
}
