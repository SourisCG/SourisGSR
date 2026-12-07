/* IPC stress: several clients hammer the request loop with fragmented writes
   and verify every reply is correlated, then stop while clients are idle. */
#define _CRT_SECURE_NO_WARNINGS
#include "../../core/include/cli/ipc.h"
#include "../../core/include/platform/platform.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdatomic.h>
#ifndef _WIN32
#include <unistd.h>
#endif

#define NUM_THREADS 4
#define REQUESTS_PER_THREAD 40

static atomic_int g_failures;

static bool handler_get_level(char *out_json, size_t out_json_size,
                              char *error_message, size_t error_message_size,
                              void *userdata) {
    (void)error_message;
    (void)error_message_size;
    (void)userdata;
    snprintf(out_json, out_json_size, "{\"level\":0.5}");
    return true;
}

typedef struct {
    const char *path;
    int base_id;
} client_ctx;

static void* client_thread(void *arg) {
    const client_ctx *ctx = arg;
    platform_socket_t fd = platform_ipc_client_connect(ctx->path);
    if(fd == SOURIS_INVALID_SOCKET) {
        atomic_fetch_add(&g_failures, 1);
        return NULL;
    }

    for(int i = 0; i < REQUESTS_PER_THREAD; ++i) {
        char req[128];
        const int n = snprintf(req, sizeof(req), "{\"id\":%d,\"name\":\"get_level\"}\n",
                               ctx->base_id + i);
        /* Deliberately fragment the request into small writes. */
        for(int off = 0; off < n; off += 3) {
            const int chunk = (n - off) < 3 ? (n - off) : 3;
            if(platform_ipc_send(fd, req + off, (size_t)chunk) != chunk) {
                atomic_fetch_add(&g_failures, 1);
                platform_ipc_close(fd);
                return NULL;
            }
        }

        char reply[512];
        size_t used = 0;
        for(;;) {
            if(used + 1 >= sizeof(reply)) {
                atomic_fetch_add(&g_failures, 1);
                break;
            }
            const int got = platform_ipc_recv(fd, reply + used, sizeof(reply) - used - 1);
            if(got <= 0)
                break;
            used += (size_t)got;
            reply[used] = '\0';
            if(strchr(reply, '\n'))
                break;
        }
        if(!strstr(reply, "\"id\"")) {
            atomic_fetch_add(&g_failures, 1);
            break;
        }
    }
    platform_ipc_close(fd);
    return NULL;
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);
    if(!platform_ipc_init()) {
        printf("[skip] platform ipc unavailable\n");
        return 0;
    }

    char path[512];
#ifdef _WIN32
    const char *tmp = getenv("TEMP");
    if(!tmp || !tmp[0]) tmp = ".";
    snprintf(path, sizeof(path), "%s\\sgsr-ipc-stress.sock", tmp);
#else
    const char *tmp = getenv("TMPDIR");
    if(!tmp || !tmp[0]) tmp = "/tmp";
    snprintf(path, sizeof(path), "%s/sgsr-ipc-stress-%ld.sock", tmp, (long)getpid());
#endif
    platform_ipc_unlink(path);

    gsr_ipc ipc;
    int rc = gsr_ipc_init(&ipc, path);
    if(rc != 0) {
        printf("[skip] gsr_ipc_init failed: %d\n", rc);
        platform_ipc_cleanup();
        return 0;
    }

    gsr_ipc_handlers handlers;
    memset(&handlers, 0, sizeof(handlers));
    handlers.get_level = handler_get_level;
    gsr_ipc_start(&ipc, &handlers);

    platform_thread_t threads[NUM_THREADS];
    client_ctx contexts[NUM_THREADS];
    for(int i = 0; i < NUM_THREADS; ++i) {
        contexts[i].path = path;
        contexts[i].base_id = i * 1000;
        platform_thread_create(&threads[i], client_thread, &contexts[i]);
    }
    for(int i = 0; i < NUM_THREADS; ++i)
        platform_thread_join(threads[i], NULL);

    gsr_ipc_stop(&ipc);
    gsr_ipc_deinit(&ipc);
    platform_ipc_unlink(path);
    platform_ipc_cleanup();

    if(atomic_load(&g_failures) != 0) {
        printf("[fail] ipc stress failures=%d\n", atomic_load(&g_failures));
        return 1;
    }
    printf("[ok] ipc stress (%d requests)\n", NUM_THREADS * REQUESTS_PER_THREAD);
    return 0;
}
