#ifndef SOURIS_WINDOW_LIST_H
#define SOURIS_WINDOW_LIST_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char id[128];         /* Unique identifier (KWin UUID, Hyprland address, X11 ID, HWND, etc.) */
    char title[256];      /* Window caption/title */
    char app_id[128];     /* Application ID / class (e.g. steam_app_*, firefox) */
    int32_t pid;          /* Process ID (0 if unknown) */
    int32_t x;
    int32_t y;
    int32_t width;
    int32_t height;
    bool is_focused;
} souris_window_item_t;

typedef struct {
    souris_window_item_t *items;
    size_t count;
    size_t capacity;
} souris_window_list_t;

typedef struct {
    char name[64];        /* e.g. "DP-1", "HDMI-A-1", "screen", "\\.\DISPLAY1" */
    char description[128];/* e.g. "27 inch (2560x1440@165Hz)" */
    int32_t x;
    int32_t y;
    int32_t width;
    int32_t height;
    double scale;
    int32_t refresh_rate_mhz;
    bool is_primary;
} souris_monitor_item_t;

typedef struct {
    souris_monitor_item_t *items;
    size_t count;
    size_t capacity;
} souris_monitor_list_t;

void souris_window_list_init(souris_window_list_t *list);
void souris_window_list_free(souris_window_list_t *list);
bool souris_window_list_append(souris_window_list_t *list, const souris_window_item_t *item);

void souris_monitor_list_init(souris_monitor_list_t *list);
void souris_monitor_list_free(souris_monitor_list_t *list);
bool souris_monitor_list_append(souris_monitor_list_t *list, const souris_monitor_item_t *item);

/* Enumerate windows across Wayland (Hyprland, KDE, Sway, wlroots), X11 and Windows */
int souris_enumerate_windows(souris_window_list_t *list);

/* Enumerate active display monitors */
int souris_enumerate_monitors(souris_monitor_list_t *list);

#ifdef __cplusplus
}
#endif

#endif /* SOURIS_WINDOW_LIST_H */

