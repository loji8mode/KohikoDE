#include "NotificationCenter.h"

#include <algorithm>
#include <iterator>

namespace Kohiko
{
namespace
{
constexpr std::size_t kMaxRetained = 32;
}

NotificationCenter::NotificationCenter() = default;
NotificationCenter::~NotificationCenter() = default;

bool NotificationCenter::Initialize(Display* display, int screen, ::Window root,
    const std::string& fontPattern, const UiTheme& theme, std::string title, std::string icon)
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
        for (auto& entry : m_entries)
        {
            if (entry.popup)
                entry.popup->SetTheme(theme);
            if (entry.displayed && std::find(monitors.begin(), monitors.end(), entry.monitor) == monitors.end())
                monitors.push_back(entry.monitor);
        }
        if (!m_locked)
            for (const auto& monitor : monitors)
                FitMonitor(monitor);
    }
    return ready;
}

void NotificationCenter::Post(const std::string& text, const Rect& monitor,
                               std::chrono::milliseconds lifetime, std::string title, std::string icon,
                               std::shared_ptr<cairo_surface_t> badge, std::uint32_t replaceId)
{
    Entry entry{monitor, lifetime, text};
    entry.id = replaceId;
    entry.title = std::move(title);
    entry.icon = std::move(icon);
    entry.badge = std::move(badge);
    Submit(std::move(entry));
}

bool NotificationCenter::PostDesktop(std::uint32_t id, DesktopNotification data, const Rect& monitor,
                                     std::chrono::milliseconds lifetime, Closed closed, Action action)
{
    const auto remaining = lifetime.count() > 0 ? Clock::duration(lifetime) : Clock::duration::max();
    return Submit({monitor, remaining, std::move(data), id, std::move(closed), std::move(action)});
}

bool NotificationCenter::Submit(Entry entry)
{
    if (!m_display || !m_font.IsLoaded())
        return false;

    auto existing = std::find_if(m_entries.begin(), m_entries.end(), [&](const Entry& item) {
        return entry.id && item.id == entry.id;
    });
    const bool replacing = existing != m_entries.end();
    const bool immediate = !m_locked && ((replacing && existing->displayed) ||
        std::all_of(m_entries.begin(), m_entries.end(), [](const Entry& item) { return item.displayed; }));

    Rect previousMonitor{};
    if (replacing)
    {
        previousMonitor = existing->monitor;
        if (entry.monitor.width <= 0)
            entry.monitor = existing->monitor;
    }
    if (immediate && !Prepare(entry))
        return false;

    const auto monitor = entry.monitor;
    if (replacing)
    {
        // Keep the record's order and owner. A replacement uses its own lifetime.
        *existing = std::move(entry);
        if (immediate)
        {
            Present(*existing);
            FitMonitor(monitor);
            if (previousMonitor != monitor)
                RestackMonitor(previousMonitor);
        }
    }
    else
    {
        if (immediate && ActiveCount() >= NotificationLayout::kMaxStacked)
            Remove(0, 4);
        else if (m_entries.size() >= kMaxRetained)
        {
            const auto oldest = std::find_if(m_entries.begin(), m_entries.end(),
                                            [](const Entry& item) { return !item.displayed; });
            if (oldest == m_entries.end())
                return false;
            Remove(static_cast<std::size_t>(oldest - m_entries.begin()), 4);
        }
        m_entries.push_back(std::move(entry));
        if (immediate)
        {
            Present(m_entries.back());
            FitMonitor(monitor);
        }
    }
    if (!immediate)
        Drain();
    return true;
}

bool NotificationCenter::Prepare(Entry& entry)
{
    if (entry.popup)
        return true;
    auto popup = std::make_unique<NotificationPopup>();
    if (auto* desktop = std::get_if<DesktopNotification>(&entry.content))
    {
        if (!popup->Create(m_display, m_screen, m_root, m_font, m_theme))
            return false;
        popup->PrepareDesktop(std::move(*desktop), entry.monitor, m_heading.IsLoaded() ? m_heading : m_font);
    }
    else
    {
        if (!popup->Create(m_display, m_screen, m_root, m_font, m_theme,
                           entry.title.empty() ? m_title : entry.title,
                           entry.icon.empty() ? m_icon : entry.icon,
                           entry.badge))
            return false;
        popup->PrepareText(std::get<std::string>(entry.content), {});
        popup->ConstrainTo(entry.monitor);
    }
    entry.content = std::string{};
    entry.popup = std::move(popup);
    return true;
}

void NotificationCenter::Present(Entry& entry)
{
    entry.displayed = true;
    RestackMonitor(entry.monitor);
    const auto expiry = entry.remaining == Clock::duration::max() ? Clock::time_point::max()
                                                                 : Clock::now() + entry.remaining;
    entry.popup->Resume(expiry);
}

void NotificationCenter::Drain()
{
    if (m_locked)
        return;

    for (std::size_t i = 0; i < m_entries.size() && ActiveCount() < NotificationLayout::kMaxStacked;)
    {
        auto& entry = m_entries[i];
        if (entry.displayed)
        {
            ++i;
            continue;
        }
        if (!Prepare(entry))
        {
            Remove(i, 4);
            continue;
        }

        int occupied = 0;
        for (const auto& item : m_entries)
            if (item.displayed && item.monitor == entry.monitor)
                occupied += item.popup->Height() + NotificationLayout::kGap;
        if (occupied > 0 && occupied + entry.popup->Height() > entry.monitor.height - 2 * NotificationLayout::kMargin)
            break;
        Present(entry);
        ++i;
    }
}

