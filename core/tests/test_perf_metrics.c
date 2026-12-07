/* Headless tests for the lock-free recording metrics.
   CHECK evaluates its expression in release builds too (assert is compiled
   out with MSVC release, which would silently skip gsr_perf_metrics_collect). */
#include "../include/recorder/perf_metrics.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

static void check_failed(const char *expression, const char *file, int line) {
    fprintf(stderr, "CHECK failed: %s (%s:%d)\n", expression, file, line);
    abort();
}

#define CHECK(...) do { if (!(__VA_ARGS__)) check_failed(#__VA_ARGS__, __FILE__, __LINE__); } while (0)

static bool near(double a, double b, double eps) {
    return fabs(a - b) <= eps;
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    printf("=== SOURIS PERF METRICS TESTS ===\n");

    gsr_perf_metrics metrics;
    gsr_perf_metrics_init(&metrics, 0.0);

    gsr_perf_metrics_report report;
    CHECK(!gsr_perf_metrics_collect(&metrics, 0.5, 1.0, &report));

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
    gsr_perf_metrics_set_max_catchup(&metrics, 4);
    gsr_perf_metrics_set_max_catchup(&metrics, 9);
    gsr_perf_metrics_set_encoder_queue_depth(&metrics, 3);
    gsr_perf_metrics_add_encoder_dropped(&metrics, 2);

    CHECK(gsr_perf_metrics_collect(&metrics, 1.0, 1.0, &report));
    CHECK(near(report.seconds, 1.0, 1e-9));
    CHECK(near(report.capture_fps, 60.0, 1e-6));
    CHECK(near(report.encode_fps, 60.0, 1e-6));
    CHECK(near(report.duplicate_fps, 2.0, 1e-6));
    CHECK(near(report.drop_fps, 1.0, 1e-6));
    CHECK(near(report.capture_ms, 2.0, 1e-6));
    CHECK(near(report.scaler_ms, 1.0, 1e-6));
    CHECK(near(report.encode_ms, 3.0, 1e-6));
    CHECK(near(report.mux_ms, 0.5, 1e-6));
    CHECK(report.max_queue_depth == 7);
    CHECK(report.total_dropped == 1);
    CHECK(report.timeline_skips == 0);
    CHECK(report.max_catchup == 9);
    CHECK(report.encoder_queue_depth == 3);
    CHECK(report.encoder_queue_dropped == 2);

    /* The next window is empty and must not repeat the previous rates. */
    CHECK(!gsr_perf_metrics_collect(&metrics, 1.5, 1.0, &report));
    gsr_perf_metrics_add_capture(&metrics, 1000000);
    CHECK(gsr_perf_metrics_collect(&metrics, 2.0, 1.0, &report));
    CHECK(near(report.capture_fps, 1.0, 1e-6)); /* 1 frame / 1 s window */
    CHECK(near(report.capture_ms, 1.0, 1e-6));
    /* Per-window high-water marks reset; cumulative drops do not. */
    CHECK(report.max_catchup == 0);
    CHECK(report.encoder_queue_dropped == 0);
    CHECK(report.total_dropped == 1);

    printf("counters, per-second rates, queue high-water mark: OK\n");
    printf("=== ALL PERF METRICS TESTS PASSED ===\n");
    return 0;
}
