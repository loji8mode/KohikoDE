#pragma once

#include "IconResolver.h"
#include "Types.h"

#include <X11/Xlib.h>
#include <cairo.h>

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace Kohiko
{

// Returns true when an icon name or path denotes a freedesktop symbolic icon
// (suffix "-symbolic" before any image extension). Full-color app icons are
// never tinted.
bool IsSymbolicIconName(const std::string& iconNameOrPath);

// Decodes an image file (.svg, .svgz, .png, .xpm, or gdk-pixbuf-supported
// raster format) into a centered, aspect-ratio-preserving ARGB32 Cairo surface
// of size x size pixels. When `symbolicTint` is true, non-transparent pixels
// are recolored to `tintRgb` (0xRRGGBB). Returns nullptr on missing/corrupt input.
std::shared_ptr<cairo_surface_t> DecodeIconFileToSurface(
    const std::string& path,
    int size,
    bool symbolicTint = false,
    std::uint32_t tintRgb = 0xE6EAF5);

// Converts an ARGB32 Cairo image surface into an X11 Pixmap + optional 1-bit
// clip mask (None if fully opaque) for legacy XCopyArea callers.
bool SurfaceToPixmaps(
    Display* display,
    Visual* visual,
    int depth,
    Drawable drawable,
    cairo_surface_t* surface,
    Pixmap& outPixmap,
    Pixmap& outMask);

// Shared, bounded LRU cache of decoded Cairo ARGB32 icon surfaces backed by
// IconResolver. Safe for reuse across Launcher, Settings, Notifications,
// native dialogs, and desktop apps. Zero polling; call Invalidate() on theme
// reloads or pass the current symbolic tint color.
class IconSurfaceCache
{
public:
    explicit IconSurfaceCache(std::size_t maxEntries = 128, std::string theme = "");

    std::size_t Capacity() const { return m_maxEntries; }
    std::size_t Size() const { return m_entries.size(); }

    void SetTheme(const std::string& theme);
    void Invalidate();

    IconResolver& Resolver() { return m_resolver; }

    std::shared_ptr<cairo_surface_t> Get(
        const std::string& iconNameOrPath,
        int size,
        std::uint32_t symbolicColorRgb = 0xE6EAF5);

    bool Draw(
        cairo_t* cr,
        const std::string& iconNameOrPath,
        const Rect& target,
        std::uint32_t symbolicColorRgb = 0xE6EAF5);

private:
    struct Entry
    {
        std::shared_ptr<cairo_surface_t> surface;
        std::uint64_t used = 0;
    };

    void EvictIfNeeded();

    std::size_t m_maxEntries;
    std::string m_theme;
    IconResolver m_resolver;
    std::unordered_map<std::string, Entry> m_entries;
    std::uint64_t m_used = 0;
};

// Resolves a KohikoDE or freedesktop icon name (also checking installed/repo
// hicolor SVG assets), decodes the requested sizes, and publishes EWMH
// `_NET_WM_ICON` on `window`. Returns false if no icon could be resolved.
bool SetWindowIconFromName(
    Display* display,
    Window window,
    const std::string& iconNameOrPath,
    const std::vector<int>& sizes = {16, 32, 48});

} // namespace Kohiko
