#include "UiDrawing.h"
#include "NotificationPopup.h"

#include "NotificationLayout.h"

#include <X11/Xatom.h>
#include <array>
#include <deque>
#include <filesystem>
#include <fstream>

namespace Kohiko
{

NotificationPopup::NotificationPopup()
{
}

NotificationPopup::~NotificationPopup()
{
    if (!m_display)
        return;

    if (m_xftDraw)
        XftDrawDestroy(m_xftDraw);

    if (m_backing)
        XFreePixmap(m_display, m_backing);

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
    const UiTheme& theme, std::string title, std::string icon,
    std::shared_ptr<cairo_surface_t> badge)
{
    if (!display || !font.IsLoaded())
        return false;

    m_display = display;
    m_screen = screen;
    m_font = &font;
    m_theme = theme;
    m_title = std::move(title);
    m_icon = std::move(icon);
    m_badge = std::move(badge);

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
    if (!m_window || !m_font)
        return;
    PrepareText(text, topLeft);
    Resume(expiresAt);
}

void NotificationPopup::PrepareText(const std::string& text, const Point& topLeft)
{
    m_text = text;

    int textWidth = m_font->TextWidth(text);

    m_geometry.width = NotificationLayout::ComputeWidth(textWidth + NotificationLayout::kIconSlot);
    m_geometry.height = NotificationLayout::ComputeHeight(m_font->Height());
    m_geometry.x = topLeft.x;
    m_geometry.y = topLeft.y;
}

void NotificationPopup::Resume(std::chrono::steady_clock::time_point expiresAt)
{
    if (!m_window || !m_font)
        return;
    m_expiresAt = expiresAt;
    Present();
}

void NotificationPopup::Present()
{
    XMoveResizeWindow(m_display, m_window, m_geometry.x, m_geometry.y,
                      m_geometry.width, m_geometry.height);
    UiShapeWindow(m_display, m_window, m_geometry.width, m_geometry.height, 11);
    if (m_desktop)
        PaintDesktopBacking();
    XMapRaised(m_display, m_window);
    m_mapped = true;
    if (m_desktop)
        XFlush(m_display);
    else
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
    if (width <= 0) return {};
    if (!more && font.TextWidth(text) <= width) return text;
    if (font.TextWidth("…") > width) return {};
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
using Surface = std::shared_ptr<cairo_surface_t>;

Surface OwnSurface(cairo_surface_t* surface)
{
    return {surface, cairo_surface_destroy};
}

bool SmallPng(const std::string& path)
{
    std::ifstream file(path, std::ios::binary);
    std::array<unsigned char, 24> header{};
    if (!file.read(reinterpret_cast<char*>(header.data()), header.size()) ||
        std::string_view(reinterpret_cast<char*>(header.data() + 12), 4) != "IHDR")
        return false;
    auto bounded = [&header](std::size_t offset)
    {
        const auto dimension = (std::uint32_t(header[offset]) << 24) |
                               (std::uint32_t(header[offset + 1]) << 16) |
                               (std::uint32_t(header[offset + 2]) << 8) | header[offset + 3];
        return dimension > 0 && dimension <= 512;
    };
    return bounded(16) && bounded(20);
}

Surface RasterizeAppIcon(const std::string& path)
{
    using namespace NotificationLayout;
    auto surface = OwnSurface(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, kDeskIcon, kDeskIcon));
    auto* cr = cairo_create(surface.get());
    bool ok = false;
    if (path.ends_with(".png") && SmallPng(path))
    {
        auto original = OwnSurface(cairo_image_surface_create_from_png(path.c_str()));
        ok = cairo_surface_status(original.get()) == CAIRO_STATUS_SUCCESS;
        if (ok) DrawImage(cr, original.get(), {0, 0, kDeskIcon, kDeskIcon}, 0);
    }
    else if (path.ends_with(".svg") || path.ends_with(".svgz"))
    {
        if (auto* handle = rsvg_handle_new_from_file(path.c_str(), nullptr))
        {
            const RsvgRectangle viewport{0, 0, kDeskIcon, kDeskIcon};
            ok = rsvg_handle_render_document(handle, cr, &viewport, nullptr);
            g_object_unref(handle);
        }
    }
    cairo_destroy(cr);
    return ok ? surface : Surface{};
}

Surface AppIcon(const std::string& path)
{
    if (path.empty()) return {};
    std::error_code error;
    const auto bytes = std::filesystem::file_size(path, error);
    if (error || bytes > 256 * 1024) return {};
    const auto modified = std::filesystem::last_write_time(path, error);
    if (error) return {};
    struct CachedIcon
    {
        std::string path;
        std::uintmax_t bytes;
        std::filesystem::file_time_type modified;
        Surface pixels;
    };
    static std::deque<CachedIcon> icons;
    auto existing = std::find_if(icons.begin(), icons.end(), [&](const auto& icon)
        { return icon.path == path && icon.bytes == bytes && icon.modified == modified; });
    if (existing != icons.end())
    {
        auto icon = std::move(*existing);
        icons.erase(existing);
        icons.push_front(std::move(icon));
    }
    else
    {
        if (icons.size() == 16) icons.pop_back();
        icons.push_front({path, bytes, modified, RasterizeAppIcon(path)});
    }
    return icons.front().pixels;
}
}

