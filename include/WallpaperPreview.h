#pragma once

#include "Types.h"

#include <cairo/cairo.h>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace Kohiko
{
struct WallpaperThumbnail
{
    int width = 0, height = 0;
    std::vector<std::uint32_t> pixels;
};

bool WallpaperImageName(const std::filesystem::path& path);
std::shared_ptr<WallpaperThumbnail> LoadWallpaperThumbnail(const std::string& path);
void PaintWallpaperThumbnail(cairo_t*, const Rect&, const WallpaperThumbnail&);
// Isolates uncommon Imlib2-only formats from the Settings thread's image context.
int WriteWallpaperThumbnail(const std::string& path);
}
