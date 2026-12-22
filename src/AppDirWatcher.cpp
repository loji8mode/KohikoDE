#include "AppDirWatcher.h"
#include "Xdg.h"

#include <sys/inotify.h>
#include <unistd.h>

namespace Kohiko
{
namespace fs = std::filesystem;

AppDirWatcher::~AppDirWatcher()
{
    if (Available()) close(m_inotifyFd);
}

void AppDirWatcher::Initialize()
{
    int fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (fd < 0) return;
    std::map<int, fs::path> watches;
    auto watch = [&](const fs::path& path) {
        int wd = inotify_add_watch(fd, path.c_str(), IN_CREATE | IN_DELETE | IN_MOVED_FROM |
            IN_MOVED_TO | IN_CLOSE_WRITE | IN_DELETE_SELF | IN_MOVE_SELF | IN_ATTRIB | IN_ONLYDIR);
        if (wd >= 0) watches[wd] = path;
    };
    for (auto dir : Xdg::ApplicationDirs())
    {
        std::error_code ec;
        if (!fs::is_directory(dir, ec))
        {
            while (dir.has_relative_path() && !fs::is_directory(dir, ec))
                dir = dir.parent_path();
            watch(dir);
            continue;
        }
        watch(dir);
        for (fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end;
             !ec && it != end; it.increment(ec))
            if (it->is_directory(ec)) watch(it->path());
    }
    if (Available()) close(m_inotifyFd);
    m_inotifyFd = fd;
    m_watches = std::move(watches);
}

bool AppDirWatcher::Available() const { return m_inotifyFd >= 0; }
int AppDirWatcher::Fd() const { return m_inotifyFd; }

bool AppDirWatcher::Poll()
{
    if (!Available()) return false;
    bool changed = false, rearm = false;
    alignas(inotify_event) char buffer[8192];
    auto roots = Xdg::ApplicationDirs();
    for (;;)
    {
        auto n = read(m_inotifyFd, buffer, sizeof(buffer));
        if (n <= 0) break;
        for (ssize_t pos = 0; pos < n; )
        {
            auto* event = reinterpret_cast<const inotify_event*>(buffer + pos);
            pos += sizeof(inotify_event) + event->len;
            if (event->mask & (IN_Q_OVERFLOW | IN_IGNORED | IN_DELETE_SELF | IN_MOVE_SELF))
                rearm = true;
            if (!event->len || !m_watches.contains(event->wd)) continue;
            auto path = m_watches.at(event->wd) / event->name;
            for (auto& root : roots)
            {
                bool inside = path.string().starts_with(root.string() + "/");
                if ((event->mask & IN_ISDIR) && (inside || path == root ||
                    root.string().starts_with(path.string() + "/"))) rearm = true;
                if (inside && path.extension() == ".desktop") changed = true;
            }
        }
    }
    if (rearm) Initialize();
    return changed || rearm;
}
}