void NotificationCenter::SetLocked(bool locked, const Rect& fallback, std::span<const Rect> outputs)
{
    if (m_locked == locked)
        return;
    m_locked = locked;
    if (locked)
    {
        const auto now = Clock::now();
        for (std::size_t i = m_entries.size(); i > 0; --i)
        {
            auto& entry = m_entries[i - 1];
            if (!entry.displayed)
                continue;
            const auto expiry = entry.popup->ExpiresAt();
            if (expiry <= now)
            {
                Remove(i - 1, 1);
                continue;
            }
            entry.remaining = expiry == Clock::time_point::max() ? Clock::duration::max() : expiry - now;
            entry.popup->Hide();
        }
        return;
    }

    for (auto& entry : m_entries)
        if (fallback.width > 0 && std::find(outputs.begin(), outputs.end(), entry.monitor) == outputs.end())
        {
            entry.monitor = fallback;
            if (entry.popup)
                entry.popup->ConstrainTo(fallback);
        }

    // Fit the previously visible cards before remapping them when output
    // dimensions changed. Retain overflow for later delivery.
    for (std::size_t i = m_entries.size(); i > 0; --i)
    {
        auto& entry = m_entries[i - 1];
        if (!entry.displayed)
            continue;
        int occupied = 0;
        for (std::size_t j = i; j < m_entries.size(); ++j)
            if (m_entries[j].displayed && m_entries[j].monitor == entry.monitor)
                occupied += m_entries[j].popup->Height() + NotificationLayout::kGap;
        if (occupied && occupied + entry.popup->Height() > entry.monitor.height - 2 * NotificationLayout::kMargin)
            entry.displayed = false;
    }
    for (auto& entry : m_entries)
        if (entry.displayed)
            Present(entry);
    Drain();
}

void NotificationCenter::FitMonitor(const Rect& monitor)
{
    const int budget = monitor.height - 2 * NotificationLayout::kMargin;
    int used = -NotificationLayout::kGap;
    for (std::size_t i = m_entries.size(); i > 0;)
    {
        --i;
        const auto& entry = m_entries[i];
        if (!entry.displayed || entry.monitor != monitor)
            continue;
        const int needed = used + entry.popup->Height() + NotificationLayout::kGap;
        if (used >= 0 && needed > budget)
            Remove(i, 4);
        else
            used = needed;
    }
    RestackMonitor(monitor);
}

void NotificationCenter::Remove(std::size_t index, unsigned reason)
{
    auto monitor = m_entries[index].monitor;
    auto closed = std::move(m_entries[index].closed);
    const bool displayed = m_entries[index].displayed;
    m_entries.erase(m_entries.begin() + static_cast<std::ptrdiff_t>(index));
    if (displayed && !m_locked)
        RestackMonitor(monitor);
    if (closed)
        closed(reason);
}

bool NotificationCenter::Close(std::uint32_t id, unsigned reason, bool deliver)
{
    if (!id)
        return false;
    for (std::size_t i = 0; i < m_entries.size(); ++i)
        if (m_entries[i].id == id)
        {
            Remove(i, reason);
            if (deliver)
                Drain();
            return true;
        }
    return false;
}

void NotificationCenter::ClearOrdinary()
{
    while (!m_entries.empty())
        Remove(m_entries.size() - 1, 4);
}

bool NotificationCenter::HandleClick(const XButtonEvent& event)
{
    if (m_locked)
        return false;
    for (std::size_t i = 0; i < m_entries.size(); ++i)
    {
        auto& entry = m_entries[i];
        if (!entry.displayed || entry.popup->WindowId() != event.window)
            continue;
        if (event.button == Button1)
        {
            if (auto key = entry.popup->Click({event.x, event.y}))
            {
                if (!key->empty() && entry.action)
                    entry.action(*key);
                Remove(i, 2);
                Drain();
            }
        }
        return true;
    }
    return false;
}

std::chrono::steady_clock::time_point NotificationCenter::NextExpiry() const
{
    auto next = Clock::time_point::max();
    if (!m_locked)
        for (const auto& entry : m_entries)
            if (entry.displayed)
                next = std::min(next, entry.popup->ExpiresAt());
    return next;
}

void NotificationCenter::Tick()
{
    if (m_locked)
        return;
    const auto now = Clock::now();
    for (std::size_t i = m_entries.size(); i > 0; --i)
        if (m_entries[i - 1].displayed && now >= m_entries[i - 1].popup->ExpiresAt())
            Remove(i - 1, 1);
    Drain();
}

void NotificationCenter::HandleExpose(::Window window)
{
    if (m_locked)
        return;
    for (auto& entry : m_entries)
        if (entry.displayed && entry.popup->WindowId() == window)
        {
            entry.popup->HandleExpose();
            return;
        }
}

bool NotificationCenter::HasActive() const
{
    return !m_entries.empty();
}

std::size_t NotificationCenter::ActiveCount() const
{
    if (m_locked)
        return 0;
    return std::count_if(m_entries.begin(), m_entries.end(), [](const auto& entry) { return entry.displayed; });
}

bool NotificationCenter::OwnsWindow(::Window window) const
{
    return std::any_of(m_entries.begin(), m_entries.end(), [window](const auto& entry) {
        return entry.popup && entry.popup->WindowId() == window;
    });
}

void NotificationCenter::RestackMonitor(const Rect& monitor)
{
    int offset = 0;
    for (auto it = m_entries.rbegin(); it != m_entries.rend(); ++it)
    {
        if (!it->displayed || it->monitor != monitor)
            continue;
        const auto rect = NotificationLayout::ComputeRect(monitor, it->popup->Width(), it->popup->Height(), offset);
        it->popup->MoveTo({rect.x, rect.y});
        offset += it->popup->Height() + NotificationLayout::kGap;
    }
}
}
