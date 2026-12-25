#pragma once

#include "IconSurfaceCache.h"
#include "Types.h"

#include <X11/Xlib.h>
#include <cairo.h>

#include <cstdint>
#include <map>
#include <memory>
#include <string>

namespace Kohiko
{

// X11-facing wrapper around the shared IconSurfaceCache. Preserves the
// legacy Pixmap+mask Get() API for XCopyArea callers while adding direct
// Cairo ARGB32 Draw()/GetSurface() and zero-polling Invalidate() for theme
// reloads. All decoding flows through DecodeIconFileToSurface().
class UiIconCache
{
public:

    UiIconCache(Display* display, Visual* visual, Colormap colormap, Window contextDrawable);
    ~UiIconCache();

    UiIconCache(const UiIconCache&) = delete;
    UiIconCache& operator=(const UiIconCache&) = delete;

    void Invalidate();
    IconResolver& Resolver() { return m_surfaceCache.Resolver(); }

    std::shared_ptr<cairo_surface_t> GetSurface(
        const std::string& iconName,
        int size,
        std::uint32_t symbolicColorRgb = 0xE6EAF5);

    bool Draw(
        cairo_t* cr,
        const std::string& iconName,
        const Rect& target,
        std::uint32_t symbolicColorRgb = 0xE6EAF5);

    bool Get(const std::string& iconName, int size, Pixmap& outPixmap, Pixmap& outMask);

private:

    Display* m_display;
    Visual* m_visual;
    Colormap m_colormap;
    Window m_contextDrawable;
    int m_depth;

    IconSurfaceCache m_surfaceCache;

    struct CachedIcon
    {
        Pixmap pixmap = None;
        Pixmap mask = None;
        std::uint64_t used = 0;
    };
    void FreeIcon(CachedIcon& icon);
    std::uint64_t m_used = 0;

    std::map<std::string, CachedIcon> m_cache; // key: iconName + ":" + size
};

} // namespace Kohiko
