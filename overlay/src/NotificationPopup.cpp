#include "../include/NotificationPopup.hpp"
#include "../include/WindowUtils.hpp"

#include <mglpp/graphics/Image.hpp>
#include <mglpp/graphics/Text.hpp>

#include <pango/pangoft2.h>
#include <wayland-client.h>
#define namespace _namespace
#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#undef namespace

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdio.h>
#include <sys/mman.h>
#include <unistd.h>
#include <vector>

namespace gsr {
    namespace {
        struct PopupOutput {
            uint32_t wl_name = 0;
            struct wl_output *output = nullptr;
            std::string name;
        };

        struct ShmBuffer {
            void *data = nullptr;
            size_t size = 0;
            struct wl_shm_pool *pool = nullptr;
            struct wl_buffer *buffer = nullptr;
            bool busy = false;
        };

        static void buffer_release(void *data, struct wl_buffer*) {
            ShmBuffer *buf = static_cast<ShmBuffer*>(data);
            buf->busy = false;
        }

        static const struct wl_buffer_listener buffer_listener = {
            buffer_release
        };

        static void output_geometry(void*, struct wl_output*, int32_t, int32_t, int32_t, int32_t, int32_t, const char*, const char*, int32_t) {}
        static void output_mode(void*, struct wl_output*, uint32_t, int32_t, int32_t, int32_t) {}
        static void output_done(void*, struct wl_output*) {}
        static void output_scale(void*, struct wl_output*, int32_t) {}
        static void output_description(void*, struct wl_output*, const char*) {}

        static void output_name(void *data, struct wl_output*, const char *name) {
            PopupOutput *out = static_cast<PopupOutput*>(data);
            if(name)
                out->name = name;
        }

        static const struct wl_output_listener output_listener = {
            output_geometry,
            output_mode,
            output_done,
            output_scale,
            output_name,
            output_description
        };

        static inline uint8_t clamp_u8(double v) {
            if(v <= 0.0) return 0;
            if(v >= 255.0) return 255;
            return static_cast<uint8_t>(v + 0.5);
        }

        static inline uint32_t pack_premul_argb(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
            const uint32_t pr = (static_cast<uint32_t>(r) * a + 127) / 255;
            const uint32_t pg = (static_cast<uint32_t>(g) * a + 127) / 255;
            const uint32_t pb = (static_cast<uint32_t>(b) * a + 127) / 255;
            return (static_cast<uint32_t>(a) << 24) | (pr << 16) | (pg << 8) | pb;
        }

        static void blend_pixel_premul(uint32_t &dst, uint8_t src_r, uint8_t src_g, uint8_t src_b, uint8_t src_a) {
            if(src_a == 0)
                return;

            const uint32_t da = (dst >> 24) & 0xFF;
            const uint32_t dr = (dst >> 16) & 0xFF;
            const uint32_t dg = (dst >> 8) & 0xFF;
            const uint32_t db = dst & 0xFF;

            const double sa = src_a / 255.0;
            const double inv_sa = 1.0 - sa;

            const uint8_t out_a = clamp_u8(src_a + da * inv_sa);
            const uint8_t out_r = clamp_u8(src_r * sa + dr * inv_sa);
            const uint8_t out_g = clamp_u8(src_g * sa + dg * inv_sa);
            const uint8_t out_b = clamp_u8(src_b * sa + db * inv_sa);

            dst = (static_cast<uint32_t>(out_a) << 24) |
                  (static_cast<uint32_t>(out_r) << 16) |
                  (static_cast<uint32_t>(out_g) << 8) |
                  static_cast<uint32_t>(out_b);
        }

        // Signed distance to a rounded rectangle centered at (cx, cy) with half-extents (hx, hy)
        static double rounded_rect_sdf(double px, double py, double cx, double cy, double hx, double hy, double radius) {
            const double dx = std::abs(px - cx) - (hx - radius);
            const double dy = std::abs(py - cy) - (hy - radius);
            const double ox = std::max(dx, 0.0);
            const double oy = std::max(dy, 0.0);
            const double outside = std::sqrt(ox * ox + oy * oy);
            const double inside = std::min(std::max(dx, dy), 0.0);
            return outside + inside - radius;
        }

