#include "Notepad.h"

#include "Config.h"
#include "Utils.h"
#include "XConnection.h"

#include <X11/Xutil.h>
#include <X11/keysym.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace Kohiko
{

Notepad::Notepad(
    XConnection& connection)
    :
    m_connection(connection)
{
}

Notepad::~Notepad()
{
    Display* display = m_connection.GetDisplay();

    if (!display)
        return;

    if (m_xic)
        XDestroyIC(m_xic);

    if (m_xim)
        XCloseIM(m_xim);

    if (m_xftDraw)
        XftDrawDestroy(m_xftDraw);

    m_font.Unload();

    if (m_gc)
        XFreeGC(display, m_gc);

    if (m_window)
        XDestroyWindow(display, m_window);
}

Rect Notepad::ComputeGeometry(
    const Rect& monitorGeometry) const
{
    Rect geometry;
    geometry.width  = static_cast<int>(static_cast<float>(monitorGeometry.width)  * m_widthFraction);
    geometry.height = static_cast<int>(static_cast<float>(monitorGeometry.height) * m_heightFraction);
    geometry.x = monitorGeometry.x + (monitorGeometry.width  - geometry.width)  / 2;
    geometry.y = monitorGeometry.y + (monitorGeometry.height - geometry.height) / 2;
    return geometry;
}

void Notepad::Reposition(
    const Rect& monitorGeometry)
{
    m_geometry = ComputeGeometry(monitorGeometry);

    if (m_window != 0)
        m_connection.MoveResizeWindow(m_window, m_geometry);
}

void Notepad::Configure(
    const Config& config,
    const Rect& monitorGeometry)
{
    m_widthFraction  = config.GetPercent("notepad.width",  0.4f);
    m_heightFraction = config.GetPercent("notepad.height", 0.5f);

    m_geometry = ComputeGeometry(monitorGeometry);

    Display* display = m_connection.GetDisplay();
    int screen = m_connection.Screen();

    // Same palette as Bar/Launcher, so all three read as one
    // consistent visual family instead of three separately-themed
    // widgets.
    m_backgroundPixel = std::strtoul(config.GetString("bar.background", "0x1e1e2e").c_str(), nullptr, 0);
    m_foregroundPixel = std::strtoul(config.GetString("bar.foreground", "0xcdd6f4").c_str(), nullptr, 0);
    m_borderPixel     = std::strtoul(config.GetString("general.border_color_active", "0x89b4fa").c_str(), nullptr, 0);

    if (m_window == 0)
    {
        XSetWindowAttributes attrs{};
        attrs.override_redirect = True; // this is *our* window - never redirect it back to ourselves as a MapRequest
        attrs.background_pixel = m_backgroundPixel;
        attrs.border_pixel = m_borderPixel;
        attrs.event_mask = ExposureMask | KeyPressMask | ButtonPressMask | Button1MotionMask;

        m_window = XCreateWindow(
            display,
            m_connection.Root(),
            m_geometry.x, m_geometry.y,
            static_cast<unsigned int>(m_geometry.width),
            static_cast<unsigned int>(m_geometry.height),
            2,
            DefaultDepth(display, screen),
            InputOutput,
            DefaultVisual(display, screen),
            CWOverrideRedirect | CWBackPixel | CWBorderPixel | CWEventMask,
            &attrs
        );

        m_gc = XCreateGC(display, m_window, 0, nullptr);

        m_font.Load(
            display,
            screen,
            config.GetString("general.font", "monospace:pixelsize=14"));

        m_xftDraw = XftDrawCreate(
            display,
            m_window,
            DefaultVisual(display, screen),
            DefaultColormap(display, screen));

        // Xutf8LookupString (used in HandleKeyPress below) needs an
        // actual input method + input context - without this m_xic
        // stays null and every keypress would either crash or have to
        // be special-cased, and dead-key/compose sequences for
        // non-ASCII input wouldn't work at all.
        m_xim = XOpenIM(display, nullptr, nullptr, nullptr);

        if (m_xim)
        {
            m_xic = XCreateIC(
                m_xim,
                XNInputStyle, XIMPreeditNothing | XIMStatusNothing,
                XNClientWindow, m_window,
                XNFocusWindow, m_window,
                nullptr);
        }

    }
    else
    {
        XMoveResizeWindow(
            display,
            m_window,
            m_geometry.x, m_geometry.y,
            static_cast<unsigned int>(m_geometry.width),
            static_cast<unsigned int>(m_geometry.height));

        XSetWindowBackground(display, m_window, m_backgroundPixel);
        XSetWindowBorder(display, m_window, m_borderPixel);
    }

    const char* home = std::getenv("HOME");
    m_savePath = (home ? std::string(home) : std::string(".")) + "/.config/kohiko/notepad.txt";

    // Eager, one-time load: HasContent() (and therefore the bar's
    // "[N]" indicator) needs to be right immediately at startup, not
    // only after the notepad has been opened once this session.
    if (!m_loaded)
    {
        Load();
        m_loaded = true;
    }
}

void Notepad::Open()
{
    if (m_window == 0)
        return;

    m_open = true;
    m_caretOn = true;

    m_edit.multiline = true;
    if (m_xic) XSetICFocus(m_xic);
    m_connection.MapWindow(m_window);
    m_connection.Raise(m_window);

    Redraw();
}

void Notepad::Close()
{
    if (m_window == 0 || !m_open)
        return;

    m_open = false;
    m_clip.Cancel();
    if (m_xic) XUnsetICFocus(m_xic);
    Save();

    m_connection.UnmapWindow(m_window);
}

bool Notepad::IsOpen() const
{
    return m_open;
}

bool Notepad::HasContent() const
{
    if (m_open)
        return true;

    return !m_text.empty();
}

::Window Notepad::WindowId() const
{
    return m_window;
}

bool Notepad::EditEvent(const XEvent& event)
{
    if (m_open && (event.type == ButtonPress || event.type == MotionNotify) && event.xany.window == m_window)
    {
        bool drag = event.type == MotionNotify;
        if (!drag && event.xbutton.button != Button1) return true;
        int y = drag ? event.xmotion.y : event.xbutton.y;
        int x = drag ? event.xmotion.x : event.xbutton.x;
        size_t start = m_first;
        for (int n = std::max(0, (y - 12) / 22); n > 0; --n)
        {
            auto next = m_text.find('\n', start);
            if (next == m_text.npos) break;
            start = next + 1;
        }
        TextEdit local;
        local.scroll = m_edit.scroll;
        local.PointAt(m_text.substr(start, m_text.find('\n', start) - start), m_font, x - 12, false);
        m_edit.caret = start + local.caret;
        if (!drag && !(event.xbutton.state & ShiftMask)) m_edit.anchor = m_edit.caret;
        Redraw();
        return true;
    }
    std::string paste;
    if (!m_clip.Handle(event, m_window, paste)) return false;
    if (m_open && !paste.empty() && m_edit.Insert(m_text, paste)) Redraw();
    return true;
}

NotepadResult Notepad::HandleKeyPress(const XKeyEvent& event)
{
    auto key = EditKey::Lookup(m_xic, event);
    if (key.sym == XK_Escape) return NotepadResult::Closed;
    m_edit.Key(m_text, key, event, m_clip);
    m_caretOn = true;
    Redraw();
    return NotepadResult::Editing;
}

void Notepad::HandleExpose()
{
    Redraw();
}

void Notepad::Blink()
{
    if (!m_open)
        return;

    m_caretOn = !m_caretOn;
    Redraw();
}

void Notepad::Redraw()
{
    if (!m_open || m_window == 0)
        return;

    Display* display = m_connection.GetDisplay();

    XClearWindow(display, m_window);

    int padding = 12;
    int lineHeight = 22;
    int baseline = padding + 16;

    XSetForeground(display, m_gc, m_foregroundPixel);

    TextColor textColor(
        display,
        DefaultVisual(display, m_connection.Screen()),
        DefaultColormap(display, m_connection.Screen()),
        m_foregroundPixel);

    std::size_t maxLines =
        static_cast<std::size_t>(std::max(1, (m_geometry.height - padding * 2) / lineHeight));

    auto caret = m_edit.caret;
    size_t current = caret ? m_text.rfind('\n', caret - 1) + 1 : 0;
    m_first = current;
    for (size_t n = 1; n < maxLines && m_first; n++)
        m_first = m_first > 1 ? m_text.rfind('\n', m_first - 2) + 1 : 0;
    int advance = m_font.TextWidth(m_text.substr(current, caret - current));
    m_edit.scroll =
        std::clamp(m_edit.scroll, std::max(0, advance - std::max(1, m_geometry.width - 2 * padding - 2)), advance);
    auto [left, right] = std::minmax(m_edit.anchor, m_edit.caret);
    int origin = padding - m_edit.scroll;
    size_t start = m_first;
    for (size_t i = 0; i < maxLines && start <= m_text.size(); ++i)
    {
        int top = baseline + int(i) * lineHeight;
        auto end = std::min(m_text.find('\n', start), m_text.size());
        auto text = m_text.substr(start, end - start);
        if (left < right && right > start && left <= end)
        {
            int x = origin + m_font.TextWidth(text.substr(0, std::max(left, start) - start));
            int limit = origin + m_font.TextWidth(text.substr(0, std::min(right, end) - start));
            XSetForeground(display, m_gc,
                           ((m_borderPixel & 0xfefefe) >> 1) + ((m_backgroundPixel & 0xfefefe) >> 1));
            XFillRectangle(display, m_window, m_gc, x, top - m_font.Ascent(), std::max(3, limit - x),
                           m_font.Height());
        }
        if (!text.empty() && m_xftDraw) m_font.DrawString(m_xftDraw, origin, top, text, textColor.Get());
        if (start == current && m_caretOn)
        {
            XSetForeground(display, m_gc, m_foregroundPixel);
            XFillRectangle(display, m_window, m_gc, origin + advance, top - m_font.Ascent(), 2, m_font.Height());
        }
        start = end + 1;
    }
    XFlush(display);
}

void Notepad::Load()
{
    if (m_savePath.empty()) return;
    std::ifstream in(m_savePath);
    if (in) m_text.assign(std::istreambuf_iterator<char>(in), {});
}

void Notepad::Save()
{
    if (m_savePath.empty())
        return;

    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(m_savePath).parent_path(), ec);

    std::ofstream out(m_savePath, std::ios::trunc);

    if (!out)
        return;

    out << m_text;
}

}
