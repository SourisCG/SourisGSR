#ifdef _WIN32

#include "../include/WindowUtils.hpp"
#include "../include/Win32Compat.hpp"
#include <mglpp/system/Utf8.hpp>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>

namespace gsr {
    static BOOL CALLBACK enum_monitor_callback(HMONITOR monitor, HDC, LPRECT, LPARAM lparam) {
        std::vector<Monitor> *monitors = (std::vector<Monitor>*)lparam;
        MONITORINFOEXW info{};
        info.cbSize = sizeof(info);
        if(!GetMonitorInfoW(monitor, &info))
            return TRUE;

        const int utf8_size = WideCharToMultiByte(CP_UTF8, 0, info.szDevice, -1, nullptr, 0, nullptr, nullptr);
        std::string name;
        if(utf8_size > 1) {
            name.resize((size_t)utf8_size - 1);
            WideCharToMultiByte(CP_UTF8, 0, info.szDevice, -1, name.data(), utf8_size, nullptr, nullptr);
        }

        monitors->push_back(Monitor{
            mgl::vec2i{info.rcMonitor.left, info.rcMonitor.top},
            mgl::vec2i{info.rcMonitor.right - info.rcMonitor.left, info.rcMonitor.bottom - info.rcMonitor.top},
            std::move(name)
        });
        return TRUE;
    }

    std::string window_title_utf8_sanitize(const char *str, int size) {
        const uint32_t zero_width_space_codepoint = 0x200b;
        const uint32_t zero_width_no_break_space_codepoint = 0xfeff;

        std::string result;
        for(int i = 0; i < size;) {
            if(i + 3 <= size && memcmp(str + i, "\xEF\xBB\xBF", 3) == 0) {
                i += 3;
                continue;
            }

            uint32_t codepoint = 0;
            size_t codepoint_length = 1;
            if(mgl::utf8_decode((uint8_t*)str + i, size - i, &codepoint, &codepoint_length) && codepoint != zero_width_space_codepoint && codepoint != zero_width_no_break_space_codepoint)
                result.append((const char*)str + i, codepoint_length);
            i += (int)codepoint_length;
        }
        return result;
    }

    bool monitor_names_equal(std::string_view name1, std::string_view name2) {
        return name1 == name2;
    }

    std::vector<Monitor> get_monitors_wayland(struct wl_display*) {
        std::vector<Monitor> monitors;
        EnumDisplayMonitors(NULL, NULL, enum_monitor_callback, (LPARAM)&monitors);
        if(monitors.empty()) {
            RECT work_area{};
            SystemParametersInfoW(SPI_GETWORKAREA, 0, &work_area, 0);
            monitors.push_back(Monitor{
                mgl::vec2i{work_area.left, work_area.top},
                mgl::vec2i{work_area.right - work_area.left, work_area.bottom - work_area.top},
                "\\\\.\\DISPLAY1"
            });
        }
        return monitors;
    }
}

#else

#include "../include/WindowUtils.hpp"

#include <xf86drmMode.h>

#include <wayland-client.h>
#include "xdg-output-unstable-v1-client-protocol.h"

#include <mglpp/system/Utf8.hpp>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <utility>

namespace gsr {
    struct WaylandOutput {
        uint32_t wl_name;
        struct wl_output *output;
        struct zxdg_output_v1 *xdg_output;
        mgl::vec2i pos;
        mgl::vec2i size;
        mgl::vec2i logical_pos;
        mgl::vec2i logical_size;
        int32_t transform;
        std::string name;
    };

    struct Wayland {
        std::vector<WaylandOutput> outputs;
        struct zxdg_output_manager_v1 *xdg_output_manager = nullptr;
    };

    static WaylandOutput* get_wayland_monitor_by_output(Wayland &wayland, struct wl_output *output) {
        for(WaylandOutput &monitor : wayland.outputs) {
            if(monitor.output == output)
                return &monitor;
        }
        return nullptr;
    }

