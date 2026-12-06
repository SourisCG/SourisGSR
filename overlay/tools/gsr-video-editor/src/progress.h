#ifndef GSR_PROGRESS_H
#define GSR_PROGRESS_H

#include <stdbool.h>
#include <stdint.h>

#define PROGRESS_MAX 100

typedef struct {
    int start;
    int end;
} progress_range;

typedef struct {
    int progress;
    int64_t output_size;
    double time_seconds;
} progress_report;

typedef struct {
    bool enabled;
    int64_t total_us;
    progress_range range;
    progress_report last_report;
} progress_reporter;

void progress_reporter_init(progress_reporter *self, bool enabled, int64_t total_us, progress_range range);
void progress_reporter_update(progress_reporter *self, int64_t done_us, int64_t output_size);

#endif
