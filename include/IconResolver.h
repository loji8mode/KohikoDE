#pragma once
#include <filesystem>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace Kohiko
{
// X11-free snapshot. Supply a directory observer to track the lookup
// dependencies and construct a new snapshot after filesystem changes.
class IconResolver
{
public:
    using Watch = std::function<void(const std::filesystem::path&)>;
    explicit IconResolver(std::string theme = "", Watch watch = {});
    std::string Resolve(const std::string& name, int pixelSize = 48);

private:
    struct Directory
    {
        int low, high;
        std::vector<std::filesystem::path> locations;
    };
    void Load(const std::string& name);
    void Initialize();
    std::string Search(const std::string& name, int size) const;

    std::string m_theme;
    Watch m_watch;
    std::vector<std::filesystem::path> m_roots;
    std::vector<std::string> m_visited;
    std::vector<std::vector<Directory>> m_chain;
    std::unordered_map<std::string, std::string> m_cache;
};
}
