#define _CRT_SECURE_NO_WARNINGS
#include "../include/platform/platform.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
/* Tests rely on assert() (and its side effects): never compile out. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>

static void test_clock_monotonic(void) {
    printf("[test] clock_monotonic... ");
    double t1 = platform_clock_get_monotonic_seconds();
    assert(t1 > 0.0);
    platform_usleep(15000); /* 15 ms */
    double t2 = platform_clock_get_monotonic_seconds();
    assert(t2 > t1);
    assert((t2 - t1) >= 0.010); /* At least 10 ms passed */
    printf("OK (elapsed: %.4f s)\n", t2 - t1);
}

static void test_random_chars(void) {
    printf("[test] random_chars... ");
    char buf1[32];
    char buf2[32];
    memset(buf1, 0, sizeof(buf1));
    memset(buf2, 0, sizeof(buf2));

    assert(platform_get_random_characters_standard(buf1, 31));
    assert(platform_get_random_characters_standard(buf2, 31));
    buf1[31] = '\0';
    buf2[31] = '\0';

    assert(strlen(buf1) == 31);
    assert(strlen(buf2) == 31);
    /* Probability of two 31-char random strings being identical is effectively 0 */
    assert(strcmp(buf1, buf2) != 0);
    printf("OK ('%s')\n", buf1);
}

static void test_dirname_and_mkdir(void) {
    printf("[test] dirname_and_mkdir... ");
    char dir[512];
    assert(platform_dirname("foo/bar/baz.mp4", dir, sizeof(dir)));
    assert(strcmp(dir, "foo/bar") == 0);

    assert(platform_dirname("test.mp4", dir, sizeof(dir)));
    assert(strcmp(dir, ".") == 0);

#if defined(SOURIS_OS_WINDOWS)
    assert(platform_dirname("C:\\Videos\\Clip.mp4", dir, sizeof(dir)));
    assert(strcmp(dir, "C:\\Videos") == 0);
    const char *tmp_env = getenv("TEMP");
    if (!tmp_env || !tmp_env[0]) tmp_env = getenv("TMP");
    if (!tmp_env || !tmp_env[0]) tmp_env = "C:\\Windows\\Temp";
    char test_path_buf[512];
    snprintf(test_path_buf, sizeof(test_path_buf), "%s\\souris_test_dir\\nested\\test", tmp_env);
    const char *test_path = test_path_buf;
#else
    const char *test_path = "/tmp/souris_test_dir/nested/test";
#endif

    assert(platform_mkdir_recursive(test_path) == 0);

#if defined(SOURIS_OS_WINDOWS)
    /* Verify the \\?\ extended-path handling for paths >= MAX_PATH. */
    char long_path[1024];
    snprintf(long_path, sizeof(long_path), "%s\\souris_test_long", tmp_env);
    for (int i = 0; i < 12 && strlen(long_path) + 33 < sizeof(long_path); ++i) {
        strcat(long_path, "\\abcdefghijklmnopqrstuvwxyz012345");
    }
    assert(strlen(long_path) >= 300);
    assert(platform_mkdir_recursive(long_path) == 0);
    assert(platform_mkdir_recursive(long_path) == 0); /* idempotent */
    printf("OK (long path: %zu chars)\n", strlen(long_path));
#else
    printf("OK\n");
#endif
}

#define NUM_WORKERS 4
#define ITERATIONS 10000
static platform_mutex_t g_test_mutex;
static int g_shared_counter = 0;

static void* thread_worker(void *arg) {
    (void)arg;
    for (int i = 0; i < ITERATIONS; ++i) {
        platform_mutex_lock(&g_test_mutex);
        g_shared_counter++;
        platform_mutex_unlock(&g_test_mutex);
    }
    return NULL;
}