void NotificationPopup::PrepareDesktop(DesktopNotification content, const Rect& monitor, Font& heading)
{
    m_avatar.reset();
    m_desktop = std::move(content);
    XSelectInput(m_display, m_window, ButtonPressMask);
    m_heading = &heading;
    m_appIcon = AppIcon(m_desktop->iconPath);
    const auto& image = m_desktop->image;
    if (image)
    {
        m_avatar = OwnSurface(cairo_image_surface_create_for_data(
            reinterpret_cast<unsigned char*>(m_desktop->image.pixels.data()),
            CAIRO_FORMAT_ARGB32, image.width, image.height, image.width * 4));
        if (cairo_surface_status(m_avatar.get()) != CAIRO_STATUS_SUCCESS)
            m_avatar.reset();
    }
    ConstrainTo(monitor);
}

void NotificationPopup::ConstrainTo(const Rect& monitor)
{
    if (m_desktop)
    {
        m_maxWidth = monitor.width - 2 * NotificationLayout::kMargin;
        m_maxHeight = monitor.height - 2 * NotificationLayout::kMargin;
        LayoutDesktop(m_maxWidth, m_maxHeight);
    }
    m_geometry = NotificationLayout::ComputeRect(monitor, m_geometry.width, m_geometry.height, 0);
}

