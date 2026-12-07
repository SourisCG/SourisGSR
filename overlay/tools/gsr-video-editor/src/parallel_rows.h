#ifndef GSR_PARALLEL_ROWS_H
#define GSR_PARALLEL_ROWS_H

#include <stdbool.h>
#include <stdint.h>

#ifdef _WIN32
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <pthread.h>
#endif

#define PARALLEL_ROWS_MAX_THREADS 16

typedef void (*parallel_rows_function)(void *userdata, int first_row, int end_row);

typedef struct parallel_rows parallel_rows;

typedef struct {
    parallel_rows *pool;
    int index;
} parallel_rows_worker;

typedef struct {
    parallel_rows_function function;
    void *userdata;
    int num_rows;
    int num_parts;
    uint64_t generation;
    int num_unfinished;
} parallel_rows_job;

#ifdef _WIN32

struct parallel_rows {
    CRITICAL_SECTION mutex;
    CONDITION_VARIABLE job_available;
    CONDITION_VARIABLE job_finished;
    HANDLE threads[PARALLEL_ROWS_MAX_THREADS];
    parallel_rows_worker workers[PARALLEL_ROWS_MAX_THREADS];
    int num_threads;
    bool stop;
    parallel_rows_job job;
};

#else

struct parallel_rows {
    pthread_mutex_t mutex;
    pthread_cond_t job_available;
    pthread_cond_t job_finished;
    pthread_t threads[PARALLEL_ROWS_MAX_THREADS];
    parallel_rows_worker workers[PARALLEL_ROWS_MAX_THREADS];
    int num_threads;
    bool stop;
    parallel_rows_job job;
};

#endif

void parallel_rows_init(parallel_rows *self);
void parallel_rows_deinit(parallel_rows *self);
void parallel_rows_run(parallel_rows *self, int num_rows, parallel_rows_function function, void *userdata);

#endif
