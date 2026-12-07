/* Replay disk-buffer race regression: the writer appends packets while a
   saver clones the buffer and reads its metadata/data. Mirrors the locking
   used by replay_save.c (replay mutex around every metadata access). */
#define _CRT_SECURE_NO_WARNINGS
#include "../../core/include/replay_buffer/replay_buffer.h"
#include "../../core/include/platform/platform.h"
#include "../../core/include/log.h"

#include <libavcodec/avcodec.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdatomic.h>

static platform_mutex_t g_mutex;
static atomic_int g_writer_running = 1;
static atomic_int g_packets_seen = 0;

static void* writer_thread(void *arg) {
    gsr_replay_buffer *buf = arg;
    uint8_t payload[64];
    memset(payload, 0x5a, sizeof(payload));
    double t0 = platform_clock_get_monotonic_seconds();
    for(int i = 0; i < 4000; ++i) {
        AVPacket pkt;
        memset(&pkt, 0, sizeof(pkt));
        pkt.data = payload;
        pkt.size = (int)(sizeof(payload) / 2 + (i % 16));
        pkt.stream_index = i % 2;
        pkt.pts = pkt.dts = i;
        pkt.flags = (i % 30 == 0) ? AV_PKT_FLAG_KEY : 0;
        platform_mutex_lock(&g_mutex);
        (void)gsr_replay_buffer_append(buf, &pkt, t0 + (double)i * 0.01);
        platform_mutex_unlock(&g_mutex);
        if((i % 64) == 0)
            platform_usleep(100);
    }
    atomic_store(&g_writer_running, 0);
    return NULL;
}

static void* reader_thread(void *arg) {
    gsr_replay_buffer *buf = arg;
    while(atomic_load(&g_writer_running)) {
        platform_mutex_lock(&g_mutex);
        gsr_replay_buffer *clone = gsr_replay_buffer_clone(buf);
        platform_mutex_unlock(&g_mutex);
        if(!clone)
            continue;

        gsr_replay_buffer_iterator it = gsr_replay_buffer_find_keyframe(
            clone, (gsr_replay_buffer_iterator){0, 0}, 0, false);
        for(int n = 0; n < 64 && it.packet_index != (size_t)-1; ++n) {
            platform_mutex_lock(&g_mutex);
            AVPacket *pkt = gsr_replay_buffer_iterator_get_packet(clone, it);
            uint8_t *data = gsr_replay_buffer_iterator_get_packet_data(clone, it);
            if(pkt && data && pkt->size > 0)
                atomic_fetch_add(&g_packets_seen, 1);
            const bool more = gsr_replay_buffer_iterator_next(clone, &it);
            platform_mutex_unlock(&g_mutex);
            free(data);
            if(!more)
                break;
        }
        platform_mutex_lock(&g_mutex);
        gsr_replay_buffer_destroy(clone);
        platform_mutex_unlock(&g_mutex);
        platform_usleep(100);
    }
    return NULL;
}

int main(void) {
    gsr_log_set_level(GSR_LOG_LEVEL_ERROR);
    platform_mutex_init(&g_mutex);

    char dir[512];
#ifdef _WIN32
    const char *tmp = getenv("TEMP");
    if(!tmp || !tmp[0]) tmp = ".";
    snprintf(dir, sizeof(dir), "%s\\sgsr-replay-race", tmp);
#else
    const char *tmp = getenv("TMPDIR");
    if(!tmp || !tmp[0]) tmp = "/tmp";
    snprintf(dir, sizeof(dir), "%s/sgsr-replay-race", tmp);
#endif

    gsr_replay_buffer *buf = gsr_replay_buffer_create(GSR_REPLAY_STORAGE_DISK, dir, 30.0, 0);
    if(!buf) {
        printf("[skip] disk replay buffer unavailable\n");
        return 0;
    }

    platform_thread_t writer, reader;
    if(!platform_thread_create(&writer, writer_thread, buf) ||
       !platform_thread_create(&reader, reader_thread, buf)) {
        printf("[skip] thread creation failed\n");
        gsr_replay_buffer_destroy(buf);
        return 0;
    }
    platform_thread_join(writer, NULL);
    platform_thread_join(reader, NULL);

    gsr_replay_buffer_destroy(buf);
    platform_mutex_destroy(&g_mutex);
    printf("[ok] replay disk race (packets read: %d)\n", atomic_load(&g_packets_seen));
    return 0;
}
