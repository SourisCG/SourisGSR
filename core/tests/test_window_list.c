#include "../include/souris_window_list.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void) {
    printf("test_window_list: starting unit tests...\n");

    /* 1. Window list init and append */
    souris_window_list_t wlist;
    souris_window_list_init(&wlist);
    assert(wlist.count == 0);
    assert(wlist.items == NULL);

    souris_window_item_t item1;
    memset(&item1, 0, sizeof(item1));
    snprintf(item1.id, sizeof(item1.id), "win-1234");
    snprintf(item1.title, sizeof(item1.title), "Cyberpunk 2077");
    snprintf(item1.app_id, sizeof(item1.app_id), "steam_app_1091500");
    item1.pid = 4321;
    item1.width = 1920;
    item1.height = 1080;
    item1.is_focused = true;

    assert(souris_window_list_append(&wlist, &item1));
    assert(wlist.count == 1);
    assert(strcmp(wlist.items[0].title, "Cyberpunk 2077") == 0);
    assert(wlist.items[0].pid == 4321);
    assert(wlist.items[0].is_focused == true);

    /* Test reallocation */
    for(int i = 0; i < 30; ++i) {
        souris_window_item_t temp;
        memset(&temp, 0, sizeof(temp));
        snprintf(temp.id, sizeof(temp.id), "win-%d", i);
        snprintf(temp.title, sizeof(temp.title), "Window #%d", i);
        assert(souris_window_list_append(&wlist, &temp));
    }
    assert(wlist.count == 31);
    souris_window_list_free(&wlist);
    assert(wlist.count == 0);
    assert(wlist.items == NULL);

    /* 2. Monitor list init and append */
    souris_monitor_list_t mlist;
    souris_monitor_list_init(&mlist);
    assert(mlist.count == 0);

    souris_monitor_item_t m1;
    memset(&m1, 0, sizeof(m1));
    snprintf(m1.name, sizeof(m1.name), "DP-1");
    snprintf(m1.description, sizeof(m1.description), "27 inch (2560x1440)");
    m1.width = 2560;
    m1.height = 1440;
    m1.is_primary = true;
    m1.scale = 1.0;
    m1.refresh_rate_mhz = 144000;

    assert(souris_monitor_list_append(&mlist, &m1));
    assert(mlist.count == 1);
    assert(strcmp(mlist.items[0].name, "DP-1") == 0);
    assert(mlist.items[0].is_primary == true);
    souris_monitor_list_free(&mlist);
    assert(mlist.count == 0);

    /* 3. Real enumeration calls without crashing */
    int win_res = souris_enumerate_windows(&wlist);
    printf("test_window_list: enumerated %d windows\n", win_res);
    assert(win_res >= 0);
    souris_window_list_free(&wlist);

    int mon_res = souris_enumerate_monitors(&mlist);
    printf("test_window_list: enumerated %d monitors\n", mon_res);
    assert(mon_res >= 0);
    souris_monitor_list_free(&mlist);

    printf("test_window_list: all assertions passed successfully!\n");
    return 0;
}

