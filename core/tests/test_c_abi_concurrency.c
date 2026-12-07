/* C ABI lifecycle/concurrency regression test.
   Uses real start/stop when the machine can bring up capture; otherwise the
   engine-dependent part is skipped. Registry/argument checks always run. */
#define _CRT_SECURE_NO_WARNINGS
#include "../../include/souris_gsr.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <stdatomic.h>
#include <stdint.h>

#ifdef _WIN32
#include <windows.h>
#include <process.h>
typedef HANDLE test_thread_t;
#define test_sleep_ms(ms) Sleep(ms)
static unsigned __stdcall thread_entry(void *arg) {
    void (*fn)(void) = (void (*)(void))arg;
    fn();
    return 0;
}
static int test_thread_create(test_thread_t *t, void (*fn)(void)) {
    *t = (HANDLE)_beginthreadex(NULL, 0, thread_entry, (void*)fn, 0, NULL);
    return *t ? 0 : -1;
}
static void test_thread_join(test_thread_t t) { WaitForSingleObject(t, INFINITE); CloseHandle(t); }
#else
#include <pthread.h>
#include <unistd.h>
typedef pthread_t test_thread_t;
#define test_sleep_ms(ms) usleep((ms) * 1000)
static void* thread_entry(void *arg) {
    void (*fn)(void) = (void (*)(void))arg;
    fn();
    return NULL;
}
static int test_thread_create(test_thread_t *t, void (*fn)(void)) {
    return pthread_create(t, NULL, thread_entry, (void*)fn);
}
static void test_thread_join(test_thread_t t) { pthread_join(t, NULL); }
#endif

static atomic_int g_events;
static atomic_int g_stop_ok;
static atomic_int g_stop_not_running;
static atomic_int g_callback_reentrancy_errors;
static atomic_uintptr_t g_rec;
static atomic_int g_reentrancy_checked;

#define CONTROL_THREADS 2
#define STOP_THREADS 8

static void on_event(const sgsr_event *ev, void *userdata) {
    (void)userdata;
    atomic_fetch_add(&g_events, 1);
    sgsr_recorder *r = (sgsr_recorder*)atomic_load(&g_rec);
    if(r && !atomic_load(&g_reentrancy_checked)) {
        /* Lifecycle calls from a callback must be rejected, not deadlock. */
        sgsr_error e = sgsr_pause(r);
        if(e != SGSR_ERR_INVALID_ARG)
            atomic_fetch_add(&g_callback_reentrancy_errors, 1);
        atomic_store(&g_reentrancy_checked, 1);
    }
    (void)ev;
}

static void do_stop(void) {
    sgsr_error e = sgsr_stop((sgsr_recorder*)atomic_load(&g_rec));
    if(e == SGSR_OK)
        atomic_fetch_add(&g_stop_ok, 1);
    else
        atomic_fetch_add(&g_stop_not_running, 1);
}

static void do_control_from_thread(void) {
    sgsr_recorder *r = (sgsr_recorder*)atomic_load(&g_rec);
    sgsr_audio_levels levels;
    (void)sgsr_get_audio_levels(r, &levels);
    (void)sgsr_set_volumes(r, 80, 90, 100);
    (void)sgsr_pause(r);
    (void)sgsr_resume(r);
    (void)sgsr_screenshot(r, "sgsr-abi-concurrency.png");
}

static void do_fake_handle(void) {
    /* A pointer that was never registered must never be dereferenced. */
    sgsr_recorder *fake = (sgsr_recorder*)(uintptr_t)0x1;
    if(sgsr_stop(fake) == SGSR_OK)
        abort();
    if(sgsr_pause(fake) == SGSR_OK)
        abort();
    sgsr_audio_levels levels;
    if(sgsr_get_audio_levels(fake, &levels) == SGSR_OK)
        abort();
}