        static void render_pango_layout_into_argb(
            std::vector<uint32_t> &pixels,
            int buf_w,
            int buf_h,
            PangoLayout *layout,
            int dst_x,
            int dst_y,
            mgl::Color color)
        {
            PangoRectangle logical_rect;
            pango_layout_get_pixel_extents(layout, nullptr, &logical_rect);
            if(logical_rect.width <= 0 || logical_rect.height <= 0)
                return;

            const int bmp_w = logical_rect.width + std::max(0, logical_rect.x);
            const int bmp_h = logical_rect.height + std::max(0, logical_rect.y);
            if(bmp_w <= 0 || bmp_h <= 0)
                return;

            std::vector<uint8_t> gray(static_cast<size_t>(bmp_w) * bmp_h, 0);
            FT_Bitmap bitmap{};
            bitmap.rows = static_cast<unsigned int>(bmp_h);
            bitmap.width = static_cast<unsigned int>(bmp_w);
            bitmap.pitch = bmp_w;
            bitmap.buffer = gray.data();
            bitmap.num_grays = 256;
            bitmap.pixel_mode = FT_PIXEL_MODE_GRAY;

            pango_ft2_render_layout(&bitmap, layout, 0, 0);

            for(int y = 0; y < bmp_h; ++y) {
                const int py = dst_y + y;
                if(py < 0 || py >= buf_h)
                    continue;
                for(int x = 0; x < bmp_w; ++x) {
                    const int px = dst_x + x;
                    if(px < 0 || px >= buf_w)
                        continue;
                    const uint8_t coverage = gray[static_cast<size_t>(y) * bmp_w + x];
                    if(coverage == 0)
                        continue;
                    const uint8_t alpha = static_cast<uint8_t>((static_cast<uint32_t>(coverage) * color.a + 127) / 255);
                    blend_pixel_premul(pixels[static_cast<size_t>(py) * buf_w + px], color.r, color.g, color.b, alpha);
                }
            }
        }

        static void blit_image_bilinear(
            std::vector<uint32_t> &pixels,
            int buf_w,
            int buf_h,
            mgl::Image &img,
            int dst_x,
            int dst_y,
            int dst_w,
            int dst_h,
            mgl::Color tint,
            bool apply_tint)
        {
            const mgl::vec2i src_size = img.get_size();
            const int channels = img.get_num_channels();
            const unsigned char *src = img.data();
            if(!src || src_size.x <= 0 || src_size.y <= 0 || channels < 3 || dst_w <= 0 || dst_h <= 0)
                return;

            for(int y = 0; y < dst_h; ++y) {
                const int py = dst_y + y;
                if(py < 0 || py >= buf_h)
                    continue;
                const double sy = ((y + 0.5) * src_size.y / dst_h) - 0.5;
                const int y0 = std::clamp(static_cast<int>(std::floor(sy)), 0, src_size.y - 1);
                const int y1 = std::clamp(y0 + 1, 0, src_size.y - 1);
                const double fy = std::clamp(sy - y0, 0.0, 1.0);

                for(int x = 0; x < dst_w; ++x) {
                    const int px = dst_x + x;
                    if(px < 0 || px >= buf_w)
                        continue;
                    const double sx = ((x + 0.5) * src_size.x / dst_w) - 0.5;
                    const int x0 = std::clamp(static_cast<int>(std::floor(sx)), 0, src_size.x - 1);
                    const int x1 = std::clamp(x0 + 1, 0, src_size.x - 1);
                    const double fx = std::clamp(sx - x0, 0.0, 1.0);

                    auto sample = [&](int ix, int iy, int ch) -> double {
                        if(ch == 3 && channels < 4)
                            return 255.0;
                        return src[(static_cast<size_t>(iy) * src_size.x + ix) * channels + ch];
                    };

                    auto bilerp = [&](int ch) -> double {
                        const double v00 = sample(x0, y0, ch);
                        const double v10 = sample(x1, y0, ch);
                        const double v01 = sample(x0, y1, ch);
                        const double v11 = sample(x1, y1, ch);
                        const double top = v00 + (v10 - v00) * fx;
                        const double bot = v01 + (v11 - v01) * fx;
                        return top + (bot - top) * fy;
                    };

                    const double a = bilerp(3);
                    if(a <= 0.5)
                        continue;

                    uint8_t r, g, b;
                    if(apply_tint) {
                        r = tint.r;
                        g = tint.g;
                        b = tint.b;
                    } else {
                        r = clamp_u8(bilerp(0));
                        g = clamp_u8(bilerp(1));
                        b = clamp_u8(bilerp(2));
                    }
                    const uint8_t alpha = clamp_u8(a * (tint.a / 255.0));
                    blend_pixel_premul(pixels[static_cast<size_t>(py) * buf_w + px], r, g, b, alpha);
                }
            }
        }
    }

