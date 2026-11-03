#define _GNU_SOURCE
#include "../include/souris_window_list.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#include <sys/types.h>
#include <sys/wait.h>
#endif

void souris_window_list_init(souris_window_list_t *list) {
    if(!list) return;
    list->items = NULL;
    list->count = 0;
    list->capacity = 0;
}

void souris_window_list_free(souris_window_list_t *list) {
    if(!list) return;
    if(list->items) {
        free(list->items);
        list->items = NULL;
    }
    list->count = 0;
    list->capacity = 0;
}

bool souris_window_list_append(souris_window_list_t *list, const souris_window_item_t *item) {
    if(!list || !item) return false;
    if(list->count >= list->capacity) {
        size_t new_cap = list->capacity == 0 ? 16 : list->capacity * 2;
        souris_window_item_t *new_items = (souris_window_item_t*)realloc(list->items, new_cap * sizeof(souris_window_item_t));
        if(!new_items) return false;
        list->items = new_items;
        list->capacity = new_cap;
    }
    list->items[list->count++] = *item;
    return true;
}

void souris_monitor_list_init(souris_monitor_list_t *list) {
    if(!list) return;
    list->items = NULL;
    list->count = 0;
    list->capacity = 0;
}

void souris_monitor_list_free(souris_monitor_list_t *list) {
    if(!list) return;
    if(list->items) {
        free(list->items);
        list->items = NULL;
    }
    list->count = 0;
    list->capacity = 0;
}

bool souris_monitor_list_append(souris_monitor_list_t *list, const souris_monitor_item_t *item) {
    if(!list || !item) return false;
    if(list->count >= list->capacity) {
        size_t new_cap = list->capacity == 0 ? 8 : list->capacity * 2;
        souris_monitor_item_t *new_items = (souris_monitor_item_t*)realloc(list->items, new_cap * sizeof(souris_monitor_item_t));
        if(!new_items) return false;
        list->items = new_items;
        list->capacity = new_cap;
    }
    list->items[list->count++] = *item;
    return true;
}

#ifndef _WIN32
/* Helper to safely execute a command and capture its stdout into a buffer */
static char* run_command_capture_stdout(const char *cmd, size_t max_bytes) {
    FILE *fp = popen(cmd, "r");
    if(!fp) return NULL;

    size_t alloc_size = 4096;
    char *buf = (char*)malloc(alloc_size);
    if(!buf) {
        pclose(fp);
        return NULL;
    }

    size_t total_read = 0;
    while(!feof(fp) && !ferror(fp) && total_read < max_bytes) {
        if(total_read + 1024 > alloc_size) {
            alloc_size *= 2;
            char *new_buf = (char*)realloc(buf, alloc_size);
            if(!new_buf) {
                free(buf);
                pclose(fp);
                return NULL;
            }
            buf = new_buf;
        }
        size_t n = fread(buf + total_read, 1, 1024, fp);
        if(n == 0) break;
        total_read += n;
    }
    buf[total_read] = '\0';
    pclose(fp);
    return buf;
}

/* Very simple JSON string field extractor: finds "key": "value" or "key": 123 */
static bool json_get_string(const char *json_obj, const char *key, char *out, size_t out_sz) {
    char pattern[128];
    snprintf(pattern, sizeof(pattern), "\"%s\"", key);
    const char *p = strstr(json_obj, pattern);
    if(!p) return false;

    p += strlen(pattern);
    while(*p && (*p == ' ' || *p == ':' || *p == '\t')) p++;
    if(*p != '"') return false;
    p++; /* skip opening quote */

    size_t idx = 0;
    while(*p && *p != '"' && idx + 1 < out_sz) {
        if(*p == '\\' && *(p+1)) {
            p++;
        }
        out[idx++] = *p++;
    }
    out[idx] = '\0';
    return true;
}

static bool json_get_int(const char *json_obj, const char *key, int32_t *out) {
    char pattern[128];
    snprintf(pattern, sizeof(pattern), "\"%s\"", key);
    const char *p = strstr(json_obj, pattern);
    if(!p) return false;

    p += strlen(pattern);
    while(*p && (*p == ' ' || *p == ':' || *p == '\t')) p++;
    if(!isdigit(*p) && *p != '-') return false;

    *out = (int32_t)strtol(p, NULL, 10);
    return true;
}