void NotificationPopup::LayoutDesktop(int maxWidth, int maxHeight)
{
    using namespace NotificationLayout;
    const auto& data = *m_desktop;
    const int pad = kDeskPadding, gap = kDeskGap;
    const int row = std::max(m_font->Height(), m_heading->Height());
    const bool showIcon = maxWidth >= 110 && m_appIcon;
    const bool showAvatar = maxWidth >= 110 && m_avatar;
    const int assets = (showIcon ? kDeskIcon + gap : 0) + (showAvatar ? kDeskAvatar + gap : 0);
    const auto& sender = data.title == data.application ? std::string{} : data.title;
    const auto app = data.application + (data.application.empty() || sender.empty() ? "" : " · ");
    const int headerWidth = m_font->TextWidth(app) + m_heading->TextWidth(sender);
    int naturalBody = 0;
    for (std::size_t at = 0; at < data.body.size();)
    {
        const auto end = data.body.find('\n', at);
        naturalBody = std::max(naturalBody, m_font->TextWidth(data.body.substr(at, end - at)));
        if (end == data.body.npos) break;
        at = end + 1;
    }
    int naturalActions = 0;
    for (const auto& action : data.actions)
        if (action.key != "default")
            naturalActions += std::clamp(m_font->TextWidth(action.label) + 18, 48, 148) + gap;
    const int closeSlot = kDeskClose + gap;
    m_geometry.width = DesktopWidth(2 * pad + std::max({
        assets + headerWidth + closeSlot, assets + naturalBody, naturalActions - gap}), maxWidth);
    const int width = m_geometry.width;
    m_textX = std::min(pad + assets, width);
    m_close = {std::max(0, width - pad - kDeskClose), pad, std::min(width, kDeskClose), kDeskClose};
    const int textWidth = std::max(0, width - pad - m_textX);
    const int labelWidth = std::max(0, m_close.x - gap - m_textX);
    m_appLabel = Fit(*m_font, app, sender.empty() ? labelWidth :
        std::max(0, labelWidth - std::min(labelWidth / 2, m_heading->TextWidth(sender))));
    m_senderX = m_textX + m_font->TextWidth(m_appLabel);
    m_senderLabel = Fit(*m_heading, sender, labelWidth - (m_senderX - m_textX));
    const bool header = !m_appLabel.empty() || !m_senderLabel.empty();

    m_buttons.clear();
    int actionX = pad, actionY = 0;
    for (std::size_t i = 0; i < data.actions.size(); ++i)
    {
        const auto& action = data.actions[i];
        if (action.key == "default") continue;
        const int buttonWidth = std::min(width - 2 * pad,
                                        std::clamp(m_font->TextWidth(action.label) + 18, 48, 148));
        if (buttonWidth < 24) break;
        if (actionX + buttonWidth > width - pad)
        {
            actionX = pad;
            actionY += kDeskActionHeight + gap;
        }
        if (actionY + kDeskActionHeight + 2 * pad + kDeskClose + gap > maxHeight) break;
        m_buttons.push_back({{actionX, actionY, buttonWidth, kDeskActionHeight}, i});
        actionX += buttonWidth + gap;
    }
    const int actionHeight = m_buttons.empty() ? 0 : m_buttons.back().first.Bottom() + gap;
    const int headerHeight = header ? row : 0;
    const int bodyGap = header && !data.body.empty() ? 2 : 0;
    // Without a header the first body row sits beside the close button.
    const int bodyWidth = header ? textWidth : labelWidth;
    const int spaceForBody = maxHeight - 2 * pad - headerHeight - bodyGap - actionHeight;
    m_bodyLines = bodyWidth > 0 ? Wrap(*m_font, data.body, bodyWidth,
                                      std::clamp(spaceForBody / std::max(1, m_font->Height()), 0, 6))
                               : std::vector<std::string>{};
    const int mediaHeight = showAvatar ? kDeskAvatar : showIcon ? kDeskIcon : 0;
    const int textHeight = headerHeight + (m_bodyLines.empty() ? 0 : bodyGap) +
                           int(m_bodyLines.size()) * m_font->Height();
    const int topHeight = std::max({kDeskClose, mediaHeight, textHeight});
    m_textY = pad + (topHeight - textHeight) / 2;
    m_bodyY = m_textY + headerHeight + bodyGap;
    m_iconBox = showIcon ? Rect{pad, pad + (mediaHeight - kDeskIcon) / 2, kDeskIcon, kDeskIcon} : Rect{};
    m_imageBox = showAvatar ? Rect{pad + (showIcon ? kDeskIcon + gap : 0),
                                  pad, kDeskAvatar, kDeskAvatar} : Rect{};
    for (auto& [button, index] : m_buttons)
        button.y += pad + topHeight + gap;
    m_geometry.height = std::max(1, std::min(maxHeight, std::max(kDeskMinHeight, 2 * pad + topHeight + actionHeight)));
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
    if (m_desktop)
    {
        LayoutDesktop(m_maxWidth, m_maxHeight);
        if (m_mapped)
            Present();
    }
    else if (m_mapped)
        Redraw();
}