    static void output_handle_geometry(void *data, struct wl_output *wl_output,
        int32_t x, int32_t y, int32_t phys_width, int32_t phys_height,
        int32_t subpixel, const char *make, const char *model,
        int32_t transform) {
        (void)phys_width;
        (void)phys_height;
        (void)subpixel;
        (void)make;
        (void)model;
        Wayland *wayland = (Wayland*)data;
        WaylandOutput *monitor = get_wayland_monitor_by_output(*wayland, wl_output);
        if(!monitor)
            return;

        monitor->pos.x = x;
        monitor->pos.y = y;
        monitor->transform = transform;
    }

    static void output_handle_mode(void *data, struct wl_output *wl_output, uint32_t flags, int32_t width, int32_t height, int32_t refresh) {
        (void)refresh;

        if(!(flags & WL_OUTPUT_MODE_CURRENT))
            return;

        Wayland *wayland = (Wayland*)data;
        WaylandOutput *monitor = get_wayland_monitor_by_output(*wayland, wl_output);
        if(!monitor)
            return;

        monitor->size.x = width;
        monitor->size.y = height;
    }

    static void output_handle_done(void*, struct wl_output*) {}
    static void output_handle_scale(void*, struct wl_output*, int32_t) {}

    static void output_handle_name(void *data, struct wl_output *wl_output, const char *name) {
        Wayland *wayland = (Wayland*)data;
        WaylandOutput *monitor = get_wayland_monitor_by_output(*wayland, wl_output);
        if(!monitor)
            return;

        monitor->name = name ? name : "";
    }

    static void output_handle_description(void*, struct wl_output*, const char*) {}

    static const struct wl_output_listener output_listener = {
        output_handle_geometry,
        output_handle_mode,
        output_handle_done,
        output_handle_scale,
        output_handle_name,
        output_handle_description,
    };

    static void registry_add_object(void *data, struct wl_registry *registry, uint32_t name, const char *interface, uint32_t version) {
        Wayland *wayland = (Wayland*)data;
        if(strcmp(interface, wl_output_interface.name) == 0) {
            if(version < 4) {
                fprintf(stderr, "Warning: wl output interface version is < 4, expected >= 4\n");
                return;
            }

            struct wl_output *output = (struct wl_output*)wl_registry_bind(registry, name, &wl_output_interface, 4);
            wayland->outputs.push_back(
                WaylandOutput{
                    name,                 // wl_name
                    output,               // output
                    nullptr,              // xdg_output
                    mgl::vec2i{0, 0},     // pos (native)
                    mgl::vec2i{0, 0},     // size (native)
                    mgl::vec2i{0, 0},     // logical_pos
                    mgl::vec2i{0, 0},     // logical_size
                    0,                    // transform
                    ""                    // name
                });
            wl_output_add_listener(output, &output_listener, wayland);
        } else if(strcmp(interface, zxdg_output_manager_v1_interface.name) == 0) {
            if(version < 1) {
                fprintf(stderr, "Warning: xdg output interface version is < 1, expected >= 1\n");
                return;
            }

            if(wayland->xdg_output_manager) {
                zxdg_output_manager_v1_destroy(wayland->xdg_output_manager);
                wayland->xdg_output_manager = NULL;
            }
            wayland->xdg_output_manager = (struct zxdg_output_manager_v1*)wl_registry_bind(registry, name, &zxdg_output_manager_v1_interface, 1);
        }
    }

    static void registry_remove_object(void*, struct wl_registry*, uint32_t) {}

    static struct wl_registry_listener registry_listener = {
        registry_add_object,
        registry_remove_object,
    };

    static void xdg_output_logical_position(void *data, struct zxdg_output_v1*, int32_t x, int32_t y) {
        WaylandOutput *monitor = (WaylandOutput*)data;
        monitor->logical_pos.x = x;
        monitor->logical_pos.y = y;
    }