static void test_threads_and_mutex(void) {
    printf("[test] threads_and_mutex... ");
    platform_mutex_init(&g_test_mutex);
    g_shared_counter = 0;

    platform_thread_t threads[NUM_WORKERS];
    for (int i = 0; i < NUM_WORKERS; ++i) {
        assert(platform_thread_create(&threads[i], thread_worker, NULL));
    }
    for (int i = 0; i < NUM_WORKERS; ++i) {
        assert(platform_thread_join(threads[i], NULL));
    }
    platform_mutex_destroy(&g_test_mutex);

    assert(g_shared_counter == NUM_WORKERS * ITERATIONS);
    printf("OK (counter: %d)\n", g_shared_counter);
}

static void test_high_resolution_sleep(void) {
    printf("[test] high_resolution_sleep... ");
    double t1 = platform_clock_get_monotonic_seconds();
    platform_sleep_seconds(0.005); /* 5 ms */
    double t2 = platform_clock_get_monotonic_seconds();
    assert(t2 > t1);
    /* Never wake early, and do not overshoot by more than a scheduler tick. */
    assert((t2 - t1) >= 0.0045);
    assert((t2 - t1) < 0.060);
    printf("OK (elapsed: %.4f s)\n", t2 - t1);
}

static platform_mutex_t g_cond_mutex;
static platform_condvar_t g_cond;
static int g_cond_ready = 0;

static void* condvar_worker(void *arg) {
    (void)arg;
    platform_usleep(15000);
    platform_mutex_lock(&g_cond_mutex);
    g_cond_ready = 1;
    platform_condvar_signal(&g_cond);
    platform_mutex_unlock(&g_cond_mutex);
    return NULL;
}

static void test_condvar(void) {
    printf("[test] condvar... ");
    platform_mutex_init(&g_cond_mutex);
    platform_condvar_init(&g_cond);
    g_cond_ready = 0;

    platform_thread_t thread;
    assert(platform_thread_create(&thread, condvar_worker, NULL));

    platform_mutex_lock(&g_cond_mutex);
    while (!g_cond_ready) {
        /* Timed waits must also work; the loop handles spurious wakeups. */
        (void)platform_condvar_wait(&g_cond, &g_cond_mutex, 100);
    }
    platform_mutex_unlock(&g_cond_mutex);

    assert(platform_thread_join(thread, NULL));
    platform_condvar_destroy(&g_cond);
    platform_mutex_destroy(&g_cond_mutex);
    printf("OK\n");
}

static void test_mmcss(void) {
    printf("[test] mmcss... ");
    platform_mmcss_token token = 0;
    const bool registered = platform_thread_begin_mmcss("Audio", &token);
    /* MMCSS may be unavailable in CI/sandboxes. It must never crash and the
       token must round-trip cleanly either way. */
    if (registered) {
#if defined(SOURIS_OS_WINDOWS)
        assert(token != NULL);
#else
        assert(token == 0);
#endif
    } else {
        assert(token == 0);
    }
    platform_thread_end_mmcss(&token);
    assert(token == 0);
    printf("OK (%s)\n", registered ? "registered" : "unavailable, fallback priority");
}

static void test_process_priority_boost(void) {
    printf("[test] process_priority_boost... ");
    const bool boosted = platform_process_boost_capture_priority();
    assert(boosted);
#if defined(SOURIS_OS_WINDOWS)
    assert(GetPriorityClass(GetCurrentProcess()) == HIGH_PRIORITY_CLASS);
#endif
    /* D3DKMT GPU scheduling priority requires an active D3D11 device in the
       process; without one it cleanly returns false on Windows. */
    (void)platform_process_set_gpu_priority_high();
    printf("OK\n");
}

static void test_user_dirs(void) {
    printf("[test] user_dirs... ");
    char videos_dir[512];
    char config_dir[512];
    assert(platform_get_user_videos_dir(videos_dir, sizeof(videos_dir)));
    assert(platform_get_user_config_dir(config_dir, sizeof(config_dir)));
    assert(strlen(videos_dir) > 0);
    assert(strlen(config_dir) > 0);
    printf("OK (videos: '%s', config: '%s')\n", videos_dir, config_dir);
}

typedef struct {
    platform_socket_t server;
    char path[256];
} server_thread_arg_t;

