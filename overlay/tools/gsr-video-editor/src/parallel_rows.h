#ifndef GSR_PARALLEL_ROWS_H
#define GSR_PARALLEL_ROWS_H

#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>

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

void parallel_rows_init(parallel_rows *self);
void parallel_rows_deinit(parallel_rows *self);
void parallel_rows_run(parallel_rows *self, int num_rows, parallel_rows_function function, void *userdata);

#endif
