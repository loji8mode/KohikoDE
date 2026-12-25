#include "IconSurfaceCache.h"

#include "Utils.h"

#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <cairo-xlib.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <librsvg/rsvg.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <vector>

namespace Kohiko
{
namespace
{
namespace fs = std::filesystem;

std::string StripExt(const std::string& name)
{
    for (std::string_view ext : {".svgz", ".svg", ".png", ".xpm", ".jpg", ".jpeg", ".webp"})
    {
        if (name.size() > ext.size() &&
            Utils::Lower(name.substr(name.size() - ext.size())) == ext)
        {
            return name.substr(0, name.size() - ext.size());
        }
    }
    return name;
}

std::string ResolveAssetIconPath(IconResolver& resolver, const std::string& nameOrPath, int size)
{
    if (nameOrPath.empty()) return {};
    if (nameOrPath.front() == '/')
    {
        std::error_code ec;
        return fs::is_regular_file(nameOrPath, ec) ? nameOrPath : std::string{};
    }
    if (std::string resolved = resolver.Resolve(nameOrPath, size); !resolved.empty())
        return resolved;

    // Fallback search for KohikoDE's own installed/repo SVGs when running
    // directly from a build directory or non-standard PREFIX.
    std::error_code ec;
    fs::path exeDir = fs::read_symlink("/proc/self/exe", ec).parent_path();
    const std::string stem = StripExt(nameOrPath);
    const std::vector<fs::path> candidates = {
        exeDir / "assets/icons" / (stem + ".svg"),
        exeDir.parent_path() / "share/icons/hicolor/scalable/apps" / (stem + ".svg"),
        fs::path("/usr/share/icons/hicolor/scalable/apps") / (stem + ".svg"),
        fs::path("/usr/local/share/icons/hicolor/scalable/apps") / (stem + ".svg"),
        fs::path("/usr/share/pixmaps") / (stem + ".svg"),
    };
    for (const auto& c : candidates)
    {
        if (!c.empty() && fs::is_regular_file(c, ec))
            return c.string();
    }
    return {};
}

std::shared_ptr<cairo_surface_t> OwnSurface(cairo_surface_t* s)
{
    return {s, cairo_surface_destroy};
}

} // namespace

bool IsSymbolicIconName(const std::string& iconNameOrPath)
{
    if (iconNameOrPath.empty()) return false;
    auto slash = iconNameOrPath.find_last_of('/');
    std::string base = slash == std::string::npos ? iconNameOrPath : iconNameOrPath.substr(slash + 1);
    std::string stem = Utils::Lower(StripExt(base));
    return stem.ends_with("-symbolic");
}

std::shared_ptr<cairo_surface_t> DecodeIconFileToSurface(
    const std::string& path,
    int size,
    bool symbolicTint,
    std::uint32_t tintRgb)
{
    if (path.empty() || size <= 0) return {};
    size = std::clamp(size, 1, 512);

    std::error_code ec;
    if (!fs::is_regular_file(path, ec)) return {};

    auto image = OwnSurface(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, size, size));
    if (cairo_surface_status(image.get()) != CAIRO_STATUS_SUCCESS) return {};

    std::unique_ptr<cairo_t, decltype(&cairo_destroy)> ctx(cairo_create(image.get()), cairo_destroy);
    cairo_t* cr = ctx.get();