    struct NotificationPopup::Impl {
        struct wl_display *display = nullptr;
        struct wl_registry *registry = nullptr;
        struct wl_compositor *compositor = nullptr;
        struct wl_shm *shm = nullptr;
        struct zwlr_layer_shell_v1 *layer_shell = nullptr;
        std::vector<PopupOutput> outputs;

        struct wl_surface *surface = nullptr;
        struct zwlr_layer_surface_v1 *layer_surface = nullptr;
        static constexpr int num_buffers = 2;
        ShmBuffer buffers[num_buffers];
        int next_buffer = 0;

        int width = 0;
        int height = 0;
        bool configured = false;
        bool visible = false;

        std::vector<uint32_t> base_pixels;
        double timeout_seconds = 5.0;
        double fade_in_seconds = 0.16;
        double fade_duration_seconds = 0.35;
        double last_alpha = 0.0;
        std::chrono::steady_clock::time_point show_start_time;

        void init_wayland_globals();
        void destroy_surface();
        void destroy_buffers();
        bool allocate_buffers(int w, int h);
        bool render_toast(const NotificationPopupOptions &options);
        void commit_with_alpha(double alpha);
        struct wl_output* find_output_by_name(const std::string &name) const;
    };

    static void registry_global(void *data, struct wl_registry *registry, uint32_t name, const char *interface, uint32_t version) {
        auto *impl = static_cast<NotificationPopup::Impl*>(data);
        if(strcmp(interface, wl_compositor_interface.name) == 0) {
            impl->compositor = static_cast<struct wl_compositor*>(
                wl_registry_bind(registry, name, &wl_compositor_interface, std::min(version, 4u)));
        } else if(strcmp(interface, wl_shm_interface.name) == 0) {
            impl->shm = static_cast<struct wl_shm*>(
                wl_registry_bind(registry, name, &wl_shm_interface, 1));
        } else if(strcmp(interface, zwlr_layer_shell_v1_interface.name) == 0) {
            impl->layer_shell = static_cast<struct zwlr_layer_shell_v1*>(
                wl_registry_bind(registry, name, &zwlr_layer_shell_v1_interface, 1));
        } else if(strcmp(interface, wl_output_interface.name) == 0 && version >= 4) {
            PopupOutput out;
            out.wl_name = name;
            out.output = static_cast<struct wl_output*>(
                wl_registry_bind(registry, name, &wl_output_interface, 4));
            impl->outputs.push_back(std::move(out));
            wl_output_add_listener(impl->outputs.back().output, &output_listener, &impl->outputs.back());
        }
    }

    static void registry_global_remove(void *data, struct wl_registry*, uint32_t name) {
        auto *impl = static_cast<NotificationPopup::Impl*>(data);
        for(auto it = impl->outputs.begin(); it != impl->outputs.end(); ++it) {
            if(it->wl_name == name) {
                if(it->output)
                    wl_output_destroy(it->output);
                impl->outputs.erase(it);
                break;
            }
        }
    }