/* Parse Hyprland clients JSON output */
static int enumerate_hyprland_windows(souris_window_list_t *list) {
    char *json = run_command_capture_stdout("hyprctl -j clients 2>/dev/null", 1024 * 1024);
    if(!json || json[0] != '[') {
        free(json);
        return -1;
    }

    const char *cur = json;
    int count = 0;
    while((cur = strstr(cur, "{")) != NULL) {
        const char *end = strstr(cur, "}");
        if(!end) break;

        size_t obj_len = (size_t)(end - cur + 1);
        char *obj = (char*)malloc(obj_len + 1);
        if(!obj) break;
        memcpy(obj, cur, obj_len);
        obj[obj_len] = '\0';

        souris_window_item_t item;
        memset(&item, 0, sizeof(item));

        char address[64] = {0};
        char title[256] = {0};
        char app_class[128] = {0};
        int32_t pid = 0;

        json_get_string(obj, "address", address, sizeof(address));
        json_get_string(obj, "title", title, sizeof(title));
        json_get_string(obj, "class", app_class, sizeof(app_class));
        json_get_int(obj, "pid", &pid);

        /* Skip background / empty / helper widgets */
        if(title[0] != '\0' && strcmp(app_class, "sgsr-ui") != 0 && strcmp(app_class, "gsr-notify") != 0) {
            if(address[0] != '\0') {
                snprintf(item.id, sizeof(item.id), "%s", address);
            } else {
                snprintf(item.id, sizeof(item.id), "%.120s", title);
            }
            snprintf(item.title, sizeof(item.title), "%s", title);
            snprintf(item.app_id, sizeof(item.app_id), "%s", app_class);
            item.pid = pid;

            /* Check focus */
            int32_t focus_history_id = -1;
            if(json_get_int(obj, "focusHistoryID", &focus_history_id) && focus_history_id == 0) {
                item.is_focused = true;
            }

            souris_window_list_append(list, &item);
            count++;
        }

        free(obj);
        cur = end + 1;
    }

    free(json);
    return count;
}

/* Parse Sway / wlroots tree output */
static int enumerate_sway_windows(souris_window_list_t *list) {
    char *json = run_command_capture_stdout("swaymsg -t get_tree 2>/dev/null", 2 * 1024 * 1024);
    if(!json) return -1;

    const char *cur = json;
    int count = 0;
    while((cur = strstr(cur, "\"name\":")) != NULL) {
        char title[256] = {0};
        char app_id[128] = {0};
        int32_t pid = 0;
        int32_t id = 0;

        const char *block_start = cur > json + 200 ? cur - 200 : json;
        const char *block_end = strchr(cur, '}');
        if(!block_end) break;

        size_t block_len = (size_t)(block_end - block_start + 1);
        char *block = (char*)malloc(block_len + 1);
        if(!block) break;
        memcpy(block, block_start, block_len);
        block[block_len] = '\0';

        json_get_string(block, "name", title, sizeof(title));
        json_get_string(block, "app_id", app_id, sizeof(app_id));
        json_get_int(block, "pid", &pid);
        json_get_int(block, "id", &id);

        if(title[0] != '\0' && strcmp(app_id, "sgsr-ui") != 0 && strcmp(app_id, "gsr-notify") != 0) {
            souris_window_item_t item;
            memset(&item, 0, sizeof(item));
            snprintf(item.id, sizeof(item.id), "%d", id);
            snprintf(item.title, sizeof(item.title), "%s", title);
            snprintf(item.app_id, sizeof(item.app_id), "%s", app_id[0] ? app_id : "sway-window");
            item.pid = pid;
            souris_window_list_append(list, &item);
            count++;
        }

        free(block);
        cur = block_end + 1;
    }

    free(json);
    return count;
}
#endif /* !_WIN32 */

#ifdef _WIN32
static BOOL CALLBACK enum_windows_proc(HWND hwnd, LPARAM lparam) {
    souris_window_list_t *list = (souris_window_list_t*)lparam;
    if(!IsWindowVisible(hwnd)) return TRUE;

    /* Skip zero-size or minimized windows */
    RECT rect;
    if(!GetWindowRect(hwnd, &rect)) return TRUE;
    int width = rect.right - rect.left;
    int height = rect.bottom - rect.top;
    if(width <= 0 || height <= 0) return TRUE;

    /* Check title */
    wchar_t title_w[256] = {0};
    int len = GetWindowTextW(hwnd, title_w, 256);
    if(len <= 0) return TRUE;

    /* Convert title to UTF-8 */
    char title_u8[256] = {0};
    WideCharToMultiByte(CP_UTF8, 0, title_w, -1, title_u8, sizeof(title_u8), NULL, NULL);

    /* Skip shell windows */
    if(strcmp(title_u8, "Program Manager") == 0 || strcmp(title_u8, "Settings") == 0) return TRUE;

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);

    souris_window_item_t item;
    memset(&item, 0, sizeof(item));
    snprintf(item.id, sizeof(item.id), "0x%llx", (unsigned long long)(uintptr_t)hwnd);
    snprintf(item.title, sizeof(item.title), "%s", title_u8);
    snprintf(item.app_id, sizeof(item.app_id), "win32_%lu", (unsigned long)pid);
    item.pid = (int32_t)pid;
    item.x = rect.left;
    item.y = rect.top;
    item.width = width;
    item.height = height;
    item.is_focused = (hwnd == GetForegroundWindow());

    souris_window_list_append(list, &item);
    return TRUE;
}

