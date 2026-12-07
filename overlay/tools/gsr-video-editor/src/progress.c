#include "progress.h"

#include <stdio.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <time.h>
#endif

#define OUTPUT_SIZE_REPORT_INTERVAL_SECONDS 1.0

void progress_reporter_init(progress_reporter *self, bool enabled, int64_t total_us, progress_range range) {
    self->enabled = enabled && total_us > 0;
    self->total_us = total_us;
    self->range = range;
    self->last_report = (progress_report){ .progress = -1, .output_size = -1 };
}

static int get_progress(const progress_reporter *self, int64_t done_us) {
    const progress_range range = self->range;
    const int progress = range.start + (int)(done_us * (range.end - range.start) / self->total_us);
    return progress < range.start ? range.start : (progress > range.end ? range.end : progress);
}

static double get_monotonic_seconds(void) {
#ifdef _WIN32
    static LARGE_INTEGER frequency;
    static bool initialized = false;
    if (!initialized) {
        QueryPerformanceFrequency(&frequency);
        initialized = true;
    }
    LARGE_INTEGER counter;
    QueryPerformanceCounter(&counter);
    return (double)counter.QuadPart / (double)frequency.QuadPart;
#else
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return now.tv_sec + now.tv_nsec * 1e-9;
#endif
}

void progress_reporter_update(progress_reporter *self, int64_t done_us, int64_t output_size) {
    if (!self->enabled)
        return;

    const progress_report *last_report = &self->last_report;
    const int progress = get_progress(self, done_us);
    const double now = get_monotonic_seconds();
    const bool reports_output_size = output_size != last_report->output_size && now - last_report->time_seconds >= OUTPUT_SIZE_REPORT_INTERVAL_SECONDS;
    if (progress <= last_report->progress && !reports_output_size)
        return;

    self->last_report = (progress_report){ .progress = progress, .output_size = output_size, .time_seconds = now };
    printf("%d %lld\n", progress, (long long)output_size);
    fflush(stdout);
}
