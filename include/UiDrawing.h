#pragma once

#include "Types.h"
#include "UiIconAssets.h"
#include <X11/Xlib.h>
#include <X11/extensions/shape.h>
#include <cairo-xlib.h>
#include <librsvg/rsvg.h>
#include <algorithm>
#include <cstdio>
#include <cmath>
#include <list>
#include <string>
#include <string_view>

namespace Kohiko
{
// The X11 UI thread shares a Cairo target for the duration of each paint.
// The backing drawable stays owned by its window, and Xft continues to
// use the same pixmap and font settings.
class UiPaintFrame
{
public:
    UiPaintFrame(Display* display, Drawable target, Visual* visual, int width, int height)
        : m_target(target), m_previous(s_current)
    {
        m_surface = cairo_xlib_surface_create(display, target, visual, width, height);
        m_context = cairo_create(m_surface);
        s_current = this;
    }

    ~UiPaintFrame()
    {
        s_current = m_previous;
        cairo_destroy(m_context);
        cairo_surface_destroy(m_surface);
    }

    UiPaintFrame(const UiPaintFrame&) = delete;
    UiPaintFrame& operator=(const UiPaintFrame&) = delete;

    static cairo_t* Context(Drawable d)
    {
        return s_current && s_current->m_target == d ? s_current->m_context : nullptr;
    }