    const std::string lower = Utils::Lower(path);
    if (lower.ends_with(".svg") || lower.ends_with(".svgz"))
    {
        RsvgHandle* handle = rsvg_handle_new_from_file(path.c_str(), nullptr);
        if (!handle) return {};
        // Preserve intrinsic aspect ratio when declared by the SVG.
        gboolean hasW = FALSE, hasH = FALSE, hasVB = FALSE;
        RsvgLength rw{}, rh{};
        RsvgRectangle vb{};
        rsvg_handle_get_intrinsic_dimensions(handle, &hasW, &rw, &hasH, &rh, &hasVB, &vb);
        RsvgRectangle viewport{0, 0, double(size), double(size)};
        if (hasVB && vb.width > 0 && vb.height > 0)
        {
            const double scale = double(size) / std::max(vb.width, vb.height);
            const double dw = vb.width * scale;
            const double dh = vb.height * scale;
            viewport = {(size - dw) / 2.0, (size - dh) / 2.0, dw, dh};
        }
        else if (hasW && hasH && rw.length > 0 && rh.length > 0 && rw.unit == rh.unit)
        {
            const double scale = double(size) / std::max(rw.length, rh.length);
            const double dw = rw.length * scale;
            const double dh = rh.length * scale;
            viewport = {(size - dw) / 2.0, (size - dh) / 2.0, dw, dh};
        }
        bool ok = rsvg_handle_render_document(handle, cr, &viewport, nullptr);
        g_object_unref(handle);
        if (!ok) return {};
    }
    else if (lower.ends_with(".png"))
    {
        auto src = OwnSurface(cairo_image_surface_create_from_png(path.c_str()));
        if (cairo_surface_status(src.get()) != CAIRO_STATUS_SUCCESS) return {};
        int w = cairo_image_surface_get_width(src.get());
        int h = cairo_image_surface_get_height(src.get());
        if (w <= 0 || h <= 0) return {};
        double scale = double(size) / std::max(w, h);
        cairo_translate(cr, (size - w * scale) / 2.0, (size - h * scale) / 2.0);
        cairo_scale(cr, scale, scale);
        cairo_set_source_surface(cr, src.get(), 0, 0);
        cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
        cairo_paint(cr);
    }
    else
    {
        // XPM and any other gdk-pixbuf-supported raster format, preserving aspect
        // ratio and full 8-bit alpha via direct premultiplied ARGB32 copy.
        GdkPixbuf* pixbuf = gdk_pixbuf_new_from_file_at_scale(path.c_str(), size, size, TRUE, nullptr);
        if (!pixbuf) return {};
        int w = gdk_pixbuf_get_width(pixbuf);
        int h = gdk_pixbuf_get_height(pixbuf);
        int channels = gdk_pixbuf_get_n_channels(pixbuf);
        int srcStride = gdk_pixbuf_get_rowstride(pixbuf);
        const guchar* srcPixels = gdk_pixbuf_read_pixels(pixbuf);

        cairo_surface_flush(image.get());
        unsigned char* dstBase = cairo_image_surface_get_data(image.get());
        int dstStride = cairo_image_surface_get_stride(image.get());
        int offX = (size - w) / 2;
        int offY = (size - h) / 2;

        for (int y = 0; y < h; ++y)
        {
            if (offY + y < 0 || offY + y >= size) continue;
            const guchar* sp = srcPixels + y * srcStride;
            auto* dp = reinterpret_cast<std::uint32_t*>(dstBase + (offY + y) * dstStride);
            for (int x = 0; x < w; ++x, sp += channels)
            {
                if (offX + x < 0 || offX + x >= size) continue;
                std::uint32_t a = channels >= 4 ? sp[3] : 255;
                std::uint32_t r = (sp[0] * a + 127) / 255;
                std::uint32_t g = (sp[1] * a + 127) / 255;
                std::uint32_t b = (sp[2] * a + 127) / 255;
                dp[offX + x] = (a << 24) | (r << 16) | (g << 8) | b;
            }
        }
        cairo_surface_mark_dirty(image.get());
        g_object_unref(pixbuf);
    }

    if (cairo_status(cr) != CAIRO_STATUS_SUCCESS) return {};

    if (symbolicTint)
    {
        const double r = ((tintRgb >> 16) & 0xFF) / 255.0;
        const double g = ((tintRgb >> 8) & 0xFF) / 255.0;
        const double b = (tintRgb & 0xFF) / 255.0;
        cairo_set_operator(cr, CAIRO_OPERATOR_IN);
        cairo_set_source_rgba(cr, r, g, b, 1.0);
        cairo_paint(cr);
        cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
    }

    cairo_surface_flush(image.get());
    return image;
}