    static const struct wl_registry_listener registry_listener = {
        registry_global,
        registry_global_remove
    };

    static void layer_surface_configure(void *data, struct zwlr_layer_surface_v1 *layer_surface, uint32_t serial, uint32_t, uint32_t) {
        auto *impl = static_cast<NotificationPopup::Impl*>(data);
        zwlr_layer_surface_v1_ack_configure(layer_surface, serial);
        impl->configured = true;
        impl->commit_with_alpha(impl->last_alpha);
    }

    static void layer_surface_closed(void *data, struct zwlr_layer_surface_v1*) {
        auto *impl = static_cast<NotificationPopup::Impl*>(data);
        impl->destroy_surface();
    }

    static const struct zwlr_layer_surface_v1_listener layer_surface_listener = {
        layer_surface_configure,
        layer_surface_closed
    };

    void NotificationPopup::Impl::init_wayland_globals() {
        if(!display || registry)
            return;

        registry = wl_display_get_registry(display);
        wl_registry_add_listener(registry, &registry_listener, this);
        wl_display_roundtrip(display);
        if(!outputs.empty())
            wl_display_roundtrip(display);
    }

    struct wl_output* NotificationPopup::Impl::find_output_by_name(const std::string &name) const {
        if(name.empty())
            return nullptr;
        for(const PopupOutput &out : outputs) {
            if(!out.name.empty() && monitor_names_equal(out.name, name))
                return out.output;
        }
        return nullptr;
    }

    void NotificationPopup::Impl::destroy_buffers() {
        for(ShmBuffer &buf : buffers) {
            if(buf.buffer) {
                wl_buffer_destroy(buf.buffer);
                buf.buffer = nullptr;
            }
            if(buf.pool) {
                wl_shm_pool_destroy(buf.pool);
                buf.pool = nullptr;
            }
            if(buf.data && buf.size > 0) {
                munmap(buf.data, buf.size);
                buf.data = nullptr;
                buf.size = 0;
            }
            buf.busy = false;
        }
    }

    void NotificationPopup::Impl::destroy_surface() {
        if(layer_surface) {
            zwlr_layer_surface_v1_destroy(layer_surface);
            layer_surface = nullptr;
        }
        if(surface) {
            wl_surface_destroy(surface);
            surface = nullptr;
        }
        destroy_buffers();
        configured = false;
        visible = false;
        if(display)
            wl_display_flush(display);
    }

    bool NotificationPopup::Impl::allocate_buffers(int w, int h) {
        destroy_buffers();
        const size_t stride = static_cast<size_t>(w) * 4;
        const size_t size = stride * static_cast<size_t>(h);

        for(ShmBuffer &buf : buffers) {
            const int fd = memfd_create("sgsr-notification-popup", MFD_CLOEXEC);
            if(fd < 0) {
                destroy_buffers();
                return false;
            }
            if(ftruncate(fd, static_cast<off_t>(size)) < 0) {
                close(fd);
                destroy_buffers();
                return false;
            }
            void *data = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
            if(data == MAP_FAILED) {
                close(fd);
                destroy_buffers();
                return false;
            }

            buf.data = data;
            buf.size = size;
            buf.pool = wl_shm_create_pool(shm, fd, static_cast<int32_t>(size));
            close(fd);

            if(!buf.pool) {
                destroy_buffers();
                return false;
            }

            buf.buffer = wl_shm_pool_create_buffer(buf.pool, 0, w, h, static_cast<int32_t>(stride), WL_SHM_FORMAT_ARGB8888);
            if(!buf.buffer) {
                destroy_buffers();
                return false;
            }
            wl_buffer_add_listener(buf.buffer, &buffer_listener, &buf);
        }
        return true;
    }

