#include "UiIconCache.h"

#include <algorithm>

namespace Kohiko
{

UiIconCache::UiIconCache(Display* display, Visual* visual, Colormap colormap, Window contextDrawable)
    : m_display(display)
    , m_visual(visual)
    , m_colormap(colormap)
    , m_contextDrawable(contextDrawable)
    , m_depth(24)
    , m_surfaceCache(128)
{
    Window rootReturn;
    int xReturn, yReturn;
    unsigned int widthReturn, heightReturn, borderWidthReturn, depthReturn;

    if (XGetGeometry(m_display, m_contextDrawable, &rootReturn, &xReturn, &yReturn,
            &widthReturn, &heightReturn, &borderWidthReturn, &depthReturn))
    {
        m_depth = static_cast<int>(depthReturn);
    }
}

UiIconCache::~UiIconCache()
{
    for (auto& [key, icon] : m_cache) FreeIcon(icon);
}

void UiIconCache::FreeIcon(CachedIcon& icon)
{
    if (icon.pixmap != None) XFreePixmap(m_display, icon.pixmap);
    if (icon.mask != None) XFreePixmap(m_display, icon.mask);
}

void UiIconCache::Invalidate()
{
    for (auto& [key, icon] : m_cache) FreeIcon(icon);
    m_cache.clear();
    m_surfaceCache.Invalidate();
}

std::shared_ptr<cairo_surface_t> UiIconCache::GetSurface(
    const std::string& iconName,
    int size,
    std::uint32_t symbolicColorRgb)
{
    return m_surfaceCache.Get(iconName, size, symbolicColorRgb);
}

bool UiIconCache::Draw(
    cairo_t* cr,
    const std::string& iconName,
    const Rect& target,
    std::uint32_t symbolicColorRgb)
{
    return m_surfaceCache.Draw(cr, iconName, target, symbolicColorRgb);
}

bool UiIconCache::Get(const std::string& iconName, int size, Pixmap& outPixmap, Pixmap& outMask)
{
    std::string key = iconName + ":" + std::to_string(size);

    auto it = m_cache.find(key);
    if (it != m_cache.end())
    {
        it->second.used = ++m_used;
        outPixmap = it->second.pixmap;
        outMask = it->second.mask;
        return outPixmap != None;
    }

    if (m_cache.size() >= 96)
    {
        auto oldest = std::min_element(m_cache.begin(), m_cache.end(),
            [](const auto& first, const auto& second) { return first.second.used < second.second.used; });
        FreeIcon(oldest->second);
        m_cache.erase(oldest);
    }

    auto surface = m_surfaceCache.Get(iconName, size);
    if (!surface)
    {
        m_cache[key] = {None, None, ++m_used};
        return false;
    }

    Pixmap pixmap = None, mask = None;
    if (!SurfaceToPixmaps(m_display, m_visual, m_depth, m_contextDrawable,
                          surface.get(), pixmap, mask))
    {
        m_cache[key] = {None, None, ++m_used};
        return false;
    }

    m_cache[key] = {pixmap, mask, ++m_used};
    outPixmap = pixmap;
    outMask = mask;
    return pixmap != None;
}

} // namespace Kohiko
