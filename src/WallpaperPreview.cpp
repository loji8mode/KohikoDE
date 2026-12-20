#include "WallpaperPreview.h"

#include "Utils.h"

#include <Imlib2.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <gio/gio.h>
#include <iostream>
#include <sys/types.h>
#include <unistd.h>

namespace Kohiko
{
namespace
{
constexpr int limit = 480;
constexpr std::uint64_t pixelLimit = 100'000'000;
constexpr std::uint64_t fileLimit = 256 * 1024 * 1024;

bool Available(const std::string& path)
{
    std::error_code error;
    return std::filesystem::is_regular_file(path, error) && !error &&
           std::filesystem::file_size(path, error) <= fileLimit && !error;
}

std::uint32_t Pixel(unsigned red, unsigned green, unsigned blue, unsigned alpha)
{
    return (alpha << 24) | ((red * alpha + 127) / 255 << 16) |
           ((green * alpha + 127) / 255 << 8) | (blue * alpha + 127) / 255;
}

bool ValidSize(int width, int height)
{
    return width > 0 && height > 0 && std::uint64_t(width) * height <= pixelLimit;
}

std::shared_ptr<WallpaperThumbnail> NativeFallback(const std::string& path)
{
    auto binary = std::filesystem::path("/proc/self/exe");
    std::array<const gchar*, 4> args{binary.c_str(), "--wallpaper-preview", path.c_str(), nullptr};
    // GSubprocess exposes GBytes, including the zero bytes in ARGB pixels.
    auto* child = g_subprocess_newv(args.data(), GSubprocessFlags(G_SUBPROCESS_FLAGS_STDOUT_PIPE |
             G_SUBPROCESS_FLAGS_STDERR_SILENCE), nullptr);
    if (!child) return {};
    GBytes* data = nullptr;
    const auto ok = g_subprocess_communicate(child, nullptr, nullptr, &data, nullptr, nullptr) &&
                    g_subprocess_get_successful(child);
    g_object_unref(child);
    std::unique_ptr<GBytes, decltype(&g_bytes_unref)> bytes(data, g_bytes_unref);
    if (!ok || !bytes) return {};
    gsize size = 0;
    auto* raw = static_cast<const unsigned char*>(g_bytes_get_data(bytes.get(), &size));
    std::array<int, 2> dimensions{};
    if (size < sizeof(dimensions)) return {};
    std::memcpy(dimensions.data(), raw, sizeof(dimensions));
    auto [width, height] = dimensions;
    if (width < 1 || height < 1 || width > limit || height > limit ||
        size != sizeof(dimensions) + std::size_t(width) * height * sizeof(std::uint32_t)) return {};
    auto thumbnail = std::make_shared<WallpaperThumbnail>();
    thumbnail->width = width;
    thumbnail->height = height;
    thumbnail->pixels.resize(std::size_t(width) * height);
    std::memcpy(thumbnail->pixels.data(), raw + sizeof(dimensions), size - sizeof(dimensions));
    return thumbnail;
}
}

bool WallpaperImageName(const std::filesystem::path& path)
{
    static constexpr std::array<std::string_view, 37> extensions{
        ".png", ".jpg", ".jpeg", ".jpe", ".gif", ".bmp", ".tiff", ".tif", ".webp", ".avif",
        ".heic", ".heif", ".ico", ".svg", ".svgz", ".jxl", ".qoi", ".pnm", ".ppm", ".pgm",
        ".pbm", ".tga", ".ps", ".eps", ".jp2", ".j2k", ".xpm", ".xbm", ".ff", ".argb",
        ".ani", ".lbm", ".ilbm", ".gz", ".xz", ".bz2", ".icns"};
    auto name = Utils::Lower(path.extension().string());
    return std::find(extensions.begin(), extensions.end(), name) != extensions.end();
}

std::shared_ptr<WallpaperThumbnail> LoadWallpaperThumbnail(const std::string& path)
{
    if (!Available(path)) return {};
    int width = 0, height = 0;
    auto* format = gdk_pixbuf_get_file_info(path.c_str(), &width, &height);
    if (!format) return NativeFallback(path);
    if (!ValidSize(width, height)) return {};
    auto* raw = gdk_pixbuf_new_from_file_at_scale(path.c_str(), std::min(limit, width), std::min(limit, height), TRUE, nullptr);
    if (!raw) return NativeFallback(path);
    std::unique_ptr<GdkPixbuf, decltype(&g_object_unref)> image(raw, g_object_unref);
    auto thumbnail = std::make_shared<WallpaperThumbnail>();
    thumbnail->width = gdk_pixbuf_get_width(raw);
    thumbnail->height = gdk_pixbuf_get_height(raw);
    const auto channels = gdk_pixbuf_get_n_channels(raw);
    const auto* data = gdk_pixbuf_read_pixels(raw);
    thumbnail->pixels.reserve(static_cast<std::size_t>(thumbnail->width) * thumbnail->height);
    for (int y = 0; y < thumbnail->height; ++y)
    {
        auto* p = data + y * gdk_pixbuf_get_rowstride(raw);
        for (int x = 0; x < thumbnail->width; ++x, p += channels)
            thumbnail->pixels.push_back(Pixel(p[0], p[1], p[2], channels == 4 ? p[3] : 255));
    }
    return thumbnail;
}

int WriteWallpaperThumbnail(const std::string& path)
{
    if (!Available(path)) return 1;
    auto image = imlib_load_image_without_cache(path.c_str());
    if (!image) return 1;
    imlib_context_set_image(image);
    const int width = imlib_image_get_width(), height = imlib_image_get_height();
    if (!ValidSize(width, height))
    {
        imlib_free_image_and_decache();
        return 1;
    }
    const double scale = std::min({1.0, double(limit) / width, double(limit) / height});
    std::array<int, 2> dimensions{std::max(1, int(width * scale)), std::max(1, int(height * scale))};
    auto scaled = imlib_create_cropped_scaled_image(0, 0, width, height, dimensions[0], dimensions[1]);
    imlib_free_image_and_decache();
    if (!scaled) return 1;
    imlib_context_set_image(scaled);
    const auto* pixels = imlib_image_get_data_for_reading_only();
    if (pixels)
    {
        const bool alpha = imlib_image_has_alpha();
        std::vector<std::uint32_t> data;
        const auto count = static_cast<std::size_t>(dimensions[0]) * dimensions[1];
        data.reserve(count);
        for (std::size_t i = 0; i < count; ++i)
            data.push_back(Pixel((pixels[i] >> 16) & 255, (pixels[i] >> 8) & 255, pixels[i] & 255,
                                 alpha ? pixels[i] >> 24 : 255));
        std::cout.write(reinterpret_cast<const char*>(dimensions.data()), sizeof(dimensions));
        std::cout.write(reinterpret_cast<const char*>(data.data()), data.size() * sizeof(std::uint32_t));
    }
    imlib_free_image_and_decache();
    return pixels && std::cout ? 0 : 1;
}

void PaintWallpaperThumbnail(cairo_t* cr, const Rect& rect, const WallpaperThumbnail& image)
{
    if (!cr || image.width <= 0 || image.height <= 0 || rect.width <= 0 || rect.height <= 0) return;
    const auto scale = std::min(double(rect.width) / image.width, double(rect.height) / image.height);
    auto* surface = cairo_image_surface_create_for_data(
        reinterpret_cast<unsigned char*>(const_cast<std::uint32_t*>(image.pixels.data())), CAIRO_FORMAT_ARGB32,
        image.width, image.height, image.width * sizeof(std::uint32_t));
    cairo_save(cr);
    cairo_translate(cr, rect.x + (rect.width - scale * image.width) / 2,
                        rect.y + (rect.height - scale * image.height) / 2);
    cairo_scale(cr, scale, scale);
    cairo_set_source_surface(cr, surface, 0, 0);
    cairo_rectangle(cr, 0, 0, image.width, image.height);
    cairo_fill(cr);
    cairo_restore(cr);
    cairo_surface_destroy(surface);
    cairo_surface_flush(cairo_get_target(cr));
}
}