    bool NotificationPopup::Impl::render_toast(const NotificationPopupOptions &options) {
        PangoFontMap *font_map = pango_ft2_font_map_new();
        if(!font_map)
            return false;
        pango_ft2_font_map_set_resolution(PANGO_FT2_FONT_MAP(font_map), 96.0, 96.0);

        PangoContext *pango_context = pango_font_map_create_context(font_map);
        if(!pango_context) {
            g_object_unref(font_map);
            return false;
        }

        std::string font_name = mgl::Text::get_default_font_name();
        if(font_name.empty())
            font_name = "Sans";

        const int max_text_width = 330;
        const int pad_x = 16;
        const int pad_y = 14;
        const int icon_size = 28;
        const int icon_gap = 14;
        const int accent_bar_width = 4;

        PangoLayout *title_layout = nullptr;
        PangoRectangle title_rect{};
        if(!options.title.empty()) {
            title_layout = pango_layout_new(pango_context);
            PangoFontDescription *title_desc = pango_font_description_from_string((font_name + " Bold 10.5").c_str());
            pango_layout_set_font_description(title_layout, title_desc);
            pango_font_description_free(title_desc);
            pango_layout_set_width(title_layout, max_text_width * PANGO_SCALE);
            pango_layout_set_wrap(title_layout, PANGO_WRAP_WORD_CHAR);
            pango_layout_set_text(title_layout, options.title.c_str(), -1);
            pango_layout_get_pixel_extents(title_layout, nullptr, &title_rect);
        }

        PangoLayout *msg_layout = pango_layout_new(pango_context);
        PangoFontDescription *msg_desc = pango_font_description_from_string((font_name + " 10").c_str());
        pango_layout_set_font_description(msg_layout, msg_desc);
        pango_font_description_free(msg_desc);
        pango_layout_set_width(msg_layout, max_text_width * PANGO_SCALE);
        pango_layout_set_wrap(msg_layout, PANGO_WRAP_WORD_CHAR);
        pango_layout_set_text(msg_layout, options.message.c_str(), -1);
        PangoRectangle msg_rect{};
        pango_layout_get_pixel_extents(msg_layout, nullptr, &msg_rect);

        mgl::Image icon_img;
        const bool has_icon = !options.icon_path.empty() && icon_img.load_from_file(options.icon_path.c_str());

        const int text_block_w = std::max(title_rect.width, msg_rect.width);
        const int title_gap = (title_layout && msg_rect.height > 0) ? 3 : 0;
        const int text_block_h = title_rect.height + title_gap + msg_rect.height;

        const int content_h = std::max(has_icon ? icon_size : 0, text_block_h);
        const int icon_area_w = has_icon ? (icon_size + icon_gap) : 0;

        width = std::clamp(pad_x * 2 + accent_bar_width + 6 + icon_area_w + text_block_w, 220, 440);
        height = std::max(56, pad_y * 2 + content_h);

        base_pixels.assign(static_cast<size_t>(width) * height, 0);

        const double radius = options.rounded_corners ? 10.0 : 0.0;
        const double cx = width * 0.5;
        const double cy = height * 0.5;
        const double hx = width * 0.5;
        const double hy = height * 0.5;

        // ShadowPlay-style dark, high-opacity card with subtle border.
        // Alpha is kept in the 240-245 range (0.94-0.96) so the card stays crisp
        // and readable instead of letting the desktop bleed through.
        const uint8_t card_r = 18, card_g = 20, card_b = 24, card_a = 242;
        const uint8_t border_r = 88, border_g = 94, border_b = 106, border_a = 215;

        for(int y = 0; y < height; ++y) {
            for(int x = 0; x < width; ++x) {
                const double dist = rounded_rect_sdf(x + 0.5, y + 0.5, cx, cy, hx, hy, radius);
                const double card_cov = std::clamp(0.5 - dist, 0.0, 1.0);
                if(card_cov <= 0.0)
                    continue;

                // Left accent stripe inside the rounded card
                const bool in_accent = (x < accent_bar_width + 2);
                uint8_t r = card_r, g = card_g, b = card_b;
                uint8_t a = clamp_u8(card_a * card_cov);

                if(in_accent) {
                    const double stripe_blend = std::clamp((accent_bar_width + 1.0 - x), 0.0, 1.0);
                    r = clamp_u8(card_r + (options.accent_color.r - card_r) * stripe_blend);
                    g = clamp_u8(card_g + (options.accent_color.g - card_g) * stripe_blend);
                    b = clamp_u8(card_b + (options.accent_color.b - card_b) * stripe_blend);
                }

                uint32_t px = pack_premul_argb(r, g, b, a);

                // Subtle 1px outer border
                if(dist > -1.25 && dist < 0.5) {
                    const double border_cov = std::clamp(1.0 - std::abs(dist + 0.35), 0.0, 1.0) * card_cov;
                    blend_pixel_premul(px, border_r, border_g, border_b, clamp_u8(border_a * border_cov));
                }

                base_pixels[static_cast<size_t>(y) * width + x] = px;
            }
        }

        const int content_x = pad_x + accent_bar_width;
        if(has_icon) {
            const int icon_y = (height - icon_size) / 2;
            // Keep the icon at full opacity; only its own shape/coverage may vary.
            const mgl::Color icon_tint(options.icon_color.r, options.icon_color.g, options.icon_color.b, 255);
            blit_image_bilinear(base_pixels, width, height, icon_img, content_x, icon_y, icon_size, icon_size, icon_tint, options.tint_icon);
        }

        const int text_x = content_x + icon_area_w;
        int text_y = (height - text_block_h) / 2;
        if(title_layout) {
            render_pango_layout_into_argb(base_pixels, width, height, title_layout, text_x, text_y, mgl::Color(245, 247, 250, 255));
            text_y += title_rect.height + title_gap;
            g_object_unref(title_layout);
        }
        render_pango_layout_into_argb(base_pixels, width, height, msg_layout, text_x, text_y, mgl::Color(215, 222, 232, 255));

        g_object_unref(msg_layout);
        g_object_unref(pango_context);
        g_object_unref(font_map);
        return true;
    }

