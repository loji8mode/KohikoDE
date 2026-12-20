#include "NotificationCenter.h"

#include "NotificationLayout.h"

namespace Kohiko
{

NotificationCenter::NotificationCenter()
{
}

NotificationCenter::~NotificationCenter()
{
}

bool NotificationCenter::Initialize(
    Display* display,
    int screen,
    ::Window root,
    const std::string& fontPattern,
    const UiTheme& theme, std::string title, std::string icon)
{
    m_display = display;
    m_screen = screen;
    m_root = root;
    m_theme = theme;
    m_title = std::move(title);
    m_icon = std::move(icon);

    const bool ready = m_font.Load(display, screen, fontPattern);
    m_heading.Load(display, screen, fontPattern + ":weight=semibold");
    if (ready)
    {
        std::vector<Rect> monitors;
        for (auto& entry : m_active)
        {
            entry.popup->SetTheme(theme);
            if (std::find(monitors.begin(), monitors.end(), entry.monitorGeometry) == monitors.end())
                monitors.push_back(entry.monitorGeometry);
        }
        for (const auto& monitor : monitors)
            FitMonitor(monitor);
    }
    return ready;
}

void NotificationCenter::Post(
    const std::string& text,
    const Rect& monitorGeometry,
    std::chrono::milliseconds lifetime)
{
    if (!m_display || !m_font.IsLoaded())
        return;

    if (static_cast<int>(m_active.size()) >= NotificationLayout::kMaxStacked)
        Remove(0, 4);

    auto popup = std::make_unique<NotificationPopup>();

    if (!popup->Create(m_display, m_screen, m_root, m_font, m_theme, m_title, m_icon))
        return;

    // Newest goes at the very bottom-right corner; whatever's already
    // active *on this same monitor* stacks above it - see
    // NotificationLayout::ComputeRect()'s own comment for why the
    // offset (not the monitor geometry itself) is what changes per
    // slot.
    int stackOffset = 0;

    int textWidth = m_font.TextWidth(text);
    int width = NotificationLayout::ComputeWidth(textWidth + NotificationLayout::kIconSlot);
    int height = NotificationLayout::ComputeHeight(m_font.Height());

    Rect rect = NotificationLayout::ComputeRect(monitorGeometry, width, height, stackOffset);

    auto expiresAt = std::chrono::steady_clock::now() + lifetime;

    popup->Show(text, Point{rect.x, rect.y}, expiresAt);

    m_active.push_back(Entry{std::move(popup), monitorGeometry, 0, {}, {}});
    FitMonitor(monitorGeometry);
}

bool NotificationCenter::PostDesktop(std::uint32_t id, DesktopNotification data, const Rect& monitor,
                                     std::chrono::milliseconds lifetime, Closed closed, Action action)
{
    if (!m_display || !m_font.IsLoaded()) return false;
    auto popup = std::make_unique<NotificationPopup>();
    if (!popup->Create(m_display, m_screen, m_root, m_font, m_theme)) return false;
    auto existing = std::find_if(m_active.begin(), m_active.end(),
        [id](const Entry& entry) { return id != 0 && entry.id == id; });
    if (existing != m_active.end())
    {
        auto previous = existing->monitorGeometry;
        m_active.erase(existing);
        RestackMonitor(previous);
    }
    if (int(m_active.size()) >= NotificationLayout::kMaxStacked) Remove(0, 4);
    const auto expiry = lifetime.count() > 0 ? std::chrono::steady_clock::now() + lifetime
                                            : std::chrono::steady_clock::time_point::max();
    popup->ShowDesktop(std::move(data), monitor, m_heading.IsLoaded() ? m_heading : m_font, expiry);
    m_active.push_back({std::move(popup), monitor, id, std::move(closed), std::move(action)});
    FitMonitor(monitor);
    return true;
}

void NotificationCenter::FitMonitor(const Rect& monitor)
{
    const int budget = monitor.height - 2 * NotificationLayout::kMargin;
    int used = -NotificationLayout::kGap;
    for (std::size_t i = m_active.size(); i > 0;)
    {
        --i;
        if (m_active[i].monitorGeometry != monitor) continue;
        const int needed = used + m_active[i].popup->Height() + NotificationLayout::kGap;
        if (used >= 0 && needed > budget) Remove(i, 4);
        else used = needed;
    }
    RestackMonitor(monitor);
}

void NotificationCenter::Remove(std::size_t index, unsigned reason)
{
    auto monitor = m_active[index].monitorGeometry;
    auto closed = std::move(m_active[index].closed);
    m_active.erase(m_active.begin() + static_cast<std::ptrdiff_t>(index));
    RestackMonitor(monitor);
    if (closed) closed(reason);
}

bool NotificationCenter::Close(std::uint32_t id, unsigned reason)
{
    if (!id) return false;
    for (std::size_t i = 0; i < m_active.size(); ++i)
    {
        if (m_active[i].id != id) continue;
        Remove(i, reason);
        return true;
    }
    return false;
}

void NotificationCenter::ClearOrdinary()
{
    for (std::size_t i = m_active.size(); i > 0; --i)
        Remove(i - 1, 4);
}

bool NotificationCenter::HandleClick(const XButtonEvent& event)
{
    for (std::size_t i = 0; i < m_active.size(); ++i)
    {
        auto& entry = m_active[i];
        if (entry.popup->WindowId() != event.window) continue;
        if (event.button == Button1)
        {
            auto key = entry.popup->Click({event.x, event.y});
            if (key)
            {
                if (!key->empty() && entry.action) entry.action(*key);
                Remove(i, 2);
            }
        }
        return true;
    }
    return false;
}

std::chrono::steady_clock::time_point NotificationCenter::NextExpiry() const
{
    auto next = std::chrono::steady_clock::time_point::max();
    for (const auto& entry : m_active) next = std::min(next, entry.popup->ExpiresAt());
    return next;
}

void NotificationCenter::Tick()
{
    const auto now = std::chrono::steady_clock::now();
    for (std::size_t i = m_active.size(); i > 0; --i)
        if (now >= m_active[i - 1].popup->ExpiresAt()) Remove(i - 1, 1);
}

void NotificationCenter::HandleExpose(::Window window)
{
    for (auto& entry : m_active)
    {
        if (entry.popup->WindowId() == window)
        {
            entry.popup->HandleExpose();
            return;
        }
    }
}

bool NotificationCenter::HasActive() const
{
    return !m_active.empty();
}

std::size_t NotificationCenter::ActiveCount() const
{
    return m_active.size();
}

bool NotificationCenter::OwnsWindow(::Window window) const
{
    for (auto& entry : m_active)
        if (entry.popup->WindowId() == window)
            return true;

    return false;
}

void NotificationCenter::RestackMonitor(const Rect& monitorGeometry)
{
    int offset = 0;

    for (auto it = m_active.rbegin(); it != m_active.rend(); ++it)
    {
        auto& entry = *it;
        if (!(entry.monitorGeometry == monitorGeometry))
            continue;

        Rect rect = NotificationLayout::ComputeRect(
            monitorGeometry, entry.popup->Width(), entry.popup->Height(), offset);

        entry.popup->MoveTo(Point{rect.x, rect.y});

        offset += entry.popup->Height() + NotificationLayout::kGap;
    }
}

}
