#define _CRT_SECURE_NO_WARNINGS
#include "../include/window/win32.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

typedef struct {
    int count;
    bool found_screen;
    int max_width;
    int max_height;
} monitor_test_ctx;

static void monitor_test_cb(const gsr_monitor *mon, void *userdata) {
    monitor_test_ctx *ctx = (monitor_test_ctx*)userdata;
    ctx->count++;

    printf("  [monitor %d] name: '%s', size: %dx%d, pos: (%d,%d)\n",
           ctx->count, mon->name, mon->size.x, mon->size.y, mon->pos.x, mon->pos.y);

    assert(mon->name != NULL);
    assert(mon->name_len > 0);
    assert(mon->size.x > 0);
    assert(mon->size.y > 0);

    if (strcmp(mon->name, "screen") == 0) {
        ctx->found_screen = true;
    }
    if (mon->size.x > ctx->max_width) ctx->max_width = mon->size.x;
    if (mon->size.y > ctx->max_height) ctx->max_height = mon->size.y;
}

int main(void) {
    printf("=== SOURIS WIN32 WINDOWING STRICT TESTS ===\n");

    gsr_window *win = gsr_window_win32_create();
    assert(win != NULL);

    gsr_display_server ds = gsr_window_get_display_server(win);
    assert(ds == GSR_DISPLAY_SERVER_WIN32);
    printf("Display server type: WIN32 (OK)\n");

    monitor_test_ctx ctx;
    memset(&ctx, 0, sizeof(ctx));

    printf("Enumerating active monitors:\n");
    gsr_window_for_each_active_monitor_output_cached(win, monitor_test_cb, &ctx);

    assert(ctx.count >= 1);
    assert(ctx.found_screen);
    printf("Active monitors detected: %d (primary 'screen' found, max res: %dx%d)\n",
           ctx.count, ctx.max_width, ctx.max_height);

    /* There may be no pending message; PeekMessage returning false is valid.
       (Asserting true hung headless runs on a modal assert dialog.) */
    const bool event_res = gsr_window_process_event(win);
    printf("Process events: %s\n", event_res ? "message processed" : "queue empty (OK)");

    gsr_window_destroy(win);
    printf("Destroy window: OK\n");

    printf("=== ALL WIN32 WINDOWING TESTS PASSED SUCCESSFULLY ===\n");
    return 0;
}
