#pragma once
#include <filesystem>
#include <set>
#include <string>
#include <vector>

namespace Kohiko
{
class Config;

struct SearchPaths
{
    bool enabled = true, defaults = true;
    std::string extra, excluded, disabled;
    static SearchPaths From(const Config& config);
    bool operator==(const SearchPaths&) const = default;
    static bool Allowed(const std::filesystem::path& path);
    static std::vector<std::string> Volumes();
    static std::filesystem::path Cache();
    std::vector<std::string> Roots() const;
    bool Skip(const std::filesystem::path& path) const;
};

// Mount points are boundaries even when the same filesystem is bind-mounted.
struct Mounts
{
    std::set<std::string> all, personal, unsafe;
    explicit Mounts(std::istream& input);
    Mounts();
    bool Local(const std::string& path) const;
};
}