static BOOL CALLBACK enum_monitors_proc(HMONITOR hmon, HDC hdc, LPRECT rect, LPARAM lparam) {
    (void)hdc;
    souris_monitor_list_t *list = (souris_monitor_list_t*)lparam;

    MONITORINFOEXW minfo;
    memset(&minfo, 0, sizeof(minfo));
    minfo.cbSize = sizeof(minfo);
    if(!GetMonitorInfoW(hmon, (LPMONITORINFO)&minfo)) return TRUE;

    char device_name[64] = {0};
    WideCharToMultiByte(CP_UTF8, 0, minfo.szDevice, -1, device_name, sizeof(device_name), NULL, NULL);

    souris_monitor_item_t item;
    memset(&item, 0, sizeof(item));
    snprintf(item.name, sizeof(item.name), "%s", device_name);
    item.x = rect->left;
    item.y = rect->top;
    item.width = rect->right - rect->left;
    item.height = rect->bottom - rect->top;
    item.scale = 1.0;
    item.refresh_rate_mhz = 60000;
    item.is_primary = (minfo.dwFlags & MONITORINFOF_PRIMARY) != 0;
    snprintf(item.description, sizeof(item.description), "%s (%dx%d%s)",
             device_name, item.width, item.height, item.is_primary ? " - Principal" : "");

    souris_monitor_list_append(list, &item);
    return TRUE;
}
#endif

int souris_enumerate_windows(souris_window_list_t *list) {
    if(!list) return -1;
    souris_window_list_init(list);

#ifdef _WIN32
    EnumWindows(enum_windows_proc, (LPARAM)list);
    return (int)list->count;
#else
    const char *xdg_desktop = getenv("XDG_CURRENT_DESKTOP");
    const char *session_type = getenv("XDG_SESSION_TYPE");
    bool is_hyprland = (xdg_desktop && strcasestr(xdg_desktop, "Hyprland")) || getenv("HYPRLAND_INSTANCE_SIGNATURE");
    bool is_sway = (xdg_desktop && strcasestr(xdg_desktop, "sway")) || getenv("SWAYSOCK");

    if(is_hyprland) {
        enumerate_hyprland_windows(list);
    } else if(is_sway) {
        enumerate_sway_windows(list);
    }

    /* Fallback / universal portal selector item for Wayland */
    if(session_type && strcmp(session_type, "wayland") == 0) {
        souris_window_item_t portal_item;
        memset(&portal_item, 0, sizeof(portal_item));
        snprintf(portal_item.id, sizeof(portal_item.id), "portal");
        snprintf(portal_item.title, sizeof(portal_item.title), "Selector nativo de Wayland (Portal)");
        snprintf(portal_item.app_id, sizeof(portal_item.app_id), "org.freedesktop.portal.ScreenCast");
        portal_item.is_focused = (list->count == 0);
        souris_window_list_append(list, &portal_item);
    }

    return (int)list->count;
#endif
}

int souris_enumerate_monitors(souris_monitor_list_t *list) {
    if(!list) return -1;
    souris_monitor_list_init(list);

#ifdef _WIN32
    EnumDisplayMonitors(NULL, NULL, enum_monitors_proc, (LPARAM)list);
    return (int)list->count;
#else
    /* Use common primary screen entry and detect outputs */
    souris_monitor_item_t primary;
    memset(&primary, 0, sizeof(primary));
    snprintf(primary.name, sizeof(primary.name), "screen");
    snprintf(primary.description, sizeof(primary.description), "Pantalla Principal (Default)");
    primary.is_primary = true;
    primary.scale = 1.0;
    primary.refresh_rate_mhz = 60000;
    souris_monitor_list_append(list, &primary);

    return (int)list->count;
#endif
}
