/* SourisGSR — lock-free performance counters for the recording pipeline.
   Copyright (C) 2026 SourisGSR Contributors
   License: GPL-3.0-only

   Counters are updated from the capture, scaler, encoder and writer threads.
   gsr_perf_metrics_collect() is only called from the recorder thread and
   derives the once-per-second verbose log line without taking a lock on the
   hot path. */

#ifndef GSR_PERF_METRICS_H
#define GSR_PERF_METRICS_H

#include <stdbool.h>
#include <stdint.h>
#include <stdatomic.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    /* captured: capture ticks that produced new damaged pixels.
       encoded:  avcodec_send_frame calls, i.e. actual emitted video frames
                 (new frames plus CFR duplicates), not capture-queue entries.
       duplicate: encoded frames that repeat previously emitted content. For
                 CFR this includes both catch-up slots and ticks where damage
                 was false, so captured + duplicate == encoded (modulo queue
                 gap fills, which are also duplicates). */
    atomic_uint_fast64_t captured_frames;
    atomic_uint_fast64_t encoded_frames;
    atomic_uint_fast64_t duplicate_frames;
    atomic_uint_fast64_t dropped_frames;
    atomic_uint_fast64_t capture_ns;
    atomic_uint_fast64_t scaler_ns;
    atomic_uint_fast64_t encode_ns;
    atomic_uint_fast64_t mux_ns;
    atomic_uint_fast64_t max_queue_depth;
    atomic_uint_fast64_t current_queue_depth;
    /* CFR timeline health. |timeline_skips| must stay 0: every missed PTS slot
       is encoded as a duplicate instead of being skipped. */
    atomic_uint_fast64_t timeline_skips;
    atomic_uint_fast64_t max_catchup;
    atomic_uint_fast64_t encoder_queue_depth;
    atomic_uint_fast64_t encoder_dropped;

    /* Recorder-thread only. */
    double window_start;
    uint64_t window_captured;
    uint64_t window_encoded;
    uint64_t window_duplicates;
    uint64_t window_dropped;
    uint64_t window_capture_ns;
    uint64_t window_scaler_ns;
    uint64_t window_encode_ns;
    uint64_t window_mux_ns;
    uint64_t window_max_queue_depth;
    uint64_t window_timeline_skips;
    uint64_t window_encoder_dropped;
} gsr_perf_metrics;

typedef struct {
    double seconds;
    double capture_fps;
    double encode_fps;
    double duplicate_fps;
    double drop_fps;
    double capture_ms;
    double scaler_ms;
    double encode_ms;
    double mux_ms;
    uint64_t max_queue_depth;
    uint64_t total_dropped;
    /* CFR timeline: skips must be 0. Writer drops are separate from PTS
       gaps, and encoder queue depth is the capture->NVENC ring. */
    uint64_t timeline_skips;
    uint64_t max_catchup;
    uint64_t encoder_queue_depth;
    uint64_t encoder_queue_dropped;
} gsr_perf_metrics_report;

void gsr_perf_metrics_init(gsr_perf_metrics *metrics, double now);

void gsr_perf_metrics_add_capture(gsr_perf_metrics *metrics, uint64_t ns);
void gsr_perf_metrics_add_scaler(gsr_perf_metrics *metrics, uint64_t ns);
void gsr_perf_metrics_add_encode(gsr_perf_metrics *metrics, uint64_t ns);
void gsr_perf_metrics_add_mux(gsr_perf_metrics *metrics, uint64_t ns);
void gsr_perf_metrics_add_duplicate_frames(gsr_perf_metrics *metrics, uint64_t count);
void gsr_perf_metrics_add_dropped_packets(gsr_perf_metrics *metrics, uint64_t count);
void gsr_perf_metrics_set_queue_depth(gsr_perf_metrics *metrics, uint64_t depth);
void gsr_perf_metrics_add_timeline_skips(gsr_perf_metrics *metrics, uint64_t count);
void gsr_perf_metrics_set_max_catchup(gsr_perf_metrics *metrics, uint64_t frames);
void gsr_perf_metrics_set_encoder_queue_depth(gsr_perf_metrics *metrics, uint64_t depth);
void gsr_perf_metrics_add_encoder_dropped(gsr_perf_metrics *metrics, uint64_t count);

/* Fills |report| and resets the per-second window when at least |interval|
   seconds have elapsed. Returns true when a report is ready to log. */
bool gsr_perf_metrics_collect(gsr_perf_metrics *metrics, double now, double interval,
                              gsr_perf_metrics_report *report);

#ifdef __cplusplus
}
#endif

#endif /* GSR_PERF_METRICS_H */
