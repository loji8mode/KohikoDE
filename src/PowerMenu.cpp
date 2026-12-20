#include "PowerMenu.h"

#include "Config.h"
#include "UiDrawing.h"
#include <X11/Xatom.h>
#include "Process.h"
#include "XConnection.h"

#include <X11/keysym.h>

#include <cstdlib>

namespace Kohiko
{

PowerMenu::PowerMenu(
    XConnection& connection)
    :
    m_connection(connection)
{
}

PowerMenu::~PowerMenu()
{
    Display* display = m_connection.GetDisplay();

    if (!display)
        return;

    if (m_xftDraw)
        XftDrawDestroy(m_xftDraw);

    if (m_frame) XFreePixmap(display, m_frame);
    m_font.Unload();

    if (m_gc)
        XFreeGC(display, m_gc);

    if (m_window)
        XDestroyWindow(display, m_window);
}

void PowerMenu::Configure(
    const Config& config)
{
    m_rows = {
        {"Shutdown", config.GetString("power.shutdown_command", "systemctl poweroff"), "power"},
        {"Restart", config.GetString("power.restart_command", "systemctl reboot"), "rotate-ccw"},
        {"Suspend", config.GetString("power.suspend_command", "systemctl suspend"), "moon"},
    };
    m_theme = UiTheme::From(config);
    auto* display = m_connection.GetDisplay();
    const int screen = m_connection.Screen();
    m_font.Load(display, screen, NativeFont(config));
    if (m_window)
    {
        Redraw();
        return;
    }

    m_rowHeight = std::max(34, m_font.Height() + 14);

    // Real geometry gets set on every Open() (it depends on the click
    // position) - this initial size just needs to be non-zero for
    // XCreateWindow.
    m_geometry.width = 176;
    m_geometry.height = m_rowHeight * static_cast<int>(m_rows.size());

    XSetWindowAttributes attrs{};
    attrs.override_redirect = True; // this is *our* window - never redirect it back to ourselves as a MapRequest
    attrs.background_pixel = m_theme.surface;
    attrs.event_mask = ExposureMask | ButtonPressMask | KeyPressMask;

    m_window = XCreateWindow(
        display,
        m_connection.Root(),
        -1, -1,
        static_cast<unsigned int>(m_geometry.width),
        static_cast<unsigned int>(m_geometry.height),
        0,
        DefaultDepth(display, screen),
        InputOutput,
        DefaultVisual(display, screen),
        CWOverrideRedirect | CWBackPixel | CWEventMask,
        &attrs
    );

    m_gc = XCreateGC(display, m_window, 0, nullptr);

    XSetGraphicsExposures(display, m_gc, False);
    auto type = XInternAtom(display, "_NET_WM_WINDOW_TYPE_POPUP_MENU", False);
    XChangeProperty(display, m_window, XInternAtom(display, "_NET_WM_WINDOW_TYPE", False),
                    XA_ATOM, 32, PropModeReplace, reinterpret_cast<unsigned char*>(&type), 1);
    XStoreName(display, m_window, "Kohiko Power");

}

void PowerMenu::Open(
    const Point& anchor,
    const Rect& monitorGeometry)
{
    if (m_window == 0)
        return;

    m_geometry.width = 176;
    m_geometry.height = 12 + m_rowHeight * static_cast<int>(m_rows.size());
    m_geometry.x = anchor.x - m_geometry.width;
    m_geometry.y = anchor.y;

    // Same "never partly off-screen" guarantee a floating window
    // gets, just applied to a popup instead - matters most for a bar
    // sitting flush against the right edge, where a naive anchor
    // would otherwise hang the menu half off the monitor.
    m_geometry = m_geometry.ClampedTo(monitorGeometry, 2);

    m_connection.MoveResizeWindow(m_window, m_geometry);
    auto display = m_connection.GetDisplay();
    const auto screen = m_connection.Screen();
    if (m_xftDraw) XftDrawDestroy(m_xftDraw);
    if (m_frame) XFreePixmap(display, m_frame);
    m_frame = XCreatePixmap(display, m_window, m_geometry.width, m_geometry.height, DefaultDepth(display, screen));
    m_xftDraw = XftDrawCreate(display, m_frame, DefaultVisual(display, screen), DefaultColormap(display, screen));
    UiShapeWindow(display, m_window, m_geometry.width, m_geometry.height, 10);
    m_connection.MapWindow(m_window);
    m_connection.Raise(m_window);

    m_open = true;

    Redraw();
}

void PowerMenu::Close()
{
    if (m_window == 0 || !m_open)
        return;

    m_open = false;
    m_connection.UnmapWindow(m_window);
}

bool PowerMenu::IsOpen() const
{
    return m_open;
}

::Window PowerMenu::WindowId() const
{
    return m_window;
}

void PowerMenu::HandleExpose()
{
    Redraw();
}

void PowerMenu::SetSuspendCallback(
    std::function<void()> callback)
{
    m_suspendCallback = std::move(callback);
}

void PowerMenu::HandleButtonPress(
    const XButtonEvent& event)
{
    if (event.button != Button1 || event.y < 6) return;
    int row = (event.y - 6) / m_rowHeight;

    if (row < 0 || row >= static_cast<int>(m_rows.size()))
        return;

    // Row 2 is always Suspend - see Configure(), which pushes the
    // three rows in this fixed Shutdown/Restart/Suspend order and
    // never reorders them (the spec calls for exactly these three,
    // nothing else, in this order).
    if (row == 2 && m_suspendCallback)
        m_suspendCallback();

    Process::Spawn(m_rows[static_cast<std::size_t>(row)].command, m_connection.DisplayName());
}

bool PowerMenu::HandleKeyPress(
    const XKeyEvent& event)
{
    KeySym keysym = XLookupKeysym(const_cast<XKeyEvent*>(&event), 0);

    return keysym == XK_Escape;
}

void PowerMenu::Redraw()
{
    if (!m_open || m_window == 0 || !m_xftDraw)
        return;

    auto display = m_connection.GetDisplay();
    const auto screen = m_connection.Screen();
    auto visual = DefaultVisual(display, screen);
    const auto map = DefaultColormap(display, screen);
    const auto width = m_geometry.width, height = m_geometry.height;
    UiPaintFrame paint(display, m_frame, visual, width, height);
    UiRound(display, m_frame, m_gc, {0, 0, width, height}, m_theme.background, 0);
    UiRound(display, m_frame, m_gc, {0, 0, width, height}, m_theme.border, 10);
    UiRound(display, m_frame, m_gc, {1, 1, width - 2, height - 2}, m_theme.surface, 9);
    TextColor fg(display, visual, map, m_theme.foreground);
    for (std::size_t i = 0; i < m_rows.size(); ++i)
    {
        int y = 6 + int(i) * m_rowHeight;
        Rect tile{8, y + (m_rowHeight - 26) / 2, 26, 26};
        UiRound(display, m_frame, m_gc, tile, m_theme.surfaceActive, 6);
        UiSymbol(display, m_frame, m_gc, tile.Shrunk(5), m_rows[i].icon, m_theme.accent);
        m_font.DrawString(m_xftDraw, 43, y + (m_rowHeight - m_font.Height()) / 2 + m_font.Ascent(),
                          m_rows[i].label, fg.Get());
    }
    XCopyArea(display, m_frame, m_window, m_gc, 0, 0, width, height, 0, 0);
    XFlush(display);
}
}
