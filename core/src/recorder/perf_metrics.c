#include "../../include/recorder/perf_metrics.h"

#include <string.h>

static uint64_t load_u64(const atomic_uint_fast64_t *value) {
    return (uint64_t)atomic_load_explicit(value, memory_order_relaxed);
}

void gsr_perf_metrics_init(gsr_perf_metrics *metrics, double now) {
    if (!metrics)
        return;
    memset(metrics, 0, sizeof(*metrics));
    atomic_init(&metrics->captured_frames, 0);
    atomic_init(&metrics->encoded_frames, 0);
    atomic_init(&metrics->duplicate_frames, 0);
    atomic_init(&metrics->dropped_frames, 0);
    atomic_init(&metrics->capture_ns, 0);
    atomic_init(&metrics->scaler_ns, 0);
    atomic_init(&metrics->encode_ns, 0);
    atomic_init(&metrics->mux_ns, 0);
    atomic_init(&metrics->max_queue_depth, 0);
    atomic_init(&metrics->current_queue_depth, 0);
    atomic_init(&metrics->timeline_skips, 0);
    atomic_init(&metrics->max_catchup, 0);
    atomic_init(&metrics->encoder_queue_depth, 0);
    atomic_init(&metrics->encoder_dropped, 0);
    metrics->window_start = now;
}

void gsr_perf_metrics_add_capture(gsr_perf_metrics *metrics, uint64_t ns) {
    if (!metrics) return;
    atomic_fetch_add_explicit(&metrics->captured_frames, 1, memory_order_relaxed);
    atomic_fetch_add_explicit(&metrics->capture_ns, ns, memory_order_relaxed);
}

void gsr_perf_metrics_add_scaler(gsr_perf_metrics *metrics, uint64_t ns) {
    if (!metrics) return;
    atomic_fetch_add_explicit(&metrics->scaler_ns, ns, memory_order_relaxed);
}

void gsr_perf_metrics_add_encode(gsr_perf_metrics *metrics, uint64_t ns) {
    if (!metrics) return;
    atomic_fetch_add_explicit(&metrics->encoded_frames, 1, memory_order_relaxed);
    atomic_fetch_add_explicit(&metrics->encode_ns, ns, memory_order_relaxed);
}

void gsr_perf_metrics_add_mux(gsr_perf_metrics *metrics, uint64_t ns) {
    if (!metrics) return;
    atomic_fetch_add_explicit(&metrics->mux_ns, ns, memory_order_relaxed);
}

void gsr_perf_metrics_add_duplicate_frames(gsr_perf_metrics *metrics, uint64_t count) {
    if (!metrics || count == 0) return;
    atomic_fetch_add_explicit(&metrics->duplicate_frames, count, memory_order_relaxed);
}

void gsr_perf_metrics_add_dropped_packets(gsr_perf_metrics *metrics, uint64_t count) {
    if (!metrics || count == 0) return;
    atomic_fetch_add_explicit(&metrics->dropped_frames, count, memory_order_relaxed);
}

void gsr_perf_metrics_set_queue_depth(gsr_perf_metrics *metrics, uint64_t depth) {
    if (!metrics) return;
    atomic_store_explicit(&metrics->current_queue_depth, depth, memory_order_relaxed);
    uint64_t previous = load_u64(&metrics->max_queue_depth);
    while (depth > previous &&
           !atomic_compare_exchange_weak_explicit(&metrics->max_queue_depth, &previous, depth,
                                                  memory_order_relaxed, memory_order_relaxed)) {
    }
}

void gsr_perf_metrics_add_timeline_skips(gsr_perf_metrics *metrics, uint64_t count) {
    if (!metrics || count == 0) return;
    atomic_fetch_add_explicit(&metrics->timeline_skips, count, memory_order_relaxed);
}

void gsr_perf_metrics_set_max_catchup(gsr_perf_metrics *metrics, uint64_t frames) {
    if (!metrics) return;
    uint64_t previous = load_u64(&metrics->max_catchup);
    while (frames > previous &&
           !atomic_compare_exchange_weak_explicit(&metrics->max_catchup, &previous, frames,
                                                  memory_order_relaxed, memory_order_relaxed)) {
    }
}

