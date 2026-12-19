#include "UiDrawing.h"
#include "NotificationPopup.h"

#include "NotificationLayout.h"

#include <X11/Xatom.h>
#include <filesystem>

namespace Kohiko
{

NotificationPopup::NotificationPopup()
{
}

NotificationPopup::~NotificationPopup()
{
    if (m_appIcon) cairo_surface_destroy(m_appIcon);
    if (!m_display)
        return;

    if (m_xftDraw)
        XftDrawDestroy(m_xftDraw);

    if (m_gc)
        XFreeGC(m_display, m_gc);

    if (m_window)
    {
        XDestroyWindow(m_display, m_window);

        // Without this, the destroy request can sit in Xlib's client-
        // side output buffer indefinitely in a host process that only
        // drains/flushes the connection when its own poll()/select()
        // already saw incoming data on the X socket (see
        // TrayIconClient::Run()) - which an idle tray process, with
        // nothing else generating X traffic, may simply never do again
        // on its own. The window then stays mapped and visible forever
        // even though NotificationCenter has already destroyed this
        // object and forgotten about it - this was the actual cause of
        // "does not disappear after 2.5 seconds" in production (it
        // reliably worked in the test suite only because those tests
        // immediately follow up with an Xlib round-trip of their own,
        // e.g. XGetWindowAttributes(), which flushes as a necessary
        // side effect and inadvertently masked this). Show()/Redraw()
        // already flushes for the same reason, which is why showing a
        // popup never had this problem - only tearing one down did.
        XFlush(m_display);
    }
}

bool NotificationPopup::Create(
    Display* display,
    int screen,
    ::Window root,
    Font& font,
    const UiTheme& theme, std::string title, std::string icon)
{
    if (!display || !font.IsLoaded())
        return false;

    m_display = display;
    m_screen = screen;
    m_font = &font;
    m_theme = theme;
    m_title = std::move(title);
    m_icon = std::move(icon);

    // Real geometry gets set on every Show() (it depends on the
    // text/stack position) - this initial size just needs to be
    // non-zero for XCreateWindow, same convention PowerMenu::Configure()
    // already uses for its own placeholder size.
    m_geometry.width = NotificationLayout::kMinWidth;
    m_geometry.height = font.Height() + NotificationLayout::kVerticalPadding * 2;

    XSetWindowAttributes attrs{};
    attrs.override_redirect = True; // this is *our* window - never redirect it back to ourselves as a MapRequest, and never let WindowManager tile/manage it (see the class comment)
    attrs.background_pixel = theme.surface;
    attrs.event_mask = ExposureMask;

    m_window = XCreateWindow(
        display,
        root,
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

    if (!m_window)
        return false;

    // Spec-correctness for any pager/tool that inspects window types
    // (see the class comment) - not required for Kohiko's own
    // WindowManager to leave this window alone (override-redirect
    // above already guarantees that), so failure to set this property
    // (a barely-possible XChangeProperty failure) still leaves a
    // perfectly functional, just less strictly spec-labelled, popup -
    // not worth failing Create() over.
    Atom windowTypeAtom = XInternAtom(display, "_NET_WM_WINDOW_TYPE", False);
    Atom notificationTypeAtom = XInternAtom(display, "_NET_WM_WINDOW_TYPE_NOTIFICATION", False);

    XChangeProperty(
        display, m_window, windowTypeAtom, XA_ATOM, 32,
        PropModeReplace, reinterpret_cast<unsigned char*>(&notificationTypeAtom), 1
    );

    m_gc = XCreateGC(display, m_window, 0, nullptr);

    m_xftDraw = XftDrawCreate(
        display,
        m_window,
        DefaultVisual(display, screen),
        DefaultColormap(display, screen));

    return true;
}

void NotificationPopup::Show(
    const std::string& text,
    const Point& topLeft,
    std::chrono::steady_clock::time_point expiresAt)
{
    if (m_window == 0 || !m_font)
        return;

    m_text = text;
    m_expiresAt = expiresAt;

    int textWidth = m_font->TextWidth(text);

    m_geometry.width = NotificationLayout::ComputeWidth(textWidth + NotificationLayout::kIconSlot);
    m_geometry.height = NotificationLayout::ComputeHeight(m_font->Height());
    m_geometry.x = topLeft.x;
    m_geometry.y = topLeft.y;

    Present();
}

void NotificationPopup::Present()
{
    XMoveResizeWindow(m_display, m_window, m_geometry.x, m_geometry.y,
                      m_geometry.width, m_geometry.height);
    UiShapeWindow(m_display, m_window, m_geometry.width, m_geometry.height, 11);
    XMapRaised(m_display, m_window);
    Redraw();
}

namespace
{
std::size_t NextCharacter(std::string_view text, std::size_t offset)
{
    ++offset;
    while (offset < text.size() && (static_cast<unsigned char>(text[offset]) & 0xc0) == 0x80)
        ++offset;
    return offset;
}

std::size_t PreviousCharacter(std::string_view text, std::size_t offset)
{
    --offset;
    while (offset && (static_cast<unsigned char>(text[offset]) & 0xc0) == 0x80)
        --offset;
    return offset;
}

std::string Fit(const Font& font, std::string text, int width, bool more = false)
{
    if (!more && font.TextWidth(text) <= width) return text;
    while (!text.empty() && font.TextWidth(text + "…") > width)
        text.resize(PreviousCharacter(text, text.size()));
    return text + "…";
}

std::vector<std::string> Wrap(const Font& font, const std::string& text, int width, int maxLines)
{
    std::vector<std::string> lines;
    for (std::size_t start = 0; start < text.size() && int(lines.size()) < maxLines;)
    {
        std::size_t end = start;
        std::size_t lastSpace = std::string::npos;
        while (end < text.size() && text[end] != '\n')
        {
            auto next = NextCharacter(text, end);
            if (end != start && font.TextWidth(text.substr(start, next - start)) > width) break;
            if (text[end] == ' ') lastSpace = end;
            end = next;
        }
        if (end < text.size() && text[end] != '\n' && lastSpace != text.npos && lastSpace > start)
            end = lastSpace;
        lines.push_back(text.substr(start, end - start));
        start = end;
        while (start < text.size() && text[start] == ' ') ++start;
        if (start < text.size() && text[start] == '\n') ++start;
        if (start < text.size() && int(lines.size()) == maxLines)
            lines.back() = Fit(font, lines.back(), width, true);
    }
    return lines;
}

void DrawImage(cairo_t* cr, cairo_surface_t* surface, const Rect& rect, double radius)
{
    if (!surface || cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS) return;
    const int w = cairo_image_surface_get_width(surface);
    const int h = cairo_image_surface_get_height(surface);
    if (!w || !h) return;
    const auto scale = std::min(double(rect.width) / w, double(rect.height) / h);
    cairo_save(cr);
    UiRoundedPath(cr, rect, radius);
    cairo_clip(cr);
    cairo_translate(cr, rect.x + (rect.width - scale * w) / 2,
                        rect.y + (rect.height - scale * h) / 2);
    cairo_scale(cr, scale, scale);
    cairo_set_source_surface(cr, surface, 0, 0);
    cairo_paint(cr);
    cairo_restore(cr);
    cairo_surface_flush(cairo_get_target(cr));
}
}

namespace
{
cairo_surface_t* LoadAppIcon(const std::string& path)
{
    std::error_code error;
    if (path.empty() || std::filesystem::file_size(path, error) > 256 * 1024 || error) return nullptr;
    if (!path.ends_with(".svg") && !path.ends_with(".svgz"))
        return path.ends_with(".png") ? cairo_image_surface_create_from_png(path.c_str()) : nullptr;
    auto* handle = rsvg_handle_new_from_file(path.c_str(), nullptr);
    if (!handle) return nullptr;
    auto* surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 48, 48);
    auto* cr = cairo_create(surface);
    const RsvgRectangle viewport{0, 0, 48, 48};
    const bool rendered = rsvg_handle_render_document(handle, cr, &viewport, nullptr);
    cairo_destroy(cr);
    g_object_unref(handle);
    if (rendered) return surface;
    cairo_surface_destroy(surface);
    return nullptr;
}
}

void NotificationPopup::ShowDesktop(DesktopNotification content, const Rect& monitor, Font& heading,
                                    std::chrono::steady_clock::time_point expiresAt)
{
    m_desktop = std::move(content);
    XSelectInput(m_display, m_window, ExposureMask | ButtonPressMask);
    m_expiresAt = expiresAt;
    if (m_appIcon) cairo_surface_destroy(m_appIcon);
    m_appIcon = LoadAppIcon(m_desktop->iconPath);
    m_heading = &heading;
    if (m_appIcon && cairo_surface_status(m_appIcon) != CAIRO_STATUS_SUCCESS)
    {
        cairo_surface_destroy(m_appIcon);
        m_appIcon = nullptr;
    }
    LayoutDesktop(monitor.width - 2 * NotificationLayout::kMargin, monitor.height - 2 * NotificationLayout::kMargin);
    m_geometry = NotificationLayout::ComputeRect(monitor, m_geometry.width, m_geometry.height, 0);
    Present();
}

void NotificationPopup::LayoutDesktop(int maxWidth, int maxHeight)
{
    m_geometry.width = std::max(1, std::min(maxWidth, 392));
    const int width = m_geometry.width, row = m_font->Height();
    m_close = {width - 35, 10, 25, 25};
    m_textX = width >= 250 ? 62 : 13;
    m_imageBox = m_desktop->image && width >= 290 ? Rect{width - 66, 39, 52, 52} : Rect{};
    const int bodyWidth = (m_imageBox.width ? m_imageBox.x - 10 : width - 14) - m_textX;
    const int actionHeight = m_desktop->actions.empty() ? 0 : 36;
    const int maxLines = std::clamp((maxHeight - 36 - actionHeight) / std::max(1, row) - 2, 0, 4);
    m_bodyLines = Wrap(*m_font, m_desktop->body, bodyWidth, maxLines);
    int bottom = std::max(64, 16 + row * (2 + int(m_bodyLines.size())) + 7);
    if (m_imageBox.width) bottom = std::max(bottom, m_imageBox.Bottom() + 10);
    m_buttons.clear();
    int x = m_textX;
    for (std::size_t i = 0; i < m_desktop->actions.size() && bottom + 32 <= maxHeight; ++i)
    {
        const auto& action = m_desktop->actions[i];
        if (action.key == "default") continue;
        const int buttonWidth = std::min({152, m_font->TextWidth(action.label) + 22, width - x - 13});
        if (buttonWidth < 48) break;
        m_buttons.push_back({{x, bottom, buttonWidth, 27}, i});
        x += buttonWidth + 6;
    }
    m_geometry.height = std::max(1, std::min(maxHeight, bottom + (m_buttons.empty() ? 0 : 37)));
}

std::optional<std::string> NotificationPopup::Click(Point point) const
{
    if (!m_desktop) return std::nullopt;
    if (m_close.Contains(point)) return std::string{};
    for (auto [rect, index] : m_buttons)
        if (rect.Contains(point)) return m_desktop->actions[index].key;
    for (const auto& action : m_desktop->actions)
        if (action.key == "default") return action.key;
    return std::nullopt;
}

void NotificationPopup::SetTheme(const UiTheme& theme)
{
    m_theme = theme;
    Redraw();
}

void NotificationPopup::DrawDesktop()
{
    auto& data = *m_desktop;
    auto* cr = UiPaintFrame::Context(m_window);
    if (m_textX == 62)
    {
        Rect box{13, 13, 38, 38};
        UiRound(m_display, m_window, m_gc, box, m_theme.surfaceActive, 9);
        if (m_appIcon) DrawImage(cr, m_appIcon, box.Shrunk(4), 4);
        else UiSymbol(m_display, m_window, m_gc, box.Shrunk(7), "bell", m_theme.accent);
    }
    UiRound(m_display, m_window, m_gc, m_close, m_theme.surfaceHover, 7);
    UiSymbol(m_display, m_window, m_gc, m_close.Shrunk(5), "window-close", m_theme.foreground);
    if (m_imageBox.width && data.image)
    {
        auto* surface = cairo_image_surface_create_for_data(
            reinterpret_cast<unsigned char*>(data.image.pixels.data()),
            CAIRO_FORMAT_ARGB32, data.image.width, data.image.height, data.image.width * 4);
        DrawImage(cr, surface, m_imageBox, 9);
        cairo_surface_destroy(surface);
    }
    auto visual = DefaultVisual(m_display, m_screen);
    auto map = DefaultColormap(m_display, m_screen);
    TextColor fg(m_display, visual, map, m_theme.foreground);
    TextColor muted(m_display, visual, map, m_theme.muted);
    TextColor accent(m_display, visual, map, m_theme.accent);
    const int row = m_font->Height();
    int y = 13 + m_font->Ascent();
    m_font->DrawString(m_xftDraw, m_textX, y,
                      Fit(*m_font, data.application, m_close.x - m_textX - 6), accent.Get());
    y += row + 3;
    const int textWidth = (m_imageBox.width ? m_imageBox.x - 10 : m_geometry.width - 14) - m_textX;
    m_heading->DrawString(m_xftDraw, m_textX, y, Fit(*m_heading, data.title, textWidth), fg.Get());
    for (const auto& line : m_bodyLines)
    {
        y += row;
        m_font->DrawString(m_xftDraw, m_textX, y, line, muted.Get());
    }
    for (auto [rect, index] : m_buttons)
    {
        UiRound(m_display, m_window, m_gc, rect, m_theme.surfaceActive, 6);
        m_font->DrawString(m_xftDraw, rect.x + 11, rect.y + (rect.height - row) / 2 + m_font->Ascent(),
                          Fit(*m_font, data.actions[index].label, rect.width - 22), fg.Get());
    }
}

void NotificationPopup::MoveTo(
    const Point& topLeft)
{
    if (m_window == 0)
        return;

    m_geometry.x = topLeft.x;
    m_geometry.y = topLeft.y;

    XMoveWindow(m_display, m_window, m_geometry.x, m_geometry.y);

    // See the destructor's own comment - an idle host process may
    // never otherwise flush this.
    XFlush(m_display);
}

void NotificationPopup::Hide()
{
    if (m_window == 0)
        return;

    XUnmapWindow(m_display, m_window);

    // See the destructor's own comment - an idle host process may
    // never otherwise flush this.
    XFlush(m_display);
}

void NotificationPopup::Redraw()
{
    if (m_window == 0 || !m_xftDraw || !m_font)
        return;

    const int height = m_geometry.height, width = m_geometry.width;
    UiPaintFrame frame(m_display, m_window, DefaultVisual(m_display, m_screen), width, height);
    UiRound(m_display, m_window, m_gc, {0, 0, width, height}, m_theme.background, 0);
    UiRound(m_display, m_window, m_gc, {0, 0, width, height}, m_theme.border, 11);
    UiRound(m_display, m_window, m_gc, {1, 1, width - 2, height - 2}, m_theme.surface, 10);
    if (m_desktop)
    {
        DrawDesktop();
        XFlush(m_display);
        return;
    }
    UiRound(m_display, m_window, m_gc, {8, (height - 28) / 2, 28, 28}, m_theme.surfaceActive, 7);
    UiSymbol(m_display, m_window, m_gc, {13, (height - 18) / 2, 18, 18},
             m_icon, m_theme.accent);

    TextColor textColor(
        m_display,
        DefaultVisual(m_display, m_screen),
        DefaultColormap(m_display, m_screen),
        m_theme.foreground);

    TextColor subtitle(m_display, DefaultVisual(m_display, m_screen),
                       DefaultColormap(m_display, m_screen), m_theme.muted);
    const int baseline = height - 8;

    XRectangle clip{45, 0, static_cast<unsigned short>(width - 54), static_cast<unsigned short>(height)};
    XftDrawSetClipRectangles(m_xftDraw, 0, 0, &clip, 1);
    m_font->DrawString(m_xftDraw, 45, height / 2 - 2, m_title, subtitle.Get());
    m_font->DrawString(
        m_xftDraw,
        45,
        baseline,
        m_text,
        textColor.Get());
    XftDrawSetClip(m_xftDraw, nullptr);

    XFlush(m_display);
}

void NotificationPopup::HandleExpose()
{
    Redraw();
}

::Window NotificationPopup::WindowId() const
{
    return m_window;
}

int NotificationPopup::Width() const
{
    return m_geometry.width;
}

int NotificationPopup::Height() const
{
    return m_geometry.height;
}

std::chrono::steady_clock::time_point NotificationPopup::ExpiresAt() const
{
    return m_expiresAt;
}

}