static void* ipc_server_worker(void *arg) {
    server_thread_arg_t *args = (server_thread_arg_t*)arg;
    platform_socket_t client = platform_ipc_server_accept(args->server);
    assert(client != SOURIS_INVALID_SOCKET);

    char buf[64];
    memset(buf, 0, sizeof(buf));
    int n = platform_ipc_recv(client, buf, sizeof(buf) - 1);
    assert(n > 0);
    assert(strcmp(buf, "SOURIS_PING") == 0);

    const char *resp = "SOURIS_PONG";
    n = platform_ipc_send(client, resp, strlen(resp));
    assert(n > 0);

    platform_ipc_close(client);
    return NULL;
}

static void test_ipc_af_unix(void) {
    printf("[test] ipc_af_unix... ");
    assert(platform_ipc_init());

#if defined(SOURIS_OS_WINDOWS)
    const char *tmp_env = getenv("TEMP");
    if (!tmp_env || !tmp_env[0]) tmp_env = getenv("TMP");
    char sock_path_buf[256];
    if (tmp_env && tmp_env[0]) {
        snprintf(sock_path_buf, sizeof(sock_path_buf), "%s\\sgsr_test.sock", tmp_env);
    } else {
        snprintf(sock_path_buf, sizeof(sock_path_buf), "sgsr_test.sock");
    }
    const char *sock_path = sock_path_buf;
#else
    const char *sock_path = "/tmp/sgsr_test.sock";
#endif

    platform_socket_t server = platform_ipc_server_create(sock_path);
    assert(server != SOURIS_INVALID_SOCKET);

    server_thread_arg_t args;
    args.server = server;
    strncpy(args.path, sock_path, sizeof(args.path) - 1);

    platform_thread_t srv_thread;
    assert(platform_thread_create(&srv_thread, ipc_server_worker, &args));

    platform_usleep(10000); /* Allow server thread to accept */

    platform_socket_t client = platform_ipc_client_connect(sock_path);
    assert(client != SOURIS_INVALID_SOCKET);

    const char *ping = "SOURIS_PING";
    int n = platform_ipc_send(client, ping, strlen(ping));
    assert(n > 0);

    char reply[64];
    memset(reply, 0, sizeof(reply));
    n = platform_ipc_recv(client, reply, sizeof(reply) - 1);
    assert(n > 0);
    assert(strcmp(reply, "SOURIS_PONG") == 0);

    platform_ipc_close(client);
    assert(platform_thread_join(srv_thread, NULL));
    platform_ipc_close(server);
    platform_ipc_unlink(sock_path);
    platform_ipc_cleanup();

    printf("OK\n");
}

static void* concurrent_init_thread(void *arg) {
    (void)arg;
    double prev = platform_clock_get_monotonic_seconds();
    for(int i = 0; i < 50; ++i) {
        const double now = platform_clock_get_monotonic_seconds();
        assert(now >= prev);
        prev = now;
        assert(platform_ipc_init());
        platform_ipc_cleanup();
    }
    return NULL;
}

static void test_concurrent_platform_init(void) {
    printf("[test] concurrent_platform_init... ");
    platform_thread_t threads[8];
    for(int i = 0; i < 8; ++i)
        assert(platform_thread_create(&threads[i], concurrent_init_thread, NULL));
    for(int i = 0; i < 8; ++i)
        assert(platform_thread_join(threads[i], NULL));
    printf("OK\n");
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    printf("=== SOURIS PLATFORM LAYER STRICT UNIT TESTS ===\n");
    test_clock_monotonic();
    fflush(stdout);
    test_concurrent_platform_init();
    fflush(stdout);
    test_random_chars();
    fflush(stdout);
    test_dirname_and_mkdir();
    fflush(stdout);
    test_threads_and_mutex();
    fflush(stdout);
    test_high_resolution_sleep();
    fflush(stdout);
    test_condvar();
    fflush(stdout);
    test_mmcss();
    fflush(stdout);
    test_process_priority_boost();
    fflush(stdout);
    test_user_dirs();
    fflush(stdout);
    test_ipc_af_unix();
    fflush(stdout);
    printf("=== ALL PLATFORM TESTS PASSED SUCCESSFULLY ===\n");
    return 0;
}
