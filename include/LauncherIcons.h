#pragma once

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

struct _cairo_surface;

namespace Kohiko
{
// The worker handles image I/O and CPU rasterization. Only the UI thread
// paints these immutable, premultiplied images onto an X drawable.
class LauncherIcons
{
public:
    using Image = std::shared_ptr<_cairo_surface>;
    using Batch = std::unordered_map<std::string, Image>;

    LauncherIcons();
    ~LauncherIcons();
    int Fd() const { return m_ready; }
    void Notify() const;
    bool Collect();
    void Request(std::vector<std::string> names, int size);
    void Invalidate();
    const Batch& Visible() const { return m_visible; }
    unsigned Decodes() const { return m_decodes.load(); }

private:
    void Run();
    int m_ready, m_work;
    std::thread m_worker;
    std::mutex m_lock;
    std::atomic<bool> m_stop{false};
    std::atomic<unsigned> m_decodes{0};
    std::vector<std::string> m_names;
    int m_size = 0;
    bool m_reset = false, m_changed = false;
    unsigned m_generation = 0;
    Batch m_result, m_visible;
};
}
