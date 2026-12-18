#include "LauncherIcons.h"
#include "IconResolver.h"

#include <cairo.h>
#include <librsvg/rsvg.h>
#include <algorithm>
#include <cerrno>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/inotify.h>
#include <unistd.h>
#include <unordered_set>

namespace Kohiko
{
namespace
{
namespace fs = std::filesystem;
using Image = LauncherIcons::Image;

void Signal(int fd)
{
    if (fd >= 0)
        while (eventfd_write(fd, 1) < 0 && errno == EINTR) {}
}

void Drain(int fd)
{
    eventfd_t n;
    while (eventfd_read(fd, &n) < 0 && errno == EINTR) {}
}

// Track the specific theme directories consulted by IconResolver, including
// the first missing component of an overlay. Never walk the icon trees.
class Watches
{
    int fd = -1;
    std::unordered_set<std::string> seen, missing;
    std::unordered_map<int, std::unordered_set<std::string>> names;

public:
    ~Watches() { if (fd >= 0) close(fd); }
    int Fd() const { return fd; }
    void Reset()
    {
        if (fd >= 0) close(fd);
        fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
        seen.clear();
        missing.clear();
        names.clear();
    }
    void Watch(fs::path dir)
    {
        if (fd < 0 || !dir.is_absolute() || seen.size() >= 8192 || !seen.insert(dir).second) return;
        for (auto ancestor = dir; ancestor.has_relative_path(); ancestor = ancestor.parent_path())
            if (missing.contains(ancestor)) return;
        std::string wanted;
        while (!dir.empty())
        {
            int wd = inotify_add_watch(fd, dir.c_str(), IN_ONLYDIR | IN_CLOSE_WRITE | IN_CREATE |
                IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO | IN_DELETE_SELF | IN_MOVE_SELF | IN_ATTRIB);
            if (wd >= 0)
            {
                names[wd].insert(wanted);
                return;
            }
            if (dir == dir.root_path()) return;
            if (errno == ENOENT) missing.insert(dir);
            wanted = dir.filename();
            dir = dir.parent_path();
        }
    }
    bool Changed()
    {
        alignas(inotify_event) char data[8192];
        ssize_t n;
        while ((n = read(fd, data, sizeof(data))) > 0)
        {
            for (ssize_t i = 0; i < n; )
            {
                auto e = reinterpret_cast<const inotify_event*>(data + i);
                i += sizeof(*e) + e->len;
                if (!e->len) return true;
                std::string name(e->name);
                auto& match = names[e->wd];
                if (match.contains(name)) return true;
                if (match.contains("") && (name == "index.theme" || name == "settings.ini" ||
                    name.ends_with(".png") || name.ends_with(".svg") || name.ends_with(".xpm") ||
                    name.ends_with(".svgz"))) return true;
            }
        }
        return false;
    }
};

Image Decode(const std::string& path, int size)
{
    Image image(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, size, size), cairo_surface_destroy);
    std::unique_ptr<cairo_t, decltype(&cairo_destroy)> context(cairo_create(image.get()), cairo_destroy);
    auto cr = context.get();
    if (path.ends_with(".svg") || path.ends_with(".svgz"))
    {
        auto handle = rsvg_handle_new_from_file(path.c_str(), nullptr);
        if (!handle) return {};
        RsvgRectangle viewport{0, 0, double(size), double(size)};
        bool ok = rsvg_handle_render_document(handle, cr, &viewport, nullptr);
        g_object_unref(handle);
        if (!ok) return {};
    }
    else if (path.ends_with(".xpm"))
    {
        auto pixbuf = gdk_pixbuf_new_from_file_at_scale(path.c_str(), size, size, true, nullptr);
        if (!pixbuf) return {};
        int w = gdk_pixbuf_get_width(pixbuf), h = gdk_pixbuf_get_height(pixbuf);
        int channels = gdk_pixbuf_get_n_channels(pixbuf);
        for (int y = 0; y < h; ++y)
        {
            auto p = gdk_pixbuf_read_pixels(pixbuf) + y * gdk_pixbuf_get_rowstride(pixbuf);
            for (int x = 0; x < w; ++x, p += channels)
            {
                cairo_set_source_rgba(cr, p[0]/255., p[1]/255., p[2]/255., channels == 4 ? p[3]/255. : 1.);
                cairo_rectangle(cr, (size-w)/2 + x, (size-h)/2 + y, 1, 1);
                cairo_fill(cr);
            }
        }
        g_object_unref(pixbuf);
    }
    else
    {
        Image source(cairo_image_surface_create_from_png(path.c_str()), cairo_surface_destroy);
        int w = cairo_image_surface_get_width(source.get()), h = cairo_image_surface_get_height(source.get());
        if (cairo_surface_status(source.get()) || w <= 0 || h <= 0) return {};
        double scale = double(size) / std::max(w, h);
        cairo_translate(cr, (size - w * scale) / 2, (size - h * scale) / 2);
        cairo_scale(cr, scale, scale);
        cairo_set_source_surface(cr, source.get(), 0, 0);
        cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
        cairo_paint(cr);
    }
    if (cairo_status(cr)) return {};
    cairo_surface_flush(image.get());
    return image;
}
}

