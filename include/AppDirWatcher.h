#pragma once

#include <map>
#include <filesystem>

namespace Kohiko
{
// Recursive inotify watches share the X11 event loop. For an absent
// application root watch the nearest ancestor until it materializes.
class AppDirWatcher
{
public:
    AppDirWatcher() = default;
    ~AppDirWatcher();
    AppDirWatcher(const AppDirWatcher&) = delete;
    AppDirWatcher& operator=(const AppDirWatcher&) = delete;
    void Initialize();
    bool Available() const;
    int Fd() const;
    bool Poll();

private:
    int m_inotifyFd = -1;
    std::map<int, std::filesystem::path> m_watches;
};
}
