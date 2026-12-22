#include "SearchPaths.h"
#include "Config.h"
#include "Utils.h"
#include "Xdg.h"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <pwd.h>
#include <sstream>
#include <unistd.h>

namespace Kohiko
{
namespace fs = std::filesystem;
namespace
{
bool Under(const std::string& path, const std::string& base)
{
    return path == base || path.starts_with(base + "/");
}

std::string Decode(std::string path)
{
    for (auto [escaped, ch] : {std::pair{"\\040", ' '}, {"\\011", '\t'}, {"\\134", '\\'}})
        for (size_t pos = 0; (pos = path.find(escaped, pos)) != path.npos; ++pos)
            path.replace(pos, 4, 1, ch);
    return path;
}

std::string Normalize(fs::path path)
{
    path = path.lexically_normal();
    return path.filename().empty() && path != "/" ? path.parent_path().string() : path.string();
}
}

Mounts::Mounts()
{
    std::ifstream input("/proc/self/mountinfo");
    *this = Mounts(input);
}

Mounts::Mounts(std::istream& input)
{
    static const std::set<std::string> local{"ext2", "ext3",  "ext4",     "xfs",   "btrfs",
                                             "vfat", "exfat", "ntfs",     "ntfs3", "fuseblk",
                                             "f2fs", "zfs",   "bcachefs", "udf",   "iso9660"};
    std::string line;
    while (std::getline(input, line))
    {
        std::istringstream row(line);
        std::string token, root, path, type, source;
        if (!(row >> token >> token >> token >> root >> path)) continue;
        while (row >> token && token != "-")
        {
        }
        if (!(row >> type >> source)) continue;
        path = Decode(path);
        all.insert(path);
        if (!local.contains(type))
        {
            if (type != "tmpfs" && type != "overlay") unsafe.insert(path);
            continue;
        }
        if (root != "/" && type != "btrfs") continue;
        if (type == "fuseblk" && !source.starts_with("/dev/")) continue;
        if (path.starts_with("/mnt/") || path.starts_with("/media/") || path.starts_with("/run/media/"))
            personal.insert(path);
    }
}

bool Mounts::Local(const std::string& path) const
{
    auto dir = fs::path(path);
    while (dir.is_absolute())
    {
        if (all.contains(dir)) return !unsafe.contains(dir);
        if (dir == "/") break;
        dir = dir.parent_path();
    }
    return false;
}

SearchPaths SearchPaths::From(const Config& config)
{
    return {config.GetBool("launcher.file_search", true), config.GetBool("launcher.default_exclusions", true),
            config.GetString("launcher.search_directories"), config.GetString("launcher.excluded_directories"),
            config.GetString("launcher.disabled_volumes")};
}

fs::path SearchPaths::Cache()
{
    return Xdg::CacheDir() / "files-v1";
}

bool SearchPaths::Allowed(const fs::path& input)
{
    auto path = Normalize(input);
    if (!input.is_absolute() || path == "/" || path == "/home" || path == "/mnt" || path == "/media" ||
        path == "/run/media" || path == "/tmp")
        return false;
    for (auto base : {"/usr", "/etc", "/var", "/proc", "/sys", "/dev", "/boot", "/root", "/opt", "/bin", "/lib",
                      "/lib64", "/sbin", "/srv", "/snap", "/lost+found"})
        if (Under(path, base)) return false;
    if (Under(path, "/run") && !path.starts_with("/run/media/")) return false;
    return !Under(path, "/home") || Under(path, Normalize(Xdg::Home()));
}

std::vector<std::string> SearchPaths::Volumes()
{
    std::vector<std::string> result{Normalize(Xdg::Home())};
    // Disposable profiles must never discover the login user's storage.
    if (getenv("KOHIKO_NO_AUTO_VOLUMES")) return result;
    passwd entry{}, *user = nullptr;
    char buffer[16384];
    if (getpwuid_r(getuid(), &entry, buffer, sizeof(buffer), &user) || !user || result.front() != user->pw_dir)
        return result;
    for (auto& path : Mounts().personal)
    {
        if (path.starts_with("/run/media/") && !path.starts_with("/run/media/" + std::string(user->pw_name) + "/"))
            continue;
        if (Allowed(path) && access(path.c_str(), R_OK | X_OK) == 0) result.push_back(path);
    }
    return result;
}

std::vector<std::string> SearchPaths::Roots() const
{
    auto candidates = Volumes();
    for (auto& path : Utils::Split(extra, ';'))
        candidates.push_back(Normalize(Utils::Trim(path)));
    Mounts mounts;
    std::vector<std::string> roots;
    for (auto& path : candidates)
    {
        if (!enabled || !Allowed(path) || !mounts.Local(path) || Skip(path)) continue;
        std::error_code ec;
        if (fs::canonical(path, ec) != path || ec || !fs::is_directory(path, ec)) continue;
        if (std::find(roots.begin(), roots.end(), path) == roots.end()) roots.push_back(path);
    }
    return roots;
}

bool SearchPaths::Skip(const fs::path& path) const
{
    for (auto* list : {&excluded, &disabled})
        for (auto& part : Utils::Split(*list, ';'))
            if (!part.empty() && Under(path, Normalize(Utils::Trim(part)))) return true;
    if (!defaults) return false;
    static const std::set<std::string> noise{".git",
                                             ".svn",
                                             ".hg",
                                             "node_modules",
                                             "__pycache__",
                                             ".venv",
                                             "venv",
                                             ".tox",
                                             ".pytest_cache",
                                             ".mypy_cache",
                                             ".gradle",
                                             ".cargo-cache",
                                             ".npm",
                                             ".cache",
                                             ".Trash",
                                             "Trash",
                                             ".thumbnails",
                                             ".ccache",
                                             "CMakeFiles",
                                             "build",
                                             "target",
                                             "dist",
                                             "lost+found",
                                             ".pnpm-store",
                                             ".yarn",
                                             ".flatpak-builder",
                                             ".wine",
                                             ".steam",
                                             ".rustup",
                                             ".vscode-server",
                                             ".snapshots",
                                             "$RECYCLE.BIN",
                                             "System Volume Information"};
    auto name = path.filename().string();
    auto value = path.string();
    if (noise.contains(name) || name.starts_with(".Trash-") || name.starts_with("cmake-build-") ||
        name.starts_with(".~lock.") || name.ends_with("~") || name.ends_with(".tmp") || name.ends_with(".part") ||
        name.ends_with(".crdownload") || name.ends_with(".pyc") || name.ends_with(".o") || name.ends_with(".swp"))
        return true;
    for (auto tail : {"/.local/share/flatpak", "/.local/share/Trash", "/.local/share/Steam", "/.cargo/registry",
                      "/.local/share/containers", "/.config/Code/Cache", "/.var/app", "/.local/share/pnpm/store",
                      "/.local/share/baloo", "/.local/share/akonadi"})
        if (value.ends_with(tail)) return true;
    return false;
}
}
