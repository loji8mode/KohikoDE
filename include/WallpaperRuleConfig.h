#pragma once

#include <optional>
#include <string>
#include <vector>

namespace Kohiko
{
struct WallpaperOverride
{
    std::string target, path, mode;
    std::vector<std::string> additional;
};

std::optional<WallpaperOverride> ParseWallpaperOverride(const std::string& line);
std::string SerializeWallpaperOverride(const WallpaperOverride& rule);
}