    static void xdg_output_handle_logical_size(void *data, struct zxdg_output_v1*, int32_t width, int32_t height) {
        WaylandOutput *monitor = (WaylandOutput*)data;
        monitor->logical_size.x = width;
        monitor->logical_size.y = height;
    }

    static void xdg_output_handle_done(void*, struct zxdg_output_v1*) {}
    static void xdg_output_handle_name(void*, struct zxdg_output_v1*, const char*) {}
    static void xdg_output_handle_description(void*, struct zxdg_output_v1*, const char*) {}

    static const struct zxdg_output_v1_listener xdg_output_listener = {
        xdg_output_logical_position,
        xdg_output_handle_logical_size,
        xdg_output_handle_done,
        xdg_output_handle_name,
        xdg_output_handle_description,
    };

    static const int transform_90 = 1;
    static const int transform_270 = 3;

    static void transform_monitors(Wayland &wayland) {
        for(WaylandOutput &output : wayland.outputs) {
            if(output.transform == transform_90 || output.transform == transform_270)
                std::swap(output.size.x, output.size.y);

            const int native_w = output.size.x;
            const int native_h = output.size.y;
            const int logical_w = output.logical_size.x > 0 ? output.logical_size.x : native_w;
            const int logical_h = output.logical_size.y > 0 ? output.logical_size.y : native_h;
            output.pos.x = (logical_w > 0)
                ? (int)((int64_t)output.logical_pos.x * native_w / logical_w)
                : output.logical_pos.x;
            output.pos.y = (logical_h > 0)
                ? (int)((int64_t)output.logical_pos.y * native_h / logical_h)
                : output.logical_pos.y;
        }
    }

    static void set_monitor_outputs_from_xdg_output(Wayland &wayland, struct wl_display *dpy) {
        if(!wayland.xdg_output_manager) {
            fprintf(stderr, "Warning: WindowUtils::set_monitor_outputs_from_xdg_output: zxdg_output_manager not found. Registered monitor positions might be incorrect\n");
            return;
        }

        for(WaylandOutput &monitor : wayland.outputs) {
            monitor.xdg_output = zxdg_output_manager_v1_get_xdg_output(wayland.xdg_output_manager, monitor.output);
            zxdg_output_v1_add_listener(monitor.xdg_output, &xdg_output_listener, &monitor);
        }

        // Fetch xdg_output
        wl_display_roundtrip(dpy);
    }

    std::string window_title_utf8_sanitize(const char *str, int size) {
        // Some games such as the finals has zero-width space characters
        const uint32_t zero_width_space_codepoint = 0x200b;
        const uint32_t zero_width_no_break_space_codepoint = 0xfeff;

        std::string result;
        for(int i = 0; i < size;) {
            // Some games such as the finals has utf8-bom between each character, wtf?
            if(i + 3 <= size && memcmp(str + i, "\xEF\xBB\xBF", 3) == 0) {
                i += 3;
                continue;
            }

            uint32_t codepoint = 0;
            size_t codepoint_length = 1;
            if(mgl::utf8_decode((uint8_t*)str + i, size - i, &codepoint, &codepoint_length) && codepoint != zero_width_space_codepoint && codepoint != zero_width_no_break_space_codepoint)
                result.append((const char*)str + i, codepoint_length);
            i += codepoint_length;
        }
        return result;
    }

    struct ConnectorTypePrefix {
        std::string_view prefix;
        int connector_type;
    };

