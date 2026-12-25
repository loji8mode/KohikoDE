#pragma once

#include "Font.h"
#include "NotificationLayout.h"
#include "NotificationPopup.h"
#include "Types.h"
#include "UiTheme.h"

#include <X11/Xlib.h>

#include <chrono>
#include <functional>
#include <cstdint>
#include <memory>
#include <span>
#include <variant>
#include <string>
#include <vector>

namespace Kohiko
{

// Owns the bounded notification queue and stacks visible cards per output.
// Hosts schedule the next visible expiry through NextExpiry().
class NotificationCenter
{
public:

    NotificationCenter();
    ~NotificationCenter();

    NotificationCenter(const NotificationCenter&) = delete;
    NotificationCenter& operator=(const NotificationCenter&) = delete;

    // Updates shared fonts and theme without remapping paused cards.
    bool Initialize(
        Display* display,
        int screen,
        ::Window root,
        const std::string& fontPattern,
        const UiTheme& theme,
        std::string title = "Kohiko", std::string icon = "dialog-information"
    );

    // Posts a native toast using the same lock and stack policy as desktop notifications.
    void Post(
        const std::string& text,
        const Rect& monitorGeometry,
        std::chrono::milliseconds lifetime = NotificationLayout::kDefaultLifetime,
        std::string title = {}, std::string icon = {},
        std::shared_ptr<cairo_surface_t> badge = {},
        std::uint32_t replaceId = 0
    );

    // Desktop notifications add sender-scoped close/action callbacks.
    // The WM wakes at NextExpiry(); the standalone Audio tray expires
    // native device alerts using its existing active-only timer.
    using Closed = std::function<void(unsigned reason)>;
    using Action = std::function<void(const std::string& key)>;
    bool PostDesktop(std::uint32_t id, DesktopNotification data, const Rect& monitorGeometry,
                     std::chrono::milliseconds lifetime, Closed closed = {}, Action action = {});
    bool Close(std::uint32_t id, unsigned reason, bool deliver = true);
    bool HandleClick(const XButtonEvent& event);
    void ClearOrdinary();
    void SetLocked(bool locked, const Rect& fallback = {}, std::span<const Rect> outputs = {});
    std::chrono::steady_clock::time_point NextExpiry() const;

    void Tick();

    // Routes an Expose event to whichever active popup owns `window`,
    // if any - a no-op otherwise, so it's always safe to call for
    // every Expose the host process sees.
    void HandleExpose(::Window window);

    bool HasActive() const;

    // Only mapped cards count as active. HasActive() includes retained cards.
    std::size_t ActiveCount() const;

    // For WindowManager::Manage()'s own defence-in-depth guard (the
    // same "never manage Kohiko's own popups by ID, not just by
    // override-redirect" reasoning already applied to the bar/
    // launcher/notepad/power menu/lock screen - see that function's
    // own comment) - true for any window this NotificationCenter
    // currently owns.
    bool OwnsWindow(::Window window) const;

private:

    void RestackMonitor(const Rect& monitorGeometry);
    void Remove(std::size_t index, unsigned reason);
    void FitMonitor(const Rect& monitor);

    Display* m_display = nullptr;
    int m_screen = 0;
    ::Window m_root = 0;

    Font m_font, m_heading;
    UiTheme m_theme;
    std::string m_title, m_icon;

    using Clock = std::chrono::steady_clock;
    struct Entry
    {
        Rect monitor;
        Clock::duration remaining;
        std::variant<std::string, DesktopNotification> content;
        std::uint32_t id = 0;
        Closed closed{};
        Action action{};
        std::string title{}, icon{};
        std::shared_ptr<cairo_surface_t> badge{};
        std::unique_ptr<NotificationPopup> popup{};
        bool displayed = false;
    };

    bool Submit(Entry entry);
    bool Prepare(Entry& entry);
    void Present(Entry& entry);
    void Drain();

    std::vector<Entry> m_entries;
    bool m_locked = false;
};

}
