#pragma once

#include "Font.h"
#include "Types.h"
#include "UiIconCache.h"
#include "UiTheme.h"
#include "UiWidget.h"

#include <X11/Xlib.h>
#include <X11/Xft/Xft.h>
#include <cairo/cairo.h>

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace Kohiko
{

// The application shell every one of kohiko-audio/network/bluetooth
// is built on: owns the X11 top-level window, a double-buffered
// backing Pixmap+XftDraw (so every redraw is a single XCopyArea, no
// flicker), the shared Font/Theme/IconCache, and - the part none of
// Kohiko's existing single-purpose windows needed before now - a
// poll()-based run loop that can wait on this process's own backend
// connections (a DBusClient's Fd(), PipeWireClient's Fd(),
// AppInstanceLock's Fd()) at the same time as X11 events, plus
// lightweight repeating timers (level-meter/spinner animation).
class UiWindow
{
public:

    UiWindow();
    ~UiWindow();

    UiWindow(const UiWindow&) = delete;
    UiWindow& operator=(const UiWindow&) = delete;

    bool Create(const std::string& title, const std::string& wmClass, int width, int height, ::Window parent = 0,
                Display* shared = nullptr);

    // Ownership of the whole widget tree - Redraw() draws `root` and
    // every descendant; input events are hit-tested against it.
    bool KeyboardFocus() const { return m_tab >= 0; }
    bool Focused(const Widget& widget) const;
    bool Hover(const Widget& widget) const { return widget.bounds.Contains(m_pointer); }
    void SetRoot(std::unique_ptr<Widget> root);
    Widget* Root() const { return m_root.get(); }

    // Drops keyboard focus, if any (calling the focused widget's own
    // OnBlur() first). Callers about to destroy the current widget
    // tree - SetRoot() itself, or an app's own
    // ScrollView::SetContent() call when only rebuilding a page's
    // content - must call this *before* doing so: a TextField that
    // still held focus (see Widget::WantsFocus()) would otherwise
    // leave m_focusedWidget pointing at freed memory the next time a
    // KeyPress arrives. SetRoot() does this itself; content-only
    // rebuilds (AudioWindow/NetworkWindow/BluetoothWindow's
    // RebuildPage()) call this explicitly right before SetContent().
    // Grants keyboard focus to `widget` (a no-op if it doesn't accept
    // focus - see Widget::WantsFocus()), blurring whatever had it
    // before. Used the same way a click would, but from app code: see
    // NetworkWindow's search field, which rebuilds its own containing
    // page on every keystroke (to re-filter the network list) and
    // needs to hand focus straight back to the new TextField instance
    // that rebuild just created, rather than dropping focus entirely
    // the way ClearFocus() would.
    void SetFocus(Widget* widget);

    void ClearFocus();

    using FdCallback = std::function<void()>;

    // Adds `fd` to the set this window's Run() polls alongside its
    // own X11 connection; `callback` runs whenever it's readable.
    // Every backend client (DBusClient, PipeWireClient,
    // AppInstanceLock) exposes exactly the Fd()/Dispatch() shape this
    // is meant for - e.g. `window.WatchFd(bus.Fd(), [&]{ bus.Dispatch(); });`
    void WatchFd(int fd, FdCallback callback);
    void UnwatchFd(int fd);

    using TimerCallback = std::function<void()>;

    // Called after the window's actual pixel size changes (not on
    // every ConfigureNotify - only when width/height genuinely
    // differ from before). This is what makes a tiled half-screen
    // window, a maximized window, and an ultra-wide monitor all
    // usable with the *same* app: every one of kohiko-audio/network/
    // bluetooth's RebuildChrome()/RebuildPage() methods recomputes
    // column counts, card widths, and how much inline detail to show
    // per row from the window's current size, and this is the hook
    // that tells them to do it again after a resize rather than
    // leaving whatever was laid out at startup stretched or clipped.
    using ResizeHandler = std::function<void(int width, int height)>;
    void SetResizeHandler(ResizeHandler handler) { m_resizeHandler = std::move(handler); }

    // Calls `callback` roughly every `intervalMs`, for as long as
    // this window runs - what level meters and the Bluetooth/Wi-Fi
    // "scanning..." spinner animation use, since neither has an fd of
    // its own to wait on.
    // Opaque handle for CancelInterval().
    using TimerId = std::size_t;

    TimerId SetInterval(int intervalMs, TimerCallback callback);

    // Stops a timer registered with SetInterval(): it never fires
    // again. Safe to call from inside any callback, including that
    // timer's own (it is only flagged here and erased by Run() once it
    // is done iterating). This is what lets a window run a timer ONLY
    // while there is something for it to do - a toast on screen, an
    // operation in flight - instead of waking the process 10 times a
    // second for as long as the window exists.
    void CancelInterval(TimerId id);

    // Called for every X event Run()'s own loop sees, right after this
    // window's own HandleEvent() - regardless of which window the
    // event was actually for. Exists so a caller that creates *other*
    // windows sharing this same Display connection (a NotificationPopup,
    // say - see AudioWindow's own MaybeNotifyDefaultChanged(), the same
    // reasoning TrayIconClient::SetEventHandler() documents) can still
    // route Expose events for those windows somewhere, rather than
    // Run()'s loop only ever knowing about this window's own m_window.
    // A no-op (this window's own event handling is unaffected either
    // way) until a caller sets one.
    using EventHandler = std::function<void(XEvent&)>;
    void SetEventHandler(EventHandler handler) { m_extraEventHandler = std::move(handler); }

    void RequestRedraw() { m_dirty = true; }

    // True while a widget is captured for a drag, or while something
    // holds keyboard focus (see m_pressedWidget/m_focusedWidget) - a
    // widget tree rebuild triggered by an async backend change
    // notification (a device's volume changing, a new Wi-Fi network
    // appearing, ...) must be deferred while either is true, since
    // replacing the tree out from under an in-progress drag or
    // focused text entry would be just as disruptive either way (and,
    // for focus specifically, could otherwise dangle m_focusedWidget
    // outright - see ClearFocus()'s comment). See e.g. AudioWindow's
    // throttled-rebuild timer for the pattern this is meant to
    // support.
    bool Pressed() const { return m_pressedWidget != nullptr; }
    bool IsInteracting() const { return m_pressedWidget != nullptr || m_focusedWidget != nullptr; }

    void Run();
    void RunModal(::Window parent, EditClipboard& clipboard);
    void Quit() { m_running = false; }

    // Registers an ancestor window so nested RunModal() loops immediately
    // forward Expose and ConfigureNotify events to keep parent surfaces painted.
    class ScopedModalParent
    {
    public:
        ScopedModalParent(::Window window, std::function<void(const XEvent&)> handler);
        ~ScopedModalParent();
        ScopedModalParent(const ScopedModalParent&) = delete;
        ScopedModalParent& operator=(const ScopedModalParent&) = delete;
    private:
        std::size_t m_token = 0;
    };

    // Brings this window to the front and gives it input focus -
    // what a tray widget's "raise the existing app instead of
    // spawning a new one" request (see AppInstanceLock) resolves to.
    void RaiseAndFocus();

    // --- drawing helpers, used by Widget::Draw() overrides ---------

    void FillRect(const Rect& rect, std::uint32_t colorHex);
    void FillRoundedRect(const Rect& rect, std::uint32_t colorHex, int radius);
    void DrawBorder(const Rect& rect, std::uint32_t colorHex, int thickness = 1, int radius = 4);
    void DrawText(int x, int baseline, const std::string& utf8Text, std::uint32_t colorHex);
    enum class TextStyle { Body, Heading, Title, Secondary };
    void DrawStyled(const Rect&, const std::string&, std::uint32_t, TextStyle);
    void DrawTextClipped(const Rect& rect, const std::string& utf8Text, std::uint32_t colorHex, Label::Align align);
    void DrawIcon(const Rect& rect, const std::string& iconName, bool application = false);
    void CopyImage(Pixmap source, const Rect& rect);
    cairo_t* PaintContext() const;
    void SetClip(const Rect& rect);
    void ClearClip();

    int TextWidth(const std::string& utf8Text) const { return m_font.TextWidth(utf8Text); }
    int TextHeight() const { return m_font.Height(); }
    int TextAscent() const { return m_font.Ascent(); }
    const std::string& FontPattern() const { return m_fontPattern; }
    Font& GetFont() { return m_font; }

    Display* GetDisplay() const { return m_display; }
    ::Window GetWindow() const { return m_window; }
    int Width() const { return m_width; }
    int Height() const { return m_height; }
    const UiTheme& Theme() const { return m_theme; }

    // Both traversals below are `static`, and public despite being
    // internal dispatch machinery - despite living on UiWindow,
    // neither one touches `this` (they only ever read the Widget tree
    // rooted at the `widget` argument), so there's nothing to
    // encapsulate: they're pure tree traversal over caller-supplied
    // data. Made callable from outside specifically so
    // tests/test_scrollhittest.cpp can exercise them directly against
    // a small hand-built Widget tree without needing a live X11
    // Display/UiWindow, the same reason Rect::ClampedTo() and
    // BackgroundPlacementText() are free of any live-window state.
    static Widget* HitTest(Widget* widget, Point p, bool& hitSomething);

    // Separate traversal for Button4/5 (scroll-wheel) dispatch - see
    // Widget::WantsScroll()'s comment for why the ordinary click
    // HitTest() above is the wrong tool for this. Same "topmost/most-
    // nested child first" order and the same ClipsHitTesting() early-
    // out as HitTest(), but the match condition is WantsScroll()
    // instead of WantsInput(), so it returns the nearest enclosing
    // ScrollView under the pointer regardless of what interactive
    // control is drawn on top of it there.
    static Widget* HitTestForScroll(Widget* widget, Point p);

private:

    void Redraw();
    std::vector<Widget*> Controls() const;
    void Edit(const EditKey&, const XKeyEvent&, const std::string& paste = {});
    XIM m_im = nullptr;
    XIC m_ic = nullptr;
    EditClipboard m_clip;
    int m_tab = -1;
    std::string m_tip;
    TimerId m_tipTimer = 0;
    void HideTip();
    Point m_pointer{-1, -1};
    std::vector<Rect> m_clips;
    void ApplyClip();
    void HandleEvent(XEvent& event);
    void ResizeBacking(int width, int height);

    struct FdWatch { int fd; FdCallback callback; };
    struct Timer { std::chrono::milliseconds interval; std::chrono::steady_clock::time_point next; TimerCallback callback; TimerId id; bool cancelled; };

    bool m_borrowed = false;
    Display* m_display = nullptr;
    int m_screen = 0;
    ::Window m_window = 0;
    GC m_gc = nullptr;
    Pixmap m_backing = 0;
    XftDraw* m_xftDraw = nullptr;
    Visual* m_visual = nullptr;
    Colormap m_colormap = 0;

    Font m_font, m_headingFont, m_titleFont, m_secondaryFont;
    int m_configWatch = -1;
    std::string m_fontPattern;
    void ReadTheme();
    UiTheme m_theme;
    std::unique_ptr<UiIconCache> m_iconCache;

    std::unique_ptr<Widget> m_root;

    // The *previous* root, kept alive one extra generation rather
    // than destroyed immediately - see SetRoot()'s comment, and
    // ScrollView::SetContent()'s longer version of the same reasoning.
    std::unique_ptr<Widget> m_retiredRoot;

    Widget* m_pressedWidget = nullptr;

    // The widget currently receiving KeyPress events, if any - see
    // Widget::WantsFocus()/OnFocus()/OnBlur()/OnKeyInput(). Assigned
    // in HandleEvent()'s ButtonPress case and cleared the same way
    // (a click that hits nothing focusable blurs whatever had focus,
    // same as a normal text field losing focus on an outside click).
    Widget* m_focusedWidget = nullptr;

    std::vector<FdWatch> m_fdWatches;
    std::vector<Timer> m_timers;
    TimerId m_nextTimerId = 1;
    ResizeHandler m_resizeHandler;
    EventHandler m_extraEventHandler;

    Atom m_wmDeleteAtom = 0;
    Atom m_wmProtocolsAtom = 0;

    int m_width = 0;
    int m_height = 0;
    bool m_dirty = true;
    bool m_running = false;
};

}
