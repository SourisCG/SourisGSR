#include "parallel_rows.h"

static void run_part(const parallel_rows_job *job, int part_index) {
    const int first_row = job->num_rows * part_index / job->num_parts;
    const int end_row = job->num_rows * (part_index + 1) / job->num_parts;
    if (first_row < end_row)
        job->function(job->userdata, first_row, end_row);
}

#ifdef _WIN32

static DWORD WINAPI worker_main(LPVOID data) {
    parallel_rows_worker *worker = data;
    parallel_rows *self = worker->pool;
    uint64_t finished_generation = 0;

    EnterCriticalSection(&self->mutex);
    for (;;) {
        while (!self->stop && self->job.generation == finished_generation)
            SleepConditionVariableCS(&self->job_available, &self->mutex, INFINITE);
        if (self->stop)
            break;

        const parallel_rows_job job = self->job;
        finished_generation = job.generation;
        LeaveCriticalSection(&self->mutex);

        run_part(&job, worker->index + 1);

        EnterCriticalSection(&self->mutex);
        if (--self->job.num_unfinished == 0)
            WakeConditionVariable(&self->job_finished);
    }
    LeaveCriticalSection(&self->mutex);
    return 0;
}

void parallel_rows_init(parallel_rows *self) {
    *self = (parallel_rows){0};
    InitializeCriticalSection(&self->mutex);
    InitializeConditionVariable(&self->job_available);
    InitializeConditionVariable(&self->job_finished);

    SYSTEM_INFO system_info;
    GetSystemInfo(&system_info);
    const long num_processors = (long)system_info.dwNumberOfProcessors;
    const int num_wanted_threads = num_processors > PARALLEL_ROWS_MAX_THREADS
        ? PARALLEL_ROWS_MAX_THREADS - 1
        : (int)num_processors - 1;

    for (int i = 0; i < num_wanted_threads && i < PARALLEL_ROWS_MAX_THREADS; ++i) {
        self->workers[i] = (parallel_rows_worker){ self, i };
        self->threads[i] = CreateThread(NULL, 0, worker_main, &self->workers[i], 0, NULL);
        if (!self->threads[i])
            break;
        ++self->num_threads;
    }
}

void parallel_rows_deinit(parallel_rows *self) {
    EnterCriticalSection(&self->mutex);
    self->stop = true;
    WakeAllConditionVariable(&self->job_available);
    LeaveCriticalSection(&self->mutex);

    for (int i = 0; i < self->num_threads; ++i) {
        WaitForSingleObject(self->threads[i], INFINITE);
        CloseHandle(self->threads[i]);
        self->threads[i] = NULL;
    }

    DeleteCriticalSection(&self->mutex);
}

void parallel_rows_run(parallel_rows *self, int num_rows, parallel_rows_function function, void *userdata) {
    EnterCriticalSection(&self->mutex);
    self->job.function = function;
    self->job.userdata = userdata;
    self->job.num_rows = num_rows;
    self->job.num_parts = self->num_threads + 1;
    self->job.num_unfinished = self->num_threads;
    ++self->job.generation;
    const parallel_rows_job job = self->job;
    WakeAllConditionVariable(&self->job_available);
    LeaveCriticalSection(&self->mutex);

    run_part(&job, 0);

    EnterCriticalSection(&self->mutex);
    while (self->job.num_unfinished > 0)
        SleepConditionVariableCS(&self->job_finished, &self->mutex, INFINITE);
    LeaveCriticalSection(&self->mutex);
}

#else

#include <unistd.h>

static void *worker_main(void *data) {
    parallel_rows_worker *worker = data;
    parallel_rows *self = worker->pool;
    uint64_t finished_generation = 0;

    pthread_mutex_lock(&self->mutex);
    for (;;) {
        while (!self->stop && self->job.generation == finished_generation)
            pthread_cond_wait(&self->job_available, &self->mutex);
        if (self->stop)
            break;

        const parallel_rows_job job = self->job;
        finished_generation = job.generation;
        pthread_mutex_unlock(&self->mutex);

        run_part(&job, worker->index + 1);

        pthread_mutex_lock(&self->mutex);
        if (--self->job.num_unfinished == 0)
            pthread_cond_signal(&self->job_finished);
    }
    pthread_mutex_unlock(&self->mutex);
    return NULL;
}

void parallel_rows_init(parallel_rows *self) {
    *self = (parallel_rows){0};
    pthread_mutex_init(&self->mutex, NULL);
    pthread_cond_init(&self->job_available, NULL);
    pthread_cond_init(&self->job_finished, NULL);

    const long num_processors = sysconf(_SC_NPROCESSORS_ONLN);
    const int num_wanted_threads = num_processors > PARALLEL_ROWS_MAX_THREADS ? PARALLEL_ROWS_MAX_THREADS - 1 : (int)num_processors - 1;
    for (int i = 0; i < num_wanted_threads; ++i) {
        self->workers[i] = (parallel_rows_worker){ self, i };
        if (pthread_create(&self->threads[i], NULL, worker_main, &self->workers[i]) != 0)
            break;
        ++self->num_threads;
    }
}

void parallel_rows_deinit(parallel_rows *self) {
    pthread_mutex_lock(&self->mutex);
    self->stop = true;
    pthread_cond_broadcast(&self->job_available);
    pthread_mutex_unlock(&self->mutex);

    for (int i = 0; i < self->num_threads; ++i) {
        pthread_join(self->threads[i], NULL);
    }

    pthread_cond_destroy(&self->job_finished);
    pthread_cond_destroy(&self->job_available);
    pthread_mutex_destroy(&self->mutex);
}

void parallel_rows_run(parallel_rows *self, int num_rows, parallel_rows_function function, void *userdata) {
    pthread_mutex_lock(&self->mutex);
    self->job.function = function;
    self->job.userdata = userdata;
    self->job.num_rows = num_rows;
    self->job.num_parts = self->num_threads + 1;
    self->job.num_unfinished = self->num_threads;
    ++self->job.generation;
    const parallel_rows_job job = self->job;
    pthread_cond_broadcast(&self->job_available);
    pthread_mutex_unlock(&self->mutex);

    run_part(&job, 0);

    pthread_mutex_lock(&self->mutex);
    while (self->job.num_unfinished > 0)
        pthread_cond_wait(&self->job_finished, &self->mutex);
    pthread_mutex_unlock(&self->mutex);
}

#endif