    void NotificationPopup::Impl::commit_with_alpha(double alpha) {
        if(!surface || !configured || base_pixels.empty())
            return;

        alpha = std::clamp(alpha, 0.0, 1.0);
        ShmBuffer *buf = nullptr;
        for(int i = 0; i < num_buffers; ++i) {
            const int idx = (next_buffer + i) % num_buffers;
            if(!buffers[idx].busy && buffers[idx].buffer) {
                buf = &buffers[idx];
                next_buffer = (idx + 1) % num_buffers;
                break;
            }
        }
        if(!buf)
            return;

        uint32_t *dst = static_cast<uint32_t*>(buf->data);
        const size_t count = base_pixels.size();
        if(alpha >= 0.999) {
            memcpy(dst, base_pixels.data(), count * sizeof(uint32_t));
        } else {
            const uint32_t scale = static_cast<uint32_t>(alpha * 256.0 + 0.5);
            for(size_t i = 0; i < count; ++i) {
                const uint32_t p = base_pixels[i];
                const uint32_t a = (((p >> 24) & 0xFF) * scale) >> 8;
                const uint32_t r = (((p >> 16) & 0xFF) * scale) >> 8;
                const uint32_t g = (((p >> 8) & 0xFF) * scale) >> 8;
                const uint32_t b = ((p & 0xFF) * scale) >> 8;
                dst[i] = (a << 24) | (r << 16) | (g << 8) | b;
            }
        }

        buf->busy = true;
        wl_surface_attach(surface, buf->buffer, 0, 0);
        wl_surface_damage_buffer(surface, 0, 0, width, height);
        wl_surface_commit(surface);
        wl_display_flush(display);
        last_alpha = alpha;
    }

    NotificationPopup::NotificationPopup(struct wl_display *wayland_dpy) : impl(std::make_unique<Impl>()) {
        impl->display = wayland_dpy;
        impl->init_wayland_globals();
    }

