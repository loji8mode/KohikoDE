#pragma once

#include "PanelTrayRole.h"

#include "Font.h"
#include "UiTheme.h"

#include <X11/Xlib.h>

#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace Kohiko
{
class PopupMenu;

// Docks a small icon window into Kohiko's own system tray (see
// include/SystemTray.h, which implements the *host* side of this same
// freedesktop System Tray protocol inside the bar) - the "tray widget
// framework" piece of the shared infrastructure, since all three new
// tray widgets (audio/network/bluetooth) are otherwise identical: a
// small window, an icon that needs redrawing when state changes, and
// left/right-click/scroll-wheel handling. Kept as its own class
// rather than reusing UiWindow - despite the very similar fd/timer/
// event-loop shape - because a tray icon's window lifecycle (never
// decorated, docked into and reparented by someone else's window,
// starts undocked and must retry until Kohiko's bar exists) is
// different enough from a normal top-level app window that sharing a
// base class would mean more special-casing than the two classes
// otherwise have in common.
class TrayIconClient
{
public:

    TrayIconClient();
    ~TrayIconClient();

    TrayIconClient(const TrayIconClient&) = delete;
    TrayIconClient& operator=(const TrayIconClient&) = delete;

    bool Create(int iconSize = 22, PanelTrayRole role = PanelTrayRole::External);

    // Called on every redraw (after any RequestRedraw()) with the
    // window this widget owns, already sized iconSize x iconSize -
    // draw the current mute/signal/connection-state icon directly
    // with Xlib/Imlib2 calls using the given GC/Visual/Colormap.
    using DrawCallback = std::function<void(Display* display, Window window, GC gc, Visual* visual, Colormap colormap, int size)>;
    void SetDrawCallback(DrawCallback callback);

    // Draws `text` directly onto this widget's own window at (x,
    // baseline) - available to a DrawCallback (see SetDrawCallback())
    // as a guaranteed-to-render fallback for whatever state a missing
    // theme icon would otherwise have shown, using the same Font/
    // XftDraw machinery Bar::DrawText() does (see that one's own
    // comment) rather than depending on any icon file existing on
    // disk at all.
    void DrawText(
        int x,
        int baseline,
        const std::string& text,
        unsigned long rgbColor
    );

    using ClickHandler = std::function<void()>;
    void SetLeftClickHandler(ClickHandler handler);
    void SetRightClickHandler(ClickHandler handler);

    using ScrollHandler = std::function<void(int delta)>; // +1 = wheel up, -1 = wheel down
    void SetScrollHandler(ScrollHandler handler);

    using FdCallback = std::function<void()>;
    void WatchFd(int fd, FdCallback callback);
    void UnwatchFd(int fd);

    using TimerCallback = std::function<void()>;

    // Opaque handle returned by SetInterval(), for CancelInterval()
    // below - not otherwise inspectable, matching Window/GC's own
    // "type-safe integer" style already used throughout this class.
    using TimerId = std::size_t;

    TimerId SetInterval(int intervalMs, TimerCallback callback);

    // Stops a timer previously registered with SetInterval() - it
    // simply never fires again, with no further bookkeeping the caller
    // needs to do. Safe to call from inside that same timer's own
    // callback (self-cancellation, for a timer that only needs to run
    // while some condition holds - see kohiko-audio-tray.cpp's own
    // notification-tick timer for the real case this exists for) or
    // from anywhere else in this class's own callbacks; never
    // invalidates Run()'s own in-progress iteration over its timers -
    // see Run()'s own comment on why.
    void CancelInterval(TimerId id);

    // Called for every X event Run()'s own loop sees, right after this
    // class's own HandleEvent() - regardless of which window the event
    // was actually for. Exists so a caller that creates *other*
    // windows sharing this same Display connection (a NotificationPopup,
    // say - see kohiko-audio-tray.cpp's own PostDeviceToast()) can still
    // route Expose events for those windows somewhere, rather than
    // Run()'s loop only ever knowing about m_window. A no-op (this
    // class's own event handling is unaffected either way) until a
    // caller sets one.
    using EventHandler = std::function<void(XEvent&)>;
    void SetEventHandler(EventHandler handler);

    void LoadTheme();
    void RequestRedraw() { m_dirty = true; }

    // Clears this widget's own window to its real, live background
    // (see Create()'s own comment on why that's ParentRelative rather
    // than a solid fill) and then runs the DrawCallback, synchronously,
    // right now - exactly what Run()'s own loop does whenever it sees
    // m_dirty. Public (rather than folded silently into Run()'s loop
    // alone) so a caller - a test included - can force one redraw pass
    // without going through Run()'s blocking event loop to get it.
    void Redraw();

    void Run();
    void Quit() { m_running = false; }

    Display* GetDisplay() const { return m_display; }
    int GetScreen() const { return m_screen; }
    Window GetWindow() const { return m_window; }
    Visual* GetVisual() const { return m_visual; }
    Colormap GetColormap() const { return m_colormap; }
    Font& GetFont() { return m_font; }
    void ShowPopup(std::unique_ptr<PopupMenu> popup);
    const UiTheme& Theme() const { return m_theme; }

private:

    bool TryDock();
    void HandleEvent(XEvent& event);

    struct FdWatch { int fd; FdCallback callback; };
    struct Timer
    {
        std::chrono::milliseconds interval;
        std::chrono::steady_clock::time_point next;
        TimerCallback callback;
        TimerId id;

        // Set by CancelInterval(), not erased on the spot - Run()'s own
        // timer-firing loop is what's iterating m_timers when a timer
        // cancels itself (or another timer), and erasing mid-iteration
        // would invalidate that loop's own reference into this vector.
        // Actually removed right after that loop finishes instead - see
        // Run()'s own comment.
        bool cancelled = false;
    };

    Display* m_display = nullptr;
    int m_screen = 0;
    Window m_window = 0;
    GC m_gc = nullptr;
    Visual* m_visual = nullptr;
    Colormap m_colormap = 0;
    int m_iconSize = 22;
    bool m_docked = false;

    Font m_font;
    int m_themeWatch = -1;
    UiTheme m_theme;
    std::unique_ptr<PopupMenu> m_popup;

    // Bound directly to m_window (there's no off-screen backing
    // pixmap here the way Bar has - a DrawCallback already draws
    // straight onto the window via the Display/Window/GC it's handed,
    // and DrawText() above follows the same convention rather than
    // introducing a second drawing model just for text).
    XftDraw* m_xftDraw = nullptr;

    DrawCallback m_drawCallback;
    ClickHandler m_leftClick;
    ClickHandler m_rightClick;
    ScrollHandler m_scroll;
    EventHandler m_extraEventHandler;

    std::vector<FdWatch> m_fdWatches;
    std::vector<Timer> m_timers;
    TimerId m_nextTimerId = 1;

    // A dock attempt is also retried on this same timer until it
    // succeeds - covers the ordinary session-startup race where a
    // tray widget's autostart entry runs before Kohiko's own bar has
    // created its tray window yet.
    std::chrono::steady_clock::time_point m_nextDockAttempt;

    bool m_running = false;
    bool m_dirty = true;
};

}