    /* The display server monitor names are not always the same as the drm connector names. Gnome names the
       HDMI-A connector HDMI and the Writeback connector WRITEBACK, while kwin and wlroots use the drm names.
       A prefix that is the start of another prefix has to come after it, to not match the wrong connector type */
    static const ConnectorTypePrefix connector_type_prefixes[] = {
        { "HDMI-A-",      DRM_MODE_CONNECTOR_HDMIA },
        { "HDMI-B-",      DRM_MODE_CONNECTOR_HDMIB },
        { "HDMI-",        DRM_MODE_CONNECTOR_HDMIA },
        { "DisplayPort-", DRM_MODE_CONNECTOR_DisplayPort },
        { "DP-",          DRM_MODE_CONNECTOR_DisplayPort },
        { "eDP-",         DRM_MODE_CONNECTOR_eDP },
        { "DVI-I-",       DRM_MODE_CONNECTOR_DVII },
        { "DVI-D-",       DRM_MODE_CONNECTOR_DVID },
        { "DVI-A-",       DRM_MODE_CONNECTOR_DVIA },
        { "VGA-",         DRM_MODE_CONNECTOR_VGA },
        { "Composite-",   DRM_MODE_CONNECTOR_Composite },
        { "SVIDEO-",      DRM_MODE_CONNECTOR_SVIDEO },
        { "LVDS-",        DRM_MODE_CONNECTOR_LVDS },
        { "Component-",   DRM_MODE_CONNECTOR_Component },
        { "DIN-",         DRM_MODE_CONNECTOR_9PinDIN },
        { "TV-",          DRM_MODE_CONNECTOR_TV },
        { "Virtual-",     DRM_MODE_CONNECTOR_VIRTUAL },
        { "DSI-",         DRM_MODE_CONNECTOR_DSI },
        { "DPI-",         DRM_MODE_CONNECTOR_DPI },
        { "Writeback-",   DRM_MODE_CONNECTOR_WRITEBACK },
        { "WRITEBACK-",   DRM_MODE_CONNECTOR_WRITEBACK },
        { "SPI-",         DRM_MODE_CONNECTOR_SPI },
        { "USB-",         DRM_MODE_CONNECTOR_USB },
    };

    static int get_connector_type_by_name(std::string_view name) {
        for(const ConnectorTypePrefix &connector_type_prefix : connector_type_prefixes) {
            if(name.size() >= connector_type_prefix.prefix.size() && name.compare(0, connector_type_prefix.prefix.size(), connector_type_prefix.prefix) == 0)
                return connector_type_prefix.connector_type;
        }
        return -1;
    }

    static int get_connector_type_id_by_name(std::string_view name) {
        size_t num_start = name.size();
        while(num_start > 0 && name[num_start - 1] >= '0' && name[num_start - 1] <= '9') {
            --num_start;
        }

        if(num_start == name.size())
            return -1;

        return atoi(std::string(name.substr(num_start)).c_str());
    }

    bool monitor_names_equal(std::string_view name1, std::string_view name2) {
        if(name1 == name2)
            return true;

        const int connector_type = get_connector_type_by_name(name1);
        if(connector_type == -1 || connector_type != get_connector_type_by_name(name2))
            return false;

        const int connector_type_id = get_connector_type_id_by_name(name1);
        return connector_type_id != -1 && connector_type_id == get_connector_type_id_by_name(name2);
    }

    std::vector<Monitor> get_monitors_wayland(struct wl_display *dpy) {
        Wayland wayland;
        if(!dpy)
            return {};

        struct wl_registry *registry = wl_display_get_registry(dpy);
        wl_registry_add_listener(registry, &registry_listener, &wayland);

        // Fetch globals
        wl_display_roundtrip(dpy);

        // Fetch wl_output
        wl_display_roundtrip(dpy);

        set_monitor_outputs_from_xdg_output(wayland, dpy);
        transform_monitors(wayland);

        std::vector<Monitor> monitors;
        for(WaylandOutput &output : wayland.outputs) {
            monitors.push_back(Monitor{output.pos, output.size, std::move(output.name)});

            if(output.output) {
                wl_output_destroy(output.output);
                output.output = nullptr;
            }

            if(output.xdg_output) {
                zxdg_output_v1_destroy(output.xdg_output);
                output.xdg_output = nullptr;
            }
        }
        wayland.outputs.clear();

        if(wayland.xdg_output_manager) {
            zxdg_output_manager_v1_destroy(wayland.xdg_output_manager);
            wayland.xdg_output_manager = nullptr;
        }

        wl_registry_destroy(registry);

        return monitors;
    }
}

#endif