    NotificationPopup::~NotificationPopup() {
        hide();
        for(PopupOutput &out : impl->outputs) {
            if(out.output)
                wl_output_destroy(out.output);
        }
        impl->outputs.clear();
        if(impl->layer_shell)
            zwlr_layer_shell_v1_destroy(impl->layer_shell);
        if(impl->shm)
            wl_shm_destroy(impl->shm);
        if(impl->compositor)
            wl_compositor_destroy(impl->compositor);
        if(impl->registry)
            wl_registry_destroy(impl->registry);
    }

    bool NotificationPopup::show(const NotificationPopupOptions &options) {
        fprintf(stderr, "Notification: %s%s%s\n",
            options.title.empty() ? "" : options.title.c_str(),
            options.title.empty() ? "" : ": ",
            options.message.c_str());

        if(!impl->display || !impl->compositor || !impl->shm || !impl->layer_shell)
            return false;

        impl->destroy_surface();

        if(!impl->render_toast(options))
            return false;

        if(!impl->allocate_buffers(impl->width, impl->height))
            return false;

        impl->surface = wl_compositor_create_surface(impl->compositor);
        if(!impl->surface) {
            impl->destroy_buffers();
            return false;
        }

        // Click-through empty input region so the toast never steals focus or mouse events
        struct wl_region *empty_region = wl_compositor_create_region(impl->compositor);
        if(empty_region) {
            wl_surface_set_input_region(impl->surface, empty_region);
            wl_region_destroy(empty_region);
        }

        struct wl_output *target_output = impl->find_output_by_name(options.monitor_name);
        impl->layer_surface = zwlr_layer_shell_v1_get_layer_surface(
            impl->layer_shell,
            impl->surface,
            target_output,
            ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY,
            "sgsr-notification"
        );
        if(!impl->layer_surface) {
            impl->destroy_surface();
            return false;
        }

        zwlr_layer_surface_v1_set_size(impl->layer_surface, static_cast<uint32_t>(impl->width), static_cast<uint32_t>(impl->height));
        zwlr_layer_surface_v1_set_anchor(impl->layer_surface, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
        zwlr_layer_surface_v1_set_margin(impl->layer_surface, 24, 24, 0, 0);
        zwlr_layer_surface_v1_set_exclusive_zone(impl->layer_surface, -1);
        zwlr_layer_surface_v1_set_keyboard_interactivity(impl->layer_surface, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
        zwlr_layer_surface_v1_add_listener(impl->layer_surface, &layer_surface_listener, impl.get());

        impl->timeout_seconds = std::max(0.5, options.timeout_seconds);
        // Start fully transparent so update() can fade the card in smoothly to 1.0.
        impl->last_alpha = 0.0;
        impl->show_start_time = std::chrono::steady_clock::now();
        impl->visible = true;

        wl_surface_commit(impl->surface);
        wl_display_roundtrip(impl->display);
        return true;
    }

    void NotificationPopup::hide() {
        if(impl->visible || impl->surface)
            impl->destroy_surface();
    }

    void NotificationPopup::update() {
        if(!impl->visible)
            return;

        const auto now = std::chrono::steady_clock::now();
        const double elapsed = std::chrono::duration<double>(now - impl->show_start_time).count();

        double alpha = 1.0;
        if(elapsed < impl->fade_in_seconds) {
            alpha = elapsed / impl->fade_in_seconds;
        } else if(elapsed >= impl->timeout_seconds) {
            const double fade_elapsed = elapsed - impl->timeout_seconds;
            if(fade_elapsed >= impl->fade_duration_seconds) {
                hide();
                return;
            }
            alpha = 1.0 - (fade_elapsed / impl->fade_duration_seconds);
        }
        // Otherwise the card is in its hold phase: alpha is exactly 1.0.

        alpha = std::clamp(alpha, 0.0, 1.0);
        // Commit the fully-opaque frame once the fade-in completes instead of
        // leaving the surface stuck at the last sub-1.0 fade frame.
        if(std::abs(alpha - impl->last_alpha) >= 0.001 || (alpha >= 0.999 && impl->last_alpha < 0.999))
            impl->commit_with_alpha(alpha);
    }

    bool NotificationPopup::is_visible() const {
        return impl->visible;
    }
}