void gsr_perf_metrics_set_encoder_queue_depth(gsr_perf_metrics *metrics, uint64_t depth) {
    if (!metrics) return;
    atomic_store_explicit(&metrics->encoder_queue_depth, depth, memory_order_relaxed);
}

void gsr_perf_metrics_add_encoder_dropped(gsr_perf_metrics *metrics, uint64_t count) {
    if (!metrics || count == 0) return;
    atomic_fetch_add_explicit(&metrics->encoder_dropped, count, memory_order_relaxed);
}

bool gsr_perf_metrics_collect(gsr_perf_metrics *metrics, double now, double interval,
                              gsr_perf_metrics_report *report) {
    if (!metrics || !report)
        return false;
    if (interval <= 0.0)
        interval = 1.0;

    const double elapsed = now - metrics->window_start;
    if (elapsed < interval)
        return false;

    const uint64_t captured = load_u64(&metrics->captured_frames);
    const uint64_t encoded = load_u64(&metrics->encoded_frames);
    const uint64_t duplicates = load_u64(&metrics->duplicate_frames);
    const uint64_t dropped = load_u64(&metrics->dropped_frames);
    const uint64_t capture_ns = load_u64(&metrics->capture_ns);
    const uint64_t scaler_ns = load_u64(&metrics->scaler_ns);
    const uint64_t encode_ns = load_u64(&metrics->encode_ns);
    const uint64_t mux_ns = load_u64(&metrics->mux_ns);
    const uint64_t max_queue = load_u64(&metrics->max_queue_depth);
    const uint64_t timeline_skips = load_u64(&metrics->timeline_skips);
    const uint64_t max_catchup = load_u64(&metrics->max_catchup);
    const uint64_t encoder_queue = load_u64(&metrics->encoder_queue_depth);
    const uint64_t encoder_dropped = load_u64(&metrics->encoder_dropped);

    memset(report, 0, sizeof(*report));
    report->seconds = elapsed;
    report->capture_fps = (double)(captured - metrics->window_captured) / elapsed;
    report->encode_fps = (double)(encoded - metrics->window_encoded) / elapsed;
    report->duplicate_fps = (double)(duplicates - metrics->window_duplicates) / elapsed;
    report->drop_fps = (double)(dropped - metrics->window_dropped) / elapsed;
    const double captured_in_window = (double)(captured - metrics->window_captured);
    if (captured_in_window > 0.0) {
        report->capture_ms = (double)(capture_ns - metrics->window_capture_ns) / 1000000.0 / captured_in_window;
        report->scaler_ms = (double)(scaler_ns - metrics->window_scaler_ns) / 1000000.0 / captured_in_window;
    }
    const double encoded_in_window = (double)(encoded - metrics->window_encoded);
    if (encoded_in_window > 0.0) {
        report->encode_ms = (double)(encode_ns - metrics->window_encode_ns) / 1000000.0 / encoded_in_window;
        report->mux_ms = (double)(mux_ns - metrics->window_mux_ns) / 1000000.0 / encoded_in_window;
    }
    report->max_queue_depth = max_queue;
    report->total_dropped = dropped;
    report->timeline_skips = timeline_skips - metrics->window_timeline_skips;
    report->max_catchup = max_catchup;
    report->encoder_queue_depth = encoder_queue;
    report->encoder_queue_dropped = encoder_dropped - metrics->window_encoder_dropped;

    metrics->window_start = now;
    metrics->window_captured = captured;
    metrics->window_encoded = encoded;
    metrics->window_duplicates = duplicates;
    metrics->window_dropped = dropped;
    metrics->window_capture_ns = capture_ns;
    metrics->window_scaler_ns = scaler_ns;
    metrics->window_encode_ns = encode_ns;
    metrics->window_mux_ns = mux_ns;
    metrics->window_timeline_skips = timeline_skips;
    metrics->window_encoder_dropped = encoder_dropped;
    atomic_store_explicit(&metrics->max_queue_depth, 0, memory_order_relaxed);
    atomic_store_explicit(&metrics->max_catchup, 0, memory_order_relaxed);
    return true;
}
