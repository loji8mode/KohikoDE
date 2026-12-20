#include "UiPopupMenu.h"
#include "UiDrawing.h"

#include <X11/Xatom.h>
#include <X11/keysym.h>
#ifdef KOHIKO_HAVE_XRANDR
#include <X11/extensions/Xrandr.h>
#endif
#include <algorithm>

namespace Kohiko
{
namespace
{
constexpr int kTop = 43;
constexpr int kInset = 8;

Rect PopupScreen(Display* display, int screen, const Rect& anchor)
{
#ifdef KOHIKO_HAVE_XRANDR
    int eventBase = 0, errorBase = 0, major = 0, minor = 0;
    if (XRRQueryExtension(display, &eventBase, &errorBase) &&
        XRRQueryVersion(display, &major, &minor) && (major > 1 || (major == 1 && minor >= 5)))
    {
        int count = 0;
        if (auto* monitors = XRRGetMonitors(display, RootWindow(display, screen), True, &count))
        {
            Rect output{};
            for (int i = 0; i < count; ++i)
            {
                const auto& mon = monitors[i];
                Rect candidate{mon.x, mon.y, mon.width, mon.height};
                Point center{anchor.x + anchor.width / 2, anchor.y + anchor.height / 2};
                if (candidate.Contains(center))
                {
                    output = candidate;
                    break;
                }
            }
            XRRFreeMonitors(monitors);
            if (output.width > 0 && output.height > 0) return output;
        }
    }
#else
    (void)anchor;
#endif
    return {0, 0, DisplayWidth(display, screen), DisplayHeight(display, screen)};
}
}

PopupMenu::~PopupMenu() { Close(); }

void PopupMenu::SetHeading(std::string title, std::string icon)
{
    m_heading = std::move(title);
    m_icon = std::move(icon);
}

void PopupMenu::AddHeading(std::string label)
{
    Item item;
    item.label = std::move(label);
    item.heading = true;
    m_items.push_back(std::move(item));
}

void PopupMenu::AddItem(const std::string& label, std::function<void()> action, bool enabled)
{
    AddRow(label, {}, {}, {}, enabled ? std::move(action) : nullptr);
}

void PopupMenu::AddRow(std::string label, std::string icon, std::string detail, std::string actionLabel,
                      std::function<void()> action, std::optional<bool> toggle, bool stayOpen)
{
    Item item;
    item.label = std::move(label);
    item.icon = std::move(icon);
    item.detail = std::move(detail);
    item.actionLabel = std::move(actionLabel);
    item.action = std::move(action);
    item.toggle = toggle;
    item.stayOpen = stayOpen || toggle.has_value();
    m_items.push_back(std::move(item));
}

void PopupMenu::AddSlider(std::string label, float fraction, std::function<void(float)> change, int maxPercent)
{
    Item item;
    item.label = std::move(label);
    item.fraction = std::clamp(fraction, 0.0f, 1.0f);
    item.change = std::move(change);
    item.maxPercent = maxPercent;
    m_items.push_back(std::move(item));
}

void PopupMenu::AddSeparator()
{
    Item item;
    item.separator = true;
    m_items.push_back(std::move(item));
}

int PopupMenu::Height(const Item& item) const
{
    if (item.separator) return 9;
    if (item.heading) return 25;
    return std::max(item.detail.empty() ? 34 : 46, m_font.Height() * (item.detail.empty() ? 1 : 2) + 8);
}

void PopupMenu::SetBuilder(std::function<void(PopupMenu&)> builder)
{
    m_builder = std::move(builder);
    m_items.clear();
    if (m_builder) m_builder(*this);
}

Rect PopupMenu::Bounds(int contentHeight) const
{
    const auto& output = m_output;
    const int width = std::min(332, output.width - 12);
    const int height = std::min(kTop + contentHeight + kInset, std::min(530, output.height - 12));
    const int below = m_anchor.Bottom() + 6;
    const int above = m_anchor.y - height - 6;
    const int x = std::clamp(m_anchor.Right() - width, output.x + 6, output.Right() - width - 6);
    const int y = std::clamp(below + height <= output.Bottom() - 6 || above < output.y + 6 ? below : above,
                             output.y + 6, output.Bottom() - height - 6);
    return {x, y, width, height};
}

void PopupMenu::ResizeFrame()
{
    if (m_draw) XftDrawDestroy(m_draw);
    if (m_frame) XFreePixmap(m_display, m_frame);
    m_frame = XCreatePixmap(m_display, m_window, m_bounds.width, m_bounds.height, DefaultDepth(m_display, m_screen));
    m_draw = XftDrawCreate(m_display, m_frame, DefaultVisual(m_display, m_screen), DefaultColormap(m_display, m_screen));
}

void PopupMenu::Refresh()
{
    if (!IsOpen() || !m_builder) return;
    auto old = std::move(m_items);
    m_items.clear();
    m_builder(*this);
    bool structure = old.size() != m_items.size();
    auto equal = [](const Item& a, const Item& b) {
        return a.label == b.label && a.icon == b.icon && a.detail == b.detail &&
            a.actionLabel == b.actionLabel && a.toggle == b.toggle && a.heading == b.heading &&
            a.separator == b.separator && a.fraction == b.fraction && a.maxPercent == b.maxPercent &&
            bool(a.action) == bool(b.action) && bool(a.change) == bool(b.change);
    };
    int height = 0, first = m_bounds.height, last = 0;
    for (std::size_t i = 0; i < m_items.size(); ++i)
    {
        const int row = Height(m_items[i]);
        if (i >= old.size() || Height(old[i]) != row) structure = true;
        if (structure || !equal(old[i], m_items[i]))
        {
            const int y = kTop + height - m_offset;
            first = std::min(first, y);
            last = y + row;
        }
        height += row;
    }
    auto targetChanged = [&](int idx) {
        return idx >= 0 && (idx >= int(old.size()) || idx >= int(m_items.size()) ||
            old[idx].label != m_items[idx].label || bool(old[idx].change) != bool(m_items[idx].change));
    };
    if (targetChanged(m_pressed)) m_pressed = -1;
    if (targetChanged(m_hovered)) m_hovered = -1;
    m_contentHeight = height;
    if (structure)
    {
        const auto bounds = Bounds(height);
        if (m_bounds != bounds)
        {
            m_bounds = bounds;
            XMoveResizeWindow(m_display, m_window, bounds.x, bounds.y, bounds.width, bounds.height);
            UiShapeWindow(m_display, m_window, bounds.width, bounds.height, 10);
            ResizeFrame();
        }
        m_offset = std::clamp(m_offset, 0, std::max(0, kTop + height + kInset - m_bounds.height));
        Draw();
    }
    else if (first < last && last > kTop && first < m_bounds.height)
    {
        first = std::max(first, kTop);
        Draw({0, first, m_bounds.width, std::min(last, m_bounds.height) - first});
    }
}

bool PopupMenu::Show(Display* d, int screen, ::Window anchor, const Config& config)
{
    if (m_items.empty() || IsOpen()) return false;
    m_display = d;
    m_screen = screen;
    ::Window root = RootWindow(d, screen), child;
    XWindowAttributes anchorAttrs{};
    if (!XGetWindowAttributes(d, anchor, &anchorAttrs) ||
        !XTranslateCoordinates(d, anchor, root, 0, 0, &m_anchor.x, &m_anchor.y, &child))
        return false;
    m_anchor.width = anchorAttrs.width;
    m_anchor.height = anchorAttrs.height;
    m_theme = UiTheme::From(config);
    m_font.Load(d, screen, NativeFont(config, 13));
    m_title.Load(d, screen, NativeFont(config, 15, "semibold"));
    for (const auto& item : m_items) m_contentHeight += Height(item);
    m_output = PopupScreen(d, screen, m_anchor);
    if (m_output.width < 160 || m_output.height < 100) return false;
    m_bounds = Bounds(m_contentHeight);
    const auto [x, y, width, height] = m_bounds;

    XSetWindowAttributes attrs{};
    attrs.override_redirect = True;
    attrs.background_pixel = m_theme.surface;
    attrs.event_mask = ExposureMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask | KeyPressMask;
    m_window = XCreateWindow(d, root, x, y, width, height, 0, DefaultDepth(d, screen), InputOutput,
                             DefaultVisual(d, screen), CWOverrideRedirect | CWBackPixel | CWEventMask, &attrs);
    XStoreName(d, m_window, (m_heading + " tray popup").c_str());
    Atom type = XInternAtom(d, "_NET_WM_WINDOW_TYPE_POPUP_MENU", False);
    XChangeProperty(d, m_window, XInternAtom(d, "_NET_WM_WINDOW_TYPE", False), XA_ATOM, 32, PropModeReplace,
                    reinterpret_cast<const unsigned char*>(&type), 1);
    UiShapeWindow(d, m_window, width, height, 10);
    XMapRaised(d, m_window);
    if (XGrabPointer(d, m_window, False, ButtonPressMask | ButtonReleaseMask | PointerMotionMask,
                     GrabModeAsync, GrabModeAsync, None, None, CurrentTime) != GrabSuccess)
    {
        XDestroyWindow(d, m_window);
        m_window = 0;
        XFlush(d);
        return false;
    }
    m_keyboardGrab = XGrabKeyboard(d, m_window, False, GrabModeAsync, GrabModeAsync, CurrentTime) == GrabSuccess;
    m_gc = XCreateGC(d, m_window, 0, nullptr);
    XSetGraphicsExposures(d, m_gc, False);
    ResizeFrame();
    Draw();
    return true;
}

void PopupMenu::Close()
{
    if (m_window)
    {
        if (m_keyboardGrab) XUngrabKeyboard(m_display, CurrentTime);
        XUngrabPointer(m_display, CurrentTime);
        XftDrawDestroy(m_draw);
        XFreePixmap(m_display, m_frame);
        XFreeGC(m_display, m_gc);
        XDestroyWindow(m_display, m_window);
        m_window = 0;
        XFlush(m_display);
    }
    m_draw = nullptr;
    m_frame = None;
    m_font.Unload();
    m_title.Unload();
}

void PopupMenu::Draw(Rect damage)
{
    const int width = m_bounds.width, height = m_bounds.height;
    if (!damage.height) damage = {0, 0, width, height};
    UiPaintFrame frame(m_display, m_frame, DefaultVisual(m_display, m_screen), width, height);
    auto fill = [&](Rect r, unsigned color, int radius = 0) { UiRound(m_display, m_frame, m_gc, r, color, radius); };
    auto symbol = [&](Rect r, std::string_view name, unsigned color)
    {
        UiSymbol(m_display, m_frame, m_gc, r, name, color);
    };
    auto text = [&](const Font& font, int x, int y, int max, const std::string& label, unsigned color)
    {
        if (max <= x || label.empty()) return;
        XRectangle clip{short(x), short(y - font.Ascent()), static_cast<unsigned short>(max - x),
                        static_cast<unsigned short>(font.Height() + 1)};
        XftDrawSetClipRectangles(m_draw, 0, 0, &clip, 1);
        TextColor fg(m_display, DefaultVisual(m_display, m_screen), DefaultColormap(m_display, m_screen), color);
        font.DrawString(m_draw, x, y, label, fg.Get());
        XftDrawSetClip(m_draw, nullptr);
    };
    XRectangle damaged{0, short(damage.y), static_cast<unsigned short>(width),
                       static_cast<unsigned short>(damage.height)};
    XSetClipRectangles(m_display, m_gc, 0, 0, &damaged, 1, Unsorted);
    UiPaintFrame::Clip(m_frame, &damage);
    fill({0,0,width,height}, m_theme.background);
    fill({0,0,width,height}, m_theme.border, 10);
    fill({1,1,width-2,height-2}, m_theme.background, 8);
    const int topClip = std::max(kTop, damage.y);
    const int bottomClip = std::min(height - 1, damage.Bottom());
    XRectangle clip{1, short(topClip), static_cast<unsigned short>(width - 2),
                    static_cast<unsigned short>(std::max(0, bottomClip - topClip))};
    Rect viewport{clip.x, clip.y, clip.width, clip.height};
    UiPaintFrame::Clip(m_frame, &viewport);
    XSetClipRectangles(m_display, m_gc, 0, 0, &clip, 1, Unsorted);
    int y = kTop - m_offset;
    for (int i = 0; i < int(m_items.size()); ++i)
    {
        const auto& item = m_items[i];
        const int rowHeight = Height(item);
        int top = y;
        y += rowHeight;
        if (y <= topClip || top >= bottomClip) continue;
        if (item.separator)
        {
            fill({12, top + 4, width - 24, 1}, m_theme.border);
            continue;
        }
        if (item.heading)
        {
            text(m_title, 15, top + 17, width - 15, item.label, m_theme.muted);
            continue;
        }
        if (i == m_hovered && (item.action || item.change))
            fill({kInset, top + 1, width - 2 * kInset, rowHeight - 2},
                 m_pressed == i ? m_theme.surfaceActive : m_theme.surfaceHover, 7);
        if (item.change)
        {
            const int track = width - 145;
            text(m_font, 16, top + 21, 80, item.label, m_theme.foreground);
            fill({84, top + 16, track, 4}, m_theme.border, 2);
            const int current = int(track * item.fraction);
            fill({84, top + 16, current, 4}, m_theme.accent, 2);
            fill({79 + current, top + 13, 10, 10}, m_theme.accent, 5);
            text(m_font, width - 51, top + 21, width - 12,
                 std::to_string(int(item.fraction * item.maxPercent + .5f)) + "%", m_theme.muted);
            continue;
        }
        int left = 16, right = width - 16;
        if (!item.icon.empty())
        {
            fill({13, top + (rowHeight - 27) / 2, 27, 27}, m_theme.surfaceActive, 6);
            symbol({18, top + (rowHeight - 17) / 2, 17, 17}, item.icon, m_theme.accent);
            left = 49;
        }
        if (item.toggle)
        {
            const int knobY = top + (rowHeight - 20) / 2;
            fill({right - 37, knobY, 37, 20}, *item.toggle ? m_theme.accent : m_theme.border, 10);
            fill({right - (*item.toggle ? 17 : 34), knobY + 3, 14, 14},
                 *item.toggle ? m_theme.accentForeground : m_theme.foreground, 7);
            right -= 45;
        }
        else if (!item.actionLabel.empty())
        {
            const int size = std::clamp(m_font.TextWidth(item.actionLabel) + 18, 62, 109);
            fill({right - size, top + (rowHeight - 24) / 2, size, 24}, m_theme.surface, 6);
            text(m_font, right - size + 9, top + rowHeight / 2 + m_font.Ascent() / 2,
                 right - 6, item.actionLabel, item.action ? m_theme.accent : m_theme.muted);
            right -= size + 8;
        }
        const unsigned labelColor = item.action || !item.detail.empty() ? m_theme.foreground : m_theme.muted;
        if (item.detail.empty())
            text(m_font, left, top + rowHeight / 2 + m_font.Ascent() / 2, right, item.label, labelColor);
        else
        {
            text(m_title, left, top + 18, right, item.label, labelColor);
            text(m_font, left, top + 35, right, item.detail, m_theme.muted);
        }
    }
    UiPaintFrame::Clip(m_frame, nullptr);
    XSetClipMask(m_display, m_gc, None);
    if (damage.y < kTop)
    {
        fill({1, 1, width - 2, kTop - 1}, m_theme.surface, 7);
        symbol({14, 12, 19, 19}, m_icon, m_theme.accent);
        text(m_title, 44, 27, width - 14, m_heading, m_theme.foreground);
    }
    XCopyArea(m_display, m_frame, m_window, m_gc, damage.x, damage.y, damage.width, damage.height, damage.x, damage.y);
    XFlush(m_display);
}

int PopupMenu::At(int x, int y) const
{
    if (x < 0 || x >= m_bounds.width || y < kTop || y >= m_bounds.height) return -1;
    y += m_offset - kTop;
    for (int i = 0; i < int(m_items.size()); ++i)
    {
        y -= Height(m_items[i]);
        if (y < 0) return i;
    }
    return -1;
}

void PopupMenu::Scroll(int amount)
{
    m_offset = std::clamp(m_offset + amount, 0, std::max(0, kTop + m_contentHeight + kInset - m_bounds.height));
    Draw();
}

void PopupMenu::Select(int dir)
{
    const int n = int(m_items.size());
    for (int count = 0; count < n; ++count)
    {
        m_hovered = m_hovered < 0 ? (dir > 0 ? 0 : n - 1) : (m_hovered + n + dir) % n;
        if (!m_items[m_hovered].action && !m_items[m_hovered].change) continue;
        int y = kTop;
        for (int i = 0; i < m_hovered; ++i) y += Height(m_items[i]);
        const int bottom = y + Height(m_items[m_hovered]);
        Scroll(y - m_offset < kTop ? y - m_offset - kTop
            : std::max(0, bottom - m_offset - (m_bounds.height - kInset)));
        return;
    }
}

void PopupMenu::Activate(int index, int x)
{
    if (index < 0 || index >= int(m_items.size())) return;
    auto& item = m_items[index];
    if (item.change)
    {
        if (x < 0)
        {
            auto update = item.change;
            const float fraction = item.fraction;
            Close();
            update(fraction);
        }
        else
        {
            item.fraction = std::clamp(float(x - 84) / float(m_bounds.width - 145), 0.0f, 1.0f);
            item.change(item.fraction);
            Draw();
        }
    }
    else if (item.action)
    {
        auto action = item.action;
        const bool live = item.stayOpen;
        if (!live) Close();
        action();
        if (live) Refresh();
    }
}

bool PopupMenu::Handle(XEvent& e)
{
    if (!m_window || e.xany.window != m_window) return false;
    switch (e.type)
    {
        case Expose:
            if (e.xexpose.count == 0) Draw();
            break;
        case MotionNotify:
        {
            int next = At(e.xmotion.x, e.xmotion.y);
            if (next != m_hovered) { m_hovered = next; Draw(); }
            break;
        }
        case ButtonPress:
            if (!Rect{0, 0, m_bounds.width, m_bounds.height}.Contains({e.xbutton.x, e.xbutton.y}))
            {
                Close();
                break;
            }
            if (e.xbutton.button == Button4 || e.xbutton.button == Button5)
                Scroll(e.xbutton.button == Button4 ? -52 : 52);
            else if (e.xbutton.button == Button1)
            {
                m_pressed = m_hovered = At(e.xbutton.x, e.xbutton.y);
                Draw();
            }
            break;
        case ButtonRelease:
            if (e.xbutton.button == Button1)
            {
                int idx = At(e.xbutton.x, e.xbutton.y);
                int pressed = m_pressed;
                m_pressed = -1;
                if (idx == pressed) Activate(idx, e.xbutton.x);
                if (IsOpen()) Draw();
            }
            break;
        case KeyPress:
        {
            const KeySym key = XLookupKeysym(&e.xkey, 0);
            if (key == XK_Escape) Close();
            else if (key == XK_Up || key == XK_Down || key == XK_Tab)
                Select(key == XK_Up || (key == XK_Tab && (e.xkey.state & ShiftMask)) ? -1 : 1);
            else if (key == XK_Return || key == XK_space) Activate(m_hovered, -1);
            else if ((key == XK_Left || key == XK_Right) && m_hovered >= 0 && m_items[m_hovered].change)
            {
                auto& item = m_items[m_hovered];
                item.fraction = std::clamp(item.fraction + (key == XK_Left ? -.05f : .05f), 0.f, 1.f);
                item.change(item.fraction);
                Draw();
            }
            break;
        }
    }
    return true;
}
}