bool SurfaceToPixmaps(
    Display* display,
    Visual* visual,
    int depth,
    Drawable drawable,
    cairo_surface_t* surface,
    Pixmap& outPixmap,
    Pixmap& outMask)
{
    if (!display || !visual || !surface || cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS)
        return false;
    const int width = cairo_image_surface_get_width(surface);
    const int height = cairo_image_surface_get_height(surface);
    if (width <= 0 || height <= 0) return false;

    cairo_surface_flush(surface);
    const unsigned char* data = cairo_image_surface_get_data(surface);
    const int stride = cairo_image_surface_get_stride(surface);

    Pixmap pixmap = XCreatePixmap(display, drawable, static_cast<unsigned int>(width),
                                  static_cast<unsigned int>(height), static_cast<unsigned int>(depth));
    if (pixmap == None) return false;

    cairo_surface_t* xSurf = cairo_xlib_surface_create(display, pixmap, visual, width, height);
    cairo_t* cr = cairo_create(xSurf);
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_set_source_rgba(cr, 0, 0, 0, 0);
    cairo_paint(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
    cairo_set_source_surface(cr, surface, 0, 0);
    cairo_paint(cr);
    cairo_destroy(cr);
    cairo_surface_flush(xSurf);
    cairo_surface_destroy(xSurf);

    // Build 1-bit mask only if the image actually contains transparent pixels.
    bool hasAlpha = false;
    for (int y = 0; y < height && !hasAlpha; ++y)
    {
        const auto* row = reinterpret_cast<const std::uint32_t*>(data + y * stride);
        for (int x = 0; x < width; ++x)
        {
            if (((row[x] >> 24) & 0xFF) < 128) { hasAlpha = true; break; }
        }
    }

    Pixmap mask = None;
    if (hasAlpha)
    {
        mask = XCreatePixmap(display, drawable, static_cast<unsigned int>(width),
                             static_cast<unsigned int>(height), 1);
        if (mask != None)
        {
            const int maskStride = (width + 7) / 8;
            std::vector<char> bits(static_cast<std::size_t>(maskStride * height), 0);
            for (int y = 0; y < height; ++y)
            {
                const auto* row = reinterpret_cast<const std::uint32_t*>(data + y * stride);
                for (int x = 0; x < width; ++x)
                {
                    if (((row[x] >> 24) & 0xFF) >= 128)
                        bits[static_cast<std::size_t>(y * maskStride + (x / 8))] |= static_cast<char>(1 << (x % 8));
                }
            }
            XImage* img = XCreateImage(display, visual, 1, XYBitmap, 0, bits.data(),
                                       static_cast<unsigned int>(width), static_cast<unsigned int>(height),
                                       8, maskStride);
            if (img)
            {
                img->byte_order = LSBFirst;
                img->bitmap_bit_order = LSBFirst;
                GC mgc = XCreateGC(display, mask, 0, nullptr);
                XPutImage(display, mask, mgc, img, 0, 0, 0, 0,
                          static_cast<unsigned int>(width), static_cast<unsigned int>(height));
                XFreeGC(display, mgc);
                img->data = nullptr;
                XDestroyImage(img);
            }
            else
            {
                XFreePixmap(display, mask);
                mask = None;
            }
        }
    }

    outPixmap = pixmap;
    outMask = mask;
    return true;
}

IconSurfaceCache::IconSurfaceCache(std::size_t maxEntries, std::string theme)
    : m_maxEntries(std::max<std::size_t>(1, maxEntries))
    , m_theme(std::move(theme))
    , m_resolver(m_theme)
{
}

void IconSurfaceCache::SetTheme(const std::string& theme)
{
    if (m_theme == theme) return;
    m_theme = theme;
    Invalidate();
}

void IconSurfaceCache::Invalidate()
{
    m_entries.clear();
    m_resolver = IconResolver(m_theme);
}

void IconSurfaceCache::EvictIfNeeded()
{
    while (m_entries.size() >= m_maxEntries)
    {
        auto oldest = std::min_element(m_entries.begin(), m_entries.end(),
            [](const auto& a, const auto& b) { return a.second.used < b.second.used; });
        if (oldest == m_entries.end()) break;
        m_entries.erase(oldest);
    }
}

std::shared_ptr<cairo_surface_t> IconSurfaceCache::Get(
    const std::string& iconNameOrPath,
    int size,
    std::uint32_t symbolicColorRgb)
{
    if (iconNameOrPath.empty() || size <= 0) return {};
    const bool tint = IsSymbolicIconName(iconNameOrPath);
    const std::string key = iconNameOrPath + ":" + std::to_string(size) +
                            (tint ? (":" + std::to_string(symbolicColorRgb & 0xFFFFFF)) : "");
    if (auto it = m_entries.find(key); it != m_entries.end())
    {
        it->second.used = ++m_used;
        return it->second.surface;
    }

    EvictIfNeeded();
    const std::string path = ResolveAssetIconPath(m_resolver, iconNameOrPath, size);
    std::shared_ptr<cairo_surface_t> surface;
    if (!path.empty())
    {
        const bool pathSymbolic = tint || IsSymbolicIconName(path);
        surface = DecodeIconFileToSurface(path, size, pathSymbolic, symbolicColorRgb);
    }
    m_entries.emplace(key, Entry{surface, ++m_used});
    return surface;
}

bool IconSurfaceCache::Draw(
    cairo_t* cr,
    const std::string& iconNameOrPath,
    const Rect& target,
    std::uint32_t symbolicColorRgb)
{
    if (!cr || target.width <= 0 || target.height <= 0) return false;
    const int size = std::min(target.width, target.height);
    auto surface = Get(iconNameOrPath, size, symbolicColorRgb);
    if (!surface) return false;
    const int dx = target.x + (target.width - size) / 2;
    const int dy = target.y + (target.height - size) / 2;
    cairo_save(cr);
    cairo_set_source_surface(cr, surface.get(), dx, dy);
    cairo_paint(cr);
    cairo_surface_flush(cairo_get_target(cr));
    cairo_restore(cr);
    return true;
}

bool SetWindowIconFromName(
    Display* display,
    Window window,
    const std::string& iconNameOrPath,
    const std::vector<int>& sizes)
{
    if (!display || window == None || iconNameOrPath.empty() || sizes.empty())
        return false;
    IconResolver resolver;
    std::vector<unsigned long> data;

    for (int sz : sizes)
    {
        if (sz <= 0 || sz > 256) continue;
        std::string path = ResolveAssetIconPath(resolver, iconNameOrPath, sz);
        if (path.empty()) continue;
        auto surface = DecodeIconFileToSurface(path, sz, false, 0);
        if (!surface) continue;
        cairo_surface_flush(surface.get());
        const unsigned char* base = cairo_image_surface_get_data(surface.get());
        const int stride = cairo_image_surface_get_stride(surface.get());

        data.push_back(static_cast<unsigned long>(sz));
        data.push_back(static_cast<unsigned long>(sz));
        for (int y = 0; y < sz; ++y)
        {
            const auto* row = reinterpret_cast<const std::uint32_t*>(base + y * stride);
            for (int x = 0; x < sz; ++x)
            {
                std::uint32_t px = row[x];
                std::uint32_t a = (px >> 24) & 0xFF;
                std::uint32_t r = (px >> 16) & 0xFF;
                std::uint32_t g = (px >> 8) & 0xFF;
                std::uint32_t b = px & 0xFF;
                // Convert premultiplied Cairo ARGB32 to unpremultiplied EWMH ARGB.
                if (a > 0 && a < 255)
                {
                    r = std::min<std::uint32_t>(255, (r * 255 + a / 2) / a);
                    g = std::min<std::uint32_t>(255, (g * 255 + a / 2) / a);
                    b = std::min<std::uint32_t>(255, (b * 255 + a / 2) / a);
                }
                data.push_back(static_cast<unsigned long>((a << 24) | (r << 16) | (g << 8) | b));
            }
        }
    }

    if (data.empty()) return false;
    Atom netWmIcon = XInternAtom(display, "_NET_WM_ICON", False);
    XChangeProperty(display, window, netWmIcon, XA_CARDINAL, 32, PropModeReplace,
                    reinterpret_cast<const unsigned char*>(data.data()),
                    static_cast<int>(data.size()));
    return true;
}

} // namespace Kohiko
