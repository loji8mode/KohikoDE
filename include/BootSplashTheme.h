#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace Kohiko
{

struct BootSplashGlowSpec
{
    std::string image; // relative PNG path
    double width = 640.0;
    double height = 500.0;
    double orbitX = 0.0;
    double orbitY = 0.0;
    double phase = 0.0;
};

struct BootSplashTileSpec
{
    std::string image; // relative PNG path
    double x = 0.0;
    double y = 0.0;
    double width = 12.0;
    double height = 12.0;
};

struct BootSplashTheme
{
    static constexpr int kSchemaVersion = 1;
    static constexpr const char* kBuiltInId = "kohiko";

    // Hard security limits enforced during both validation and import.
    static constexpr std::size_t kMaxManifestBytes = 64 * 1024;
    static constexpr std::size_t kMaxTotalBytes = 16 * 1024 * 1024;
    static constexpr std::size_t kMaxFileCount = 80;
    static constexpr std::size_t kMaxFrames = 60;
    static constexpr std::size_t kMaxGlows = 4;
    static constexpr std::size_t kMaxTiles = 8;
    static constexpr std::uint32_t kMaxBgDimW = 3840;
    static constexpr std::uint32_t kMaxBgDimH = 2160;
    static constexpr std::uint32_t kMaxOverlayDimW = 1920;
    static constexpr std::uint32_t kMaxOverlayDimH = 1080;
    static constexpr std::uint32_t kMaxSpriteDim = 512;
    static constexpr std::uint64_t kMaxDecodedRgbaBytes = 64ULL * 1024 * 1024;

    int schemaVersion = 0;
    std::string id;
    std::string name;
    std::string author;
    std::string version;
    std::string description;

    // background
    std::string bgMode = "static"; // "static" | "ambient"
    std::string bgImage;
    std::string bgColor = "#101019";
    std::string bgScale = "cover"; // "cover" | "contain" | "stretch" | "center"
    int bgFps = 15;
    int bgPeriodMs = 9000;
    std::vector<BootSplashGlowSpec> glows;

    // wordmark
    std::string wordmarkImage;
    double wordmarkScale = 0.5;
    double wordmarkOffsetX = 0.0;
    double wordmarkOffsetY = 0.0;

    // animation
    std::string animMode = "none"; // "none" | "bsp_tiles" | "frames"
    int animFps = 30;
    int animPeriodMs = 2800;
    double minOpacity = 0.18;
    double maxOpacity = 1.0;
    double phaseStep = 1.5;
    double power = 1.5;
    std::vector<BootSplashTileSpec> tiles;
    std::vector<std::string> frames;
    double framesOffsetX = 0.0;
    double framesOffsetY = 30.0;
    double framesWidth = 48.0;
    double framesHeight = 48.0;

    // fallback / preview
    std::string previewImage;

    // Runtime metadata (not serialized inside theme.json)
    std::filesystem::path rootDir;
    bool builtIn = false;
};

struct BootSplashThemeEngine
{
    static bool IsValidThemeId(const std::string& id);
    static bool IsSafeRelativePath(const std::string& relPath);

    static bool LoadAndValidate(
        const std::filesystem::path& themeDir,
        bool builtIn,
        BootSplashTheme& outTheme,
        std::string& outError);

    static bool ImportTheme(
        const std::filesystem::path& sourcePath,
        const std::filesystem::path& userThemesDir,
        std::string& outId,
        std::string& outError);

    static bool RemoveUserTheme(
        const std::string& id,
        const std::filesystem::path& userThemesDir,
        std::string& outError);

    static std::vector<BootSplashTheme> ListInstalledThemes(
        const std::filesystem::path& builtInDir = {},
        const std::filesystem::path& userThemesDir = {});

    static std::filesystem::path FindBuiltInThemeDir();
    static std::filesystem::path UserThemesDir();
    static std::filesystem::path FindGuidePath();

    // Generates a trusted Plymouth script-module theme from validated declarative
    // data and copies only validated PNG assets (never user scripts).
    static bool GeneratePlymouthTheme(
        const BootSplashTheme& theme,
        const std::filesystem::path& outputDir,
        const std::string& plymouthName,
        std::string& outError);

    static bool CopyFileNoFollow(
        const std::filesystem::path& src,
        const std::filesystem::path& dst,
        std::uint32_t mode,
        std::string& outError);
};

} // namespace Kohiko
