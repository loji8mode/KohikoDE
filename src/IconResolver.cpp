#include "IconResolver.h"
#include "IniFile.h"
#include "Xdg.h"

#include <algorithm>
#include <charconv>
#include <cstdlib>

namespace Kohiko
{
namespace fs = std::filesystem;

static std::string FindFile(const fs::path& base, const std::string& name)
{
    for (auto ext : {".png", ".svg", ".svgz", ".xpm"})
    {
        auto file = base / (name + ext);
        std::error_code ec;
        if (fs::is_regular_file(file, ec)) return file.string();
    }
    return {};
}

IconResolver::IconResolver(std::string theme, Watch watch)
    : m_theme(std::move(theme)), m_watch(std::move(watch)), m_roots(Xdg::IconThemeDirs())
{
}

void IconResolver::Initialize()
{
    if (m_theme.empty())
    {
        auto config = std::getenv("XDG_CONFIG_HOME");
        fs::path base = config && *config == '/' ? fs::path(config) : Xdg::Home() / ".config";
        if (m_watch) m_watch(base / "gtk-3.0");
        IniFile settings;
        if (settings.Load(base / "gtk-3.0/settings.ini"))
            m_theme = settings.Get("Settings", "gtk-icon-theme-name");
    }
    Load(m_theme);
    Load("hicolor");
}

void IconResolver::Load(const std::string& name)
{
    if (name.empty() || name == "." || name == ".." || name.find('/') != name.npos ||
        (m_visited.size() >= 32 && name != "hicolor") ||
        std::find(m_visited.begin(), m_visited.end(), name) != m_visited.end()) return;
    m_visited.push_back(name);

    // The first index describes the theme in every prefix. Flatpak and
    // local exports frequently contain just images and no index.theme.
    IniFile index;
    bool loaded = false;
    for (auto& root : m_roots)
    {
        if (m_watch) m_watch(root / name);
        if (!loaded) loaded = index.Load(root / name / "index.theme");
    }
    if (!loaded) return;
    auto dirs = index.GetList("Icon Theme", "Directories", ',');
    for (auto& dir : index.GetList("Icon Theme", "ScaledDirectories", ','))
        if (std::find(dirs.begin(), dirs.end(), dir) == dirs.end()) dirs.push_back(dir);
    if (dirs.empty())
        for (auto& group : index.Groups())
            if (group != "Icon Theme") dirs.push_back(group);

    auto& theme = m_chain.emplace_back();
    for (auto& dir : dirs)
    {
        if (dir.empty() || dir.front() == '/' || dir.find("..") != dir.npos) continue;
        Directory entry{};
        for (auto& root : m_roots)
        {
            auto path = root / name / dir;
            if (m_watch) m_watch(path);
            std::error_code ec;
            if (fs::is_directory(path, ec)) entry.locations.push_back(path);
        }
        if (entry.locations.empty()) continue;
        auto number = [&](const char* key, int fallback) {
            auto text = index.Get(dir, key);
            int n;
            auto end = text.data() + text.size();
            auto [p, err] = std::from_chars(text.data(), end, n);
            return err == std::errc{} && p == end && n >= 0 && n <= 16384 ? n : fallback;
        };
        int scale = std::clamp(number("Scale", 1), 1, 16);
        int size = number("Size", 48);
        auto type = index.Get(dir, "Type", "Threshold");
        int threshold = type == "Threshold" ? number("Threshold", 2) : 0;
        entry.low = scale * (type == "Scalable" ? number("MinSize", size) : size - threshold);
        entry.high = scale * (type == "Scalable" ? number("MaxSize", size) : size + threshold);
        theme.push_back(std::move(entry));
    }
    for (auto& parent : index.GetList("Icon Theme", "Inherits", ',')) Load(parent);
}

std::string IconResolver::Search(const std::string& name, int size) const
{
    // Finish one theme before considering inherited icons at any size.
    for (const auto& theme : m_chain)
    {
        int distance = 1000000;
        std::string best;
        for (int pass = 0; pass < 2; ++pass)
        {
            for (const auto& dir : theme)
            {
                int delta = std::max({0, dir.low - size, size - dir.high});
                if ((pass == 0) != (delta == 0) || delta >= distance) continue;
                for (const auto& path : dir.locations)
                {
                    auto file = FindFile(path, name);
                    if (file.empty()) continue;
                    if (!delta) return file;
                    best = std::move(file);
                    distance = delta;
                    break;
                }
            }
        }
        if (!best.empty()) return best;
    }
    for (const auto& root : m_roots)
    {
        for (auto path : {root, root.parent_path() / "pixmaps"})
        {
            if (m_watch) m_watch(path);
            if (auto file = FindFile(path, name); !file.empty()) return file;
        }
    }
    return FindFile(Xdg::PixmapsDir(), name);
}

std::string IconResolver::Resolve(const std::string& iconName, int pixelSize)
{
    if (iconName.empty()) return {};
    if (iconName.front() == '/')
    {
        std::error_code ec;
        if (m_watch) m_watch(fs::path(iconName).parent_path());
        return fs::is_regular_file(iconName, ec) ? iconName : "";
    }
    if (iconName.find('/') != std::string::npos) return {};
    pixelSize = std::clamp(pixelSize, 1, 4096);
    auto key = std::to_string(pixelSize) + ":" + iconName;
    if (auto it = m_cache.find(key); it != m_cache.end()) return it->second;
    if (m_visited.empty()) Initialize();
    auto name = iconName;
    if (name.ends_with(".png") || name.ends_with(".svg") || name.ends_with(".xpm"))
        name.resize(name.size() - 4);
    else if (name.ends_with(".svgz"))
        name.resize(name.size() - 5);
    auto result = Search(name, pixelSize);
    if (result.empty() && !name.ends_with("-symbolic"))
        result = Search(name + "-symbolic", pixelSize);
    if (m_cache.size() >= 1024) m_cache.clear();
    m_cache.emplace(key, result);
    return result;
}
}