void NotificationPopup::PaintDesktopBacking()
{
    auto* visual = DefaultVisual(m_display, m_screen);
    const int width = m_geometry.width, height = m_geometry.height;
    const auto pixmap = XCreatePixmap(m_display, m_window, width, height, DefaultDepth(m_display, m_screen));
    XftDrawChange(m_xftDraw, pixmap);
    if (m_backing)
        XFreePixmap(m_display, m_backing);
    m_backing = pixmap;
    {
        UiPaintFrame frame(m_display, m_backing, visual, width, height);
        UiRound(m_display, m_backing, m_gc, {0, 0, width, height}, m_theme.background, 0);
        UiRound(m_display, m_backing, m_gc, {0, 0, width, height}, m_theme.border, 9);
        UiRound(m_display, m_backing, m_gc, {1, 1, width - 2, height - 2}, m_theme.surface, 8);
        DrawDesktop();
    }
    XSetWindowBackgroundPixmap(m_display, m_window, m_backing);
    XClearWindow(m_display, m_window);
}

void NotificationPopup::DrawDesktop()
{
    auto* cr = UiPaintFrame::Context(m_backing);
    if (m_iconBox.width) DrawImage(cr, m_appIcon.get(), m_iconBox, 6);
    if (m_imageBox.width) DrawImage(cr, m_avatar.get(), m_imageBox, 8);
    UiRound(m_display, m_backing, m_gc, m_close, m_theme.surfaceHover, 6);
    UiSymbol(m_display, m_backing, m_gc, m_close.Shrunk(5), "window-close", m_theme.foreground);
    auto* visual = DefaultVisual(m_display, m_screen);
    const auto map = DefaultColormap(m_display, m_screen);
    TextColor fg(m_display, visual, map, m_theme.foreground);
    TextColor muted(m_display, visual, map, m_theme.muted);
    TextColor accent(m_display, visual, map, m_theme.accent);
    const int row = m_font->Height();
    const int header = std::max(row, m_heading->Height());
    if (!m_appLabel.empty())
        m_font->DrawString(m_xftDraw, m_textX, m_textY + (header - row) / 2 + m_font->Ascent(),
                          m_appLabel, accent.Get());
    if (!m_senderLabel.empty())
        m_heading->DrawString(m_xftDraw, m_senderX, m_textY + (header - m_heading->Height()) / 2 + m_heading->Ascent(),
                             m_senderLabel, fg.Get());
    int y = m_bodyY + m_font->Ascent();
    for (const auto& line : m_bodyLines)
    {
        m_font->DrawString(m_xftDraw, m_textX, y, line, muted.Get());
        y += row;
    }
    for (auto [rect, index] : m_buttons)
    {
        UiRound(m_display, m_backing, m_gc, rect, m_theme.surfaceActive, 6);
        m_font->DrawString(m_xftDraw, rect.x + 9, rect.y + (rect.height - row) / 2 + m_font->Ascent(),
                          Fit(*m_font, m_desktop->actions[index].label, rect.width - 18), fg.Get());
    }
}

void NotificationPopup::MoveTo(
    const Point& topLeft)
{
    if (m_window == 0 || (topLeft.x == m_geometry.x && topLeft.y == m_geometry.y))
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
    m_mapped = false;

    // See the destructor's own comment - an idle host process may
    // never otherwise flush this.
    XFlush(m_display);
}

void NotificationPopup::Redraw()
{
    if (m_window == 0 || !m_xftDraw || !m_font)
        return;

    if (m_desktop)
    {
        PaintDesktopBacking();
        XFlush(m_display);
        return;
    }
    const int height = m_geometry.height, width = m_geometry.width;
    UiPaintFrame frame(m_display, m_window, DefaultVisual(m_display, m_screen), width, height);
    UiRound(m_display, m_window, m_gc, {0, 0, width, height}, m_theme.background, 0);
    UiRound(m_display, m_window, m_gc, {0, 0, width, height}, m_theme.border, 11);
    UiRound(m_display, m_window, m_gc, {1, 1, width - 2, height - 2}, m_theme.surface, 10);
    UiRound(m_display, m_window, m_gc, {8, (height - 28) / 2, 28, 28}, m_theme.surfaceActive, 7);
    if (m_badge)
        DrawImage(UiPaintFrame::Context(m_window), m_badge.get(), {10, (height - 24) / 2, 24, 24}, 4);
    else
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