LauncherIcons::LauncherIcons()
    : m_ready(eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC)),
      m_work(eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC)) {}

LauncherIcons::~LauncherIcons()
{
    m_stop = true;
    Signal(m_work);
    if (m_worker.joinable()) m_worker.join();
    if (m_ready >= 0) close(m_ready);
    if (m_work >= 0) close(m_work);
}

void LauncherIcons::Notify() const { Signal(m_ready); }

bool LauncherIcons::Collect()
{
    Drain(m_ready);
    std::lock_guard lock(m_lock);
    if (!m_changed) return false;
    m_visible = std::move(m_result);
    m_changed = false;
    return true;
}

void LauncherIcons::Request(std::vector<std::string> names, int size)
{
    if (m_work < 0 || m_ready < 0) return;
    {
        std::lock_guard lock(m_lock);
        if (names == m_names && m_size == size) return;
        if (m_size != size) m_visible.clear();
        m_size = size;
        m_names = std::move(names);
        ++m_generation;
        m_changed = false;
    }
    if (!m_worker.joinable()) m_worker = std::thread(&LauncherIcons::Run, this);
    Signal(m_work);
}

void LauncherIcons::Invalidate()
{
    std::lock_guard lock(m_lock);
    m_reset = true;
    ++m_generation;
    Signal(m_work);
}

void LauncherIcons::Run()
{
    Watches watch;
    auto observe = [&](const fs::path& dir) { watch.Watch(dir); };
    IconResolver resolver("", observe);
    watch.Reset();
    struct Cached { Image image; unsigned used; };
    std::unordered_map<std::string, Cached> cache;
    unsigned age = 0;
    while (!m_stop)
    {
        pollfd fds[] = {{m_work, POLLIN, 0}, {watch.Fd(), POLLIN, 0}};
        if (poll(fds, 2, -1) < 0)
        {
            if (errno == EINTR) continue;
            break;
        }
        if (m_stop) break;
        bool reset = fds[1].revents && watch.Changed();
        if (!reset && !fds[0].revents) continue;
        Drain(m_work);
        std::unique_lock lock(m_lock);
        auto names = m_names;
        int size = m_size;
        unsigned generation = m_generation;
        reset |= m_reset;
        m_reset = false;
        lock.unlock();
        if (reset)
        {
            watch.Reset();
            resolver = IconResolver("", observe);
            cache.clear();
        }
        Batch batch;
        for (const auto& name : names)
        {
            if (m_stop) return;
            auto path = resolver.Resolve(name, size);
            if (path.empty()) continue;
            auto key = std::to_string(size) + ":" + path;
            if (!cache.contains(key))
            {
                if (cache.size() >= 128)
                    cache.erase(std::min_element(cache.begin(), cache.end(), [](auto& a, auto& b) {
                        return a.second.used < b.second.used;
                    }));
                std::error_code ec;
                auto target = fs::canonical(path, ec);
                if (!ec) watch.Watch(target.parent_path());
                cache.emplace(key, Cached{Decode(path, size), ++age});
                ++m_decodes;
            }
            auto& cached = cache.at(key);
            cached.used = ++age;
            if (cached.image) batch.emplace(name, cached.image);
        }
        lock.lock();
        if (generation != m_generation) continue;
        m_result = std::move(batch);
        m_changed = true;
        Notify();
    }
}
}