int main(void) {
    printf("[test] c_abi_concurrency\n");

    if(sgsr_start(NULL, NULL) != SGSR_ERR_INVALID_ARG)
        return 1;

    sgsr_config cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.output_path = "abi-concurrency.mp4";
    cfg.fps = 0;
    cfg.video_source.kind = SGSR_SOURCE_MONITOR;
    strcpy(cfg.video_source.id, "screen");
    sgsr_recorder *r = NULL;
    if(sgsr_start(&cfg, &r) != SGSR_ERR_INVALID_ARG)
        return 2;
    if(sgsr_start_ex(&cfg, 8, &r) != SGSR_ERR_INVALID_ARG)
        return 3;

    cfg.fps = 30;
    cfg.mic_volume_percent = -1;
    if(sgsr_start_ex(&cfg, sizeof(cfg), &r) != SGSR_ERR_INVALID_ARG)
        return 4;
    cfg.mic_volume_percent = 100;
    cfg.audio_limiter = -2;
    if(sgsr_start_ex(&cfg, sizeof(cfg), &r) != SGSR_ERR_INVALID_ARG)
        return 5;

    /* Concurrent calls against unregistered handles are safe. */
    test_thread_t threads[STOP_THREADS];
    for(int i = 0; i < 8; ++i)
        test_thread_create(&threads[i], do_fake_handle);
    for(int i = 0; i < 8; ++i)
        test_thread_join(threads[i]);

    cfg.audio_limiter = -1; /* default: limiter on */
    cfg.replay_buffer_secs = 5;
    cfg.on_event = on_event;
    cfg.event_userdata = NULL;
    char outdir[512];
#ifdef _WIN32
    const char *tmp = getenv("TEMP");
    if(!tmp || !tmp[0]) tmp = ".";
    snprintf(outdir, sizeof(outdir), "%s\\sgsr-abi-concurrency", tmp);
#else
    const char *tmp = getenv("TMPDIR");
    if(!tmp || !tmp[0]) tmp = "/tmp";
    snprintf(outdir, sizeof(outdir), "%s/sgsr-abi-concurrency", tmp);
#endif
    cfg.output_path = outdir;
    cfg.video_source.width = 0;
    cfg.video_source.height = 0;

    sgsr_error start_err = sgsr_start_ex(&cfg, sizeof(cfg), &r);
    if(start_err != SGSR_OK) {
        printf("[skip] engine unavailable (%s), lifecycle race test skipped\n",
               sgsr_strerror(start_err));
        return 0;
    }
    atomic_store(&g_rec, (uintptr_t)r);
    test_sleep_ms(300); /* let the level callback exercise the reentrant guard */

    for(int i = 0; i < CONTROL_THREADS; ++i)
        test_thread_create(&threads[i], do_control_from_thread);
    for(int i = 0; i < CONTROL_THREADS; ++i)
        test_thread_join(threads[i]);

    for(int i = 0; i < STOP_THREADS; ++i)
        test_thread_create(&threads[i], do_stop);
    for(int i = 0; i < STOP_THREADS; ++i)
        test_thread_join(threads[i]);

    if(atomic_load(&g_stop_ok) != 1) {
        printf("expected exactly one successful stop, got %d\n", atomic_load(&g_stop_ok));
        return 6;
    }

    const int events_at_stop = atomic_load(&g_events);
    test_sleep_ms(200);
    if(atomic_load(&g_events) != events_at_stop) {
        printf("callback fired after stop returned\n");
        return 7;
    }
    if(atomic_load(&g_callback_reentrancy_errors) != 0) {
        printf("lifecycle call from callback was not rejected (%d)\n",
               atomic_load(&g_callback_reentrancy_errors));
        return 8;
    }

    /* stop is idempotent: the stale pointer must be rejected safely. */
    if(sgsr_stop(r) == SGSR_OK) {
        printf("second stop after successful stop returned OK\n");
        return 9;
    }

    printf("[ok] c_abi_concurrency (events=%d)\n", events_at_stop);
    return 0;
}
