/* Headless tests for the lock-free recording metrics. */
#include "../include/recorder/perf_metrics.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>

static bool near(double a, double b, double eps) {
    return fabs(a - b) <= eps;
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    printf("=== SOURIS PERF METRICS TESTS ===\n");

    gsr_perf_metrics metrics;
    gsr_perf_metrics_init(&metrics, 0.0);

    gsr_perf_metrics_report report;
    assert(!gsr_perf_metrics_collect(&metrics, 0.5, 1.0, &report));

    for (int frame = 0; frame < 60; ++frame) {
        gsr_perf_metrics_add_capture(&metrics, 2000000); /* 2 ms */
        gsr_perf_metrics_add_scaler(&metrics, 1000000); /* 1 ms */
        gsr_perf_metrics_add_encode(&metrics, 3000000); /* 3 ms */
        gsr_perf_metrics_add_mux(&metrics, 500000);     /* 0.5 ms */
    }
    gsr_perf_metrics_add_duplicate_frames(&metrics, 2);
    gsr_perf_metrics_add_dropped_packets(&metrics, 1);
    gsr_perf_metrics_set_queue_depth(&metrics, 3);
    gsr_perf_metrics_set_queue_depth(&metrics, 7);
    gsr_perf_metrics_set_queue_depth(&metrics, 2);

    assert(gsr_perf_metrics_collect(&metrics, 1.0, 1.0, &report));
    assert(near(report.seconds, 1.0, 1e-9));
    assert(near(report.capture_fps, 60.0, 1e-6));
    assert(near(report.encode_fps, 60.0, 1e-6));
    assert(near(report.duplicate_fps, 2.0, 1e-6));
    assert(near(report.drop_fps, 1.0, 1e-6));
    assert(near(report.capture_ms, 2.0, 1e-6));
    assert(near(report.scaler_ms, 1.0, 1e-6));
    assert(near(report.encode_ms, 3.0, 1e-6));
    assert(near(report.mux_ms, 0.5, 1e-6));
    assert(report.max_queue_depth == 7);
    assert(report.total_dropped == 1);

    /* The next window is empty and must not repeat the previous rates. */
    assert(!gsr_perf_metrics_collect(&metrics, 1.5, 1.0, &report));
    gsr_perf_metrics_add_capture(&metrics, 1000000);
    assert(gsr_perf_metrics_collect(&metrics, 2.0, 1.0, &report));
    assert(near(report.capture_fps, 1.0, 1e-6)); /* 1 frame / 1 s window */
    assert(near(report.capture_ms, 1.0, 1e-6));

    printf("counters, per-second rates, queue high-water mark: OK\n");
    printf("=== ALL PERF METRICS TESTS PASSED ===\n");
    return 0;
}