    static void Clip(Drawable d, const Rect* rect)
    {
        if (auto* cr = Context(d))
        {
            cairo_reset_clip(cr);
            if (rect)
            {
                cairo_rectangle(cr, rect->x, rect->y, rect->width, rect->height);
                cairo_clip(cr);
            }
        }
    }

private:
    Drawable m_target;
    UiPaintFrame* m_previous;
    cairo_surface_t* m_surface;
    cairo_t* m_context;
    inline static thread_local UiPaintFrame* s_current = nullptr;
};

inline void UiColor(cairo_t* cr, unsigned color)
{
    cairo_set_source_rgb(cr, ((color >> 16) & 255) / 255.0,
                         ((color >> 8) & 255) / 255.0, (color & 255) / 255.0);
}

inline void UiRoundedPath(cairo_t* cr, Rect r, double radius)
{
    const double rad = std::clamp(radius, 0.0, std::min(r.width, r.height) / 2.0);
    if (rad == 0)
    {
        cairo_rectangle(cr, r.x, r.y, r.width, r.height);
        return;
    }
    constexpr double quarter = 1.5707963267948966;
    cairo_new_sub_path(cr);
    cairo_arc(cr, r.Right() - rad, r.y + rad, rad, -quarter, 0);
    cairo_arc(cr, r.Right() - rad, r.Bottom() - rad, rad, 0, quarter);
    cairo_arc(cr, r.x + rad, r.Bottom() - rad, rad, quarter, 2 * quarter);
    cairo_arc(cr, r.x + rad, r.y + rad, rad, 2 * quarter, 3 * quarter);
    cairo_close_path(cr);
}

// X11 without a compositor can expose a shaped window, with Cairo
// providing coverage for the inside edge on the native backing surface.
inline void UiShapeWindow(Display* display, Window window, int width, int height, int radius)
{
    radius = std::min({radius, width / 2, height / 2, 24});
    int event, error;
    if (radius < 1 || !XShapeQueryExtension(display, &event, &error)) return;
    XRectangle rows[49];
    auto row = [width](int y, int h, int inset) {
        return XRectangle{short(inset), short(y), static_cast<unsigned short>(width - 2 * inset),
                          static_cast<unsigned short>(h)};
    };
    for (int y = 0; y < radius; ++y)
    {
        double dy = radius - y - .5;
        const int inset = std::max(0, int(std::round(radius - std::sqrt(radius * radius - dy * dy))));
        rows[y] = row(y, 1, inset);
        rows[2 * radius - y] = row(height - y - 1, 1, inset);
    }
    rows[radius] = row(radius, height - 2 * radius, 0);
    XShapeCombineRectangles(display, window, ShapeBounding, 0, 0, rows, radius * 2 + 1, ShapeSet, YXBanded);
}

inline void UiRound(Display* d, Drawable target, GC gc, Rect r, unsigned color, int radius = 7)
{
    if (r.width <= 0 || r.height <= 0) return;
    if (auto* cr = UiPaintFrame::Context(target); cr && radius > 0)
    {
        UiColor(cr, color);
        UiRoundedPath(cr, r, radius);
        cairo_fill(cr);
        cairo_surface_flush(cairo_get_target(cr));
    }
    else
    {
        XSetForeground(d, gc, color);
        XFillRectangle(d, target, gc, r.x, r.y, r.width, r.height);
    }
}

inline std::string_view UiIconName(std::string_view name)
{
    constexpr std::pair<std::string_view, std::string_view> aliases[] = {
        {"audio-card", "speaker"}, {"audio-headphones", "headphones"},
        {"audio-headset", "headset"}, {"audio-x-generic", "speaker"},
        {"audio-input-microphone", "mic"}, {"audio-volume-high", "volume-2"},
        {"audio-volume-muted", "volume-x"}, {"network-wired", "ethernet-port"},
        {"network-wireless", "wifi"}, {"network-wireless-signal-weak", "wifi-low"},
        {"network-wireless-signal-ok", "wifi-high"}, {"network-vpn", "shield-check"},
        {"network-lock", "lock"}, {"input-keyboard", "keyboard"}, {"input-mouse", "mouse"},
        {"edit-find", "search"}, {"view-refresh", "rotate-cw"}, {"emblem-ok", "check"},
        {"go-next", "chevron-right"}, {"go-previous", "chevron-left"}, {"list-add", "plus"},
        {"window-close", "x"}, {"edit-delete", "trash"}, {"user-home", "house"},
        {"drive-harddisk", "hard-drive"}, {"display", "monitor"},
        {"preferences-desktop-theme", "palette"}, {"text-x-generic", "file-text"},
        {"preferences-system-notifications", "bell"},
    };
    for (auto [alias, icon] : aliases)
        if (alias == name) return icon;
    for (auto icon : UiIconAssets::Icons)
        if (icon.name == name) return icon.name;
    if (name.find("battery") != name.npos) return "battery-medium";
    if (name.find("mouse") != name.npos) return "mouse";
    if (name.find("keyboard") != name.npos) return "keyboard";
    if (name.find("headset") != name.npos) return "headset";
    if (name.find("headphone") != name.npos) return "headphones";
    if (name.find("bluetooth") != name.npos) return "bluetooth";
    if (name.find("folder") != name.npos) return "folder";
    if (name.starts_with("network-wireless-")) return "wifi";
    if (name.starts_with("dialog-")) return "info";
    if (name.starts_with("text-") || name.find("pdf") != name.npos) return "file-text";
    return {};
}

inline cairo_surface_t* UiIconSurface(std::string_view name, int pixels, unsigned color)
{
    struct Image
    {
        std::string_view name;
        int pixels;
        unsigned color;
        cairo_surface_t* surface;
        ~Image() { cairo_surface_destroy(surface); }
    };
    // A physical size encodes the requested logical size at the current
    // scale. Cache only premultiplied pixels, independent of any X server.
    static thread_local std::list<Image> images;
    auto hit = std::find_if(images.begin(), images.end(), [&](const Image& image) {
        return image.name == name && image.pixels == pixels && image.color == color;
    });
    if (hit != images.end())
    {
        images.splice(images.begin(), images, hit);
        return hit->surface;
    }

    const auto asset = std::find_if(std::begin(UiIconAssets::Icons), std::end(UiIconAssets::Icons),
                                    [name](auto icon) { return icon.name == name; });
    if (asset == std::end(UiIconAssets::Icons)) return nullptr;
    char hex[8];
    std::snprintf(hex, sizeof(hex), "#%06x", color & 0xffffff);
    std::string svg(asset->svg);
    const auto pos = svg.find("currentColor");
    if (pos != svg.npos) svg.replace(pos, sizeof("currentColor") - 1, hex);
    auto* handle = rsvg_handle_new_from_data(reinterpret_cast<const guint8*>(svg.data()), svg.size(), nullptr);
    if (!handle) return nullptr;
    auto* image = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, pixels, pixels);
    auto* cr = cairo_create(image);
    RsvgRectangle viewport{0, 0, double(pixels), double(pixels)};
    const bool rendered = rsvg_handle_render_document(handle, cr, &viewport, nullptr);
    cairo_destroy(cr);
    g_object_unref(handle);
    if (!rendered || cairo_surface_status(image) != CAIRO_STATUS_SUCCESS)
    {
        cairo_surface_destroy(image);
        return nullptr;
    }
    images.emplace_front(name, pixels, color, image);
    if (images.size() > 128) images.pop_back();
    return image;
}

inline void UiSymbol(Display*, Drawable target, GC, Rect r, std::string_view name, unsigned color)
{
    const int size = std::min(r.width, r.height);
    auto* cr = UiPaintFrame::Context(target);
    if (!cr || size < 1) return;
    auto icon = UiIconName(name);
    auto* surface = UiIconSurface(icon.empty() ? "app-window" : icon, std::min(size, 96), color);
    if (!surface) return;
    cairo_save(cr);
    cairo_translate(cr, r.x + (r.width - size) / 2.0, r.y + (r.height - size) / 2.0);
    const double scale = double(size) / cairo_image_surface_get_width(surface);
    cairo_scale(cr, scale, scale);
    cairo_set_source_surface(cr, surface, 0, 0);
    cairo_rectangle(cr, 0, 0, cairo_image_surface_get_width(surface), cairo_image_surface_get_height(surface));
    cairo_fill(cr);
    cairo_restore(cr);
    cairo_surface_flush(cairo_get_target(cr));
}
}
