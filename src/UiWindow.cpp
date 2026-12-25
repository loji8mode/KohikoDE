#include "UiWindow.h"
#include "Config.h"
#include "ConfigPath.h"
#include "UiDrawing.h"

#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>

#include <algorithm>
#include <cstdlib>
#include <poll.h>
#include <sys/inotify.h>
#include <filesystem>
#include <cstring>
#include <unistd.h>

namespace Kohiko
{

UiWindow::UiWindow() = default;

UiWindow::~UiWindow()
{
    m_retiredRoot.reset();
    m_root.reset();
    if (m_configWatch >= 0) close(m_configWatch);
    m_headingFont.Unload();
    m_titleFont.Unload();
    m_secondaryFont.Unload();
    m_font.Unload(); // Xft releases server glyphs through the live Display.
    m_iconCache.reset(); // must be destroyed before the Display it references

    if (m_xftDraw) XftDrawDestroy(m_xftDraw);
    if (m_backing) XFreePixmap(m_display, m_backing);
    if (m_gc) XFreeGC(m_display, m_gc);
    if (m_ic) XDestroyIC(m_ic);
    if (m_im) XCloseIM(m_im);
    if (m_window) XDestroyWindow(m_display, m_window);
    if (m_display && !m_borrowed) XCloseDisplay(m_display);
}

bool UiWindow::Create(const std::string& title, const std::string& wmClass, int width, int height, ::Window parent,
                      Display* shared)
{
    m_borrowed = shared != nullptr;
    m_display = shared ? shared : XOpenDisplay(nullptr);
    if (!m_display)
        return false;

    m_screen = DefaultScreen(m_display);
    m_visual = DefaultVisual(m_display, m_screen);
    m_colormap = DefaultColormap(m_display, m_screen);

    m_width = width;
    m_height = height;

    m_window = XCreateSimpleWindow(
        m_display, RootWindow(m_display, m_screen),
        0, 0, width, height, 0,
        BlackPixel(m_display, m_screen),
        m_theme.background
    );

    XSelectInput(m_display, m_window,
                 ExposureMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask | KeyPressMask |
                     StructureNotifyMask | LeaveWindowMask | FocusChangeMask);

    XStoreName(m_display, m_window, title.c_str());

    SetWindowIconFromName(m_display, m_window, wmClass);

    XClassHint* classHint = XAllocClassHint();
    if (classHint)
    {
        classHint->res_name = const_cast<char*>(wmClass.c_str());
        classHint->res_class = const_cast<char*>(wmClass.c_str());
        XSetClassHint(m_display, m_window, classHint);
        XFree(classHint);
    }

    m_wmProtocolsAtom = XInternAtom(m_display, "WM_PROTOCOLS", False);
    m_wmDeleteAtom = XInternAtom(m_display, "WM_DELETE_WINDOW", False);
    XSetWMProtocols(m_display, m_window, &m_wmDeleteAtom, 1);

    XSizeHints sizeHints{};
    sizeHints.flags = PMinSize | PSize;
    // A real floor for usable tiled/half-screen layouts, not the
    // initial preferred size - now that RebuildChrome()/RebuildPage()
    // actually respond to SetResizeHandler(), there's no reason to
    // prevent shrinking below whatever size an app happened to open
    // at.
    sizeHints.min_width = std::min(width, 420);
    sizeHints.min_height = std::min(height, 360);
    sizeHints.width = width;
    sizeHints.height = height;
    XSetWMNormalHints(m_display, m_window, &sizeHints);

    m_gc = XCreateGC(m_display, m_window, 0, nullptr);
    XSetGraphicsExposures(m_display, m_gc, False);

    ResizeBacking(width, height);

    ReadTheme();
    if (!m_borrowed)
    {
        m_configWatch = inotify_init1(IN_CLOEXEC | IN_NONBLOCK);
        if (m_configWatch >= 0)
        {
            const auto path = std::filesystem::path(ConfigPath());
            if (inotify_add_watch(m_configWatch, path.parent_path().c_str(), IN_CLOSE_WRITE | IN_MOVED_TO) >= 0)
            {
                WatchFd(m_configWatch, [this, name = path.filename().string()]
                {
                    alignas(inotify_event) char data[8192];
                    bool changed = false;
                    for (ssize_t count; (count = read(m_configWatch, data, sizeof(data))) > 0;)
                        for (ssize_t i = 0; i < count;)
                        {
                            auto* event = reinterpret_cast<inotify_event*>(data + i);
                            changed |= (event->mask & IN_Q_OVERFLOW) || (event->len && name == event->name);
                            i += sizeof(inotify_event) + event->len;
                        }
                    if (changed) ReadTheme();
                });
            }
            else
            {
                close(m_configWatch);
                m_configWatch = -1;
            }
        }
    }
    m_im = XOpenIM(m_display, nullptr, nullptr, nullptr);
    if (m_im)
        m_ic = XCreateIC(m_im, XNInputStyle, XIMPreeditNothing | XIMStatusNothing, XNClientWindow, m_window,
                         XNFocusWindow, m_window, nullptr);

    m_iconCache = std::make_unique<UiIconCache>(m_display, m_visual, m_colormap, m_window);

    if (parent) XSetTransientForHint(m_display, m_window, parent);
    XMapWindow(m_display, m_window);
    return true;
}

void UiWindow::ReadTheme()
{
    Config config;
    config.Load(ConfigPath());
    const auto palette = UiTheme::From(config);
    const auto font = NativeFont(config);
    if (m_theme == palette && m_fontPattern == font) return;
    UiTheme::Default() = m_theme = palette;
    XSetWindowBackground(m_display, m_window, m_theme.background);
    if (m_fontPattern != font)
    {
        m_fontPattern = font;
        m_font.Load(m_display, m_screen, font);
        m_headingFont.Load(m_display, m_screen, NativeFont(config, 15, "semibold"));
        m_titleFont.Load(m_display, m_screen, NativeFont(config, 23, "bold"));
        m_secondaryFont.Load(m_display, m_screen, NativeFont(config, 12));
    }
    if (m_iconCache) m_iconCache->Invalidate();
    if (m_resizeHandler && !Pressed()) m_resizeHandler(m_width, m_height);
    RequestRedraw();
}

bool UiWindow::Focused(const Widget& widget) const
{
    if (m_focusedWidget == &widget) return true;
    if (m_tab < 0) return false;
    auto controls = Controls();
    return m_tab < int(controls.size()) && controls[m_tab] == &widget;
}

void UiWindow::DrawStyled(const Rect& rect, const std::string& text, std::uint32_t color, TextStyle style)
{
    const Font& font = style == TextStyle::Title ? m_titleFont
        : style == TextStyle::Heading ? m_headingFont : style == TextStyle::Secondary ? m_secondaryFont : m_font;
    if (rect.width < 1 || rect.height < 1) return;
    SetClip(rect);
    TextColor paint(m_display, m_visual, m_colormap, color);
    font.DrawString(m_xftDraw, rect.x, rect.y + (rect.height - font.Height()) / 2 + font.Ascent(), text, paint.Get());
    ClearClip();
}

void UiWindow::ResizeBacking(int width, int height)
{
    if (m_xftDraw) { XftDrawDestroy(m_xftDraw); m_xftDraw = nullptr; }
    if (m_backing) { XFreePixmap(m_display, m_backing); m_backing = 0; }

    m_backing = XCreatePixmap(m_display, m_window, width, height, DefaultDepth(m_display, m_screen));
    m_xftDraw = XftDrawCreate(m_display, m_backing, m_visual, m_colormap);

    m_width = width;
    m_height = height;
}

void UiWindow::SetRoot(std::unique_ptr<Widget> root)
{
    ClearFocus();
    m_tab = -1;
    m_pressedWidget = nullptr;

    // See ScrollView::SetContent()'s comment for why this can't just
    // be `m_root = std::move(root);` - RebuildChrome()-style callers
    // can end up here from inside a widget callback that's part of
    // the very tree m_root points at.
    m_retiredRoot.reset();
    m_retiredRoot = std::move(m_root);

    m_root = std::move(root);
    m_dirty = true;
}

void UiWindow::SetFocus(Widget* widget)
{
    m_clip.Cancel();
    if (widget == m_focusedWidget)
        return;

    if (m_focusedWidget)
        m_focusedWidget->OnBlur();

    m_focusedWidget = (widget && widget->WantsFocus()) ? widget : nullptr;

    if (m_focusedWidget)
        m_focusedWidget->OnFocus();

    m_dirty = true;
}

void UiWindow::HideTip()
{
    if (m_tipTimer) CancelInterval(m_tipTimer);
    m_tipTimer = 0;
    if (!m_tip.empty()) m_dirty = true;
    m_tip.clear();
}

void UiWindow::ClearFocus()
{
    HideTip();
    m_clip.Cancel();
    if (m_focusedWidget)
    {
        m_focusedWidget->OnBlur();
        m_focusedWidget = nullptr;
    }
}

void UiWindow::WatchFd(int fd, FdCallback callback)
{
    if (fd < 0) return;
    for (auto& watch : m_fdWatches)
        if (watch.fd == fd || watch.fd < 0)
        {
            watch = {fd, std::move(callback)};
            return;
        }
    m_fdWatches.push_back({fd, std::move(callback)});
}

void UiWindow::UnwatchFd(int fd)
{
    for (auto& watch : m_fdWatches)
        if (watch.fd == fd) watch.fd = -1;
}

UiWindow::TimerId UiWindow::SetInterval(int intervalMs, TimerCallback callback)
{
    TimerId id = m_nextTimerId++;

    m_timers.push_back({
        std::chrono::milliseconds(intervalMs),
        std::chrono::steady_clock::now() + std::chrono::milliseconds(intervalMs),
        std::move(callback),
        id,
        false
    });

    return id;
}

void UiWindow::CancelInterval(TimerId id)
{
    // Only flagged: this may be running inside that very timer's
    // callback, inside Run()'s loop over m_timers. Run() erases it.
    for (Timer& timer : m_timers)
    {
        if (timer.id == id)
            timer.cancelled = true;
    }
}

void UiWindow::RaiseAndFocus()
{
    XMapRaised(m_display, m_window);
    XSetInputFocus(m_display, m_window, RevertToParent, CurrentTime);
    XFlush(m_display);
}

// --- drawing -----------------------------------------------------------------

void UiWindow::FillRect(const Rect& rect, std::uint32_t colorHex)
{
    if (rect.width <= 0 || rect.height <= 0)
        return;

    XSetForeground(m_display, m_gc, colorHex);
    XFillRectangle(m_display, m_backing, m_gc, rect.x, rect.y, rect.width, rect.height);
}

void UiWindow::FillRoundedRect(const Rect& rect, std::uint32_t colorHex, int radius)
{
    UiRound(m_display, m_backing, m_gc, rect, colorHex, radius);
}

void UiWindow::DrawBorder(const Rect& rect, std::uint32_t colorHex, int thickness, int radius)
{
    auto* cr = UiPaintFrame::Context(m_backing);
    if (!cr || rect.width <= thickness || rect.height <= thickness) return;
    cairo_save(cr);
    cairo_translate(cr, thickness / 2.0, thickness / 2.0);
    UiColor(cr, colorHex);
    cairo_set_line_width(cr, thickness);
    Rect path{rect.x, rect.y, rect.width - thickness, rect.height - thickness};
    UiRoundedPath(cr, path, radius);
    cairo_stroke(cr);
    cairo_restore(cr);
    cairo_surface_flush(cairo_get_target(cr));
}

void UiWindow::DrawText(int x, int baseline, const std::string& utf8Text, std::uint32_t colorHex)
{
    TextColor color(m_display, m_visual, m_colormap, colorHex);
    m_font.DrawString(m_xftDraw, x, baseline, utf8Text, color.Get());
}

void UiWindow::DrawTextClipped(const Rect& rect, const std::string& utf8Text, std::uint32_t colorHex, Label::Align align)
{
    SetClip(rect);

    int textWidth = m_font.TextWidth(utf8Text);
    int baseline = rect.y + (rect.height + m_font.Ascent()) / 2 - m_font.Height() / 4;

    int x = rect.x;
    if (align == Label::Align::Center)
        x = rect.x + (rect.width - textWidth) / 2;
    else if (align == Label::Align::Right)
        x = rect.Right() - textWidth;

    DrawText(x, baseline, utf8Text, colorHex);
    ClearClip();
}

void UiWindow::DrawIcon(const Rect& rect, const std::string& iconName, bool application)
{
    int size = std::min(rect.width, rect.height);
    if (size <= 0)
        return;

    const bool internal = !application && !UiIconName(iconName).empty();
    if (internal)
    {
        UiSymbol(m_display, m_backing, m_gc, rect, iconName, m_theme.accent);
        return;
    }

    if (auto* cr = PaintContext())
    {
        if (m_iconCache->Draw(cr, iconName, rect, m_theme.foreground))
            return;
        UiSymbol(m_display, m_backing, m_gc, rect, iconName, m_theme.accent);
        return;
    }

    Pixmap pixmap = None, mask = None;
    if (!m_iconCache->Get(iconName, size, pixmap, mask))
    {
        UiSymbol(m_display, m_backing, m_gc, rect, iconName, m_theme.accent);
        return;
    }

    int x = rect.x + (rect.width - size) / 2;
    int y = rect.y + (rect.height - size) / 2;

    if (mask != None)
    {
        XSetClipMask(m_display, m_gc, mask);
        XSetClipOrigin(m_display, m_gc, x, y);
    }

    XCopyArea(m_display, pixmap, m_backing, m_gc, 0, 0, size, size, x, y);

    if (mask != None) ApplyClip();
}

void UiWindow::CopyImage(Pixmap source, const Rect& rect)
{
    XCopyArea(m_display, source, m_backing, m_gc, 0, 0, rect.width, rect.height, rect.x, rect.y);
}

void UiWindow::SetClip(const Rect& rect)
{
    Rect area = rect;
    if (!m_clips.empty())
    {
        auto parent = m_clips.back();
        area.x = std::max(area.x, parent.x);
        area.y = std::max(area.y, parent.y);
        area.width = std::max(0, std::min(rect.Right(), parent.Right()) - area.x);
        area.height = std::max(0, std::min(rect.Bottom(), parent.Bottom()) - area.y);
    }
    m_clips.push_back(area);
    ApplyClip();
}

cairo_t* UiWindow::PaintContext() const
{
    return UiPaintFrame::Context(m_backing);
}

void UiWindow::ApplyClip()
{
    UiPaintFrame::Clip(m_backing, m_clips.empty() ? nullptr : &m_clips.back());
    if (m_clips.empty())
    {
        XSetClipMask(m_display, m_gc, None);
        XftDrawSetClip(m_xftDraw, None);
        return;
    }
    auto rect = m_clips.back();
    XRectangle xr{short(rect.x), short(rect.y), static_cast<unsigned short>(std::max(0, rect.width)),
                  static_cast<unsigned short>(std::max(0, rect.height))};
    XSetClipRectangles(m_display, m_gc, 0, 0, &xr, 1, Unsorted);
    XftDrawSetClipRectangles(m_xftDraw, 0, 0, &xr, 1);
}

void UiWindow::ClearClip()
{
    if (!m_clips.empty()) m_clips.pop_back();
    ApplyClip();
}

std::vector<Widget*> UiWindow::Controls() const
{
    std::vector<Widget*> controls;
    auto visit = [&](auto&& self, Widget* w) -> void
    {
        if (!w || !w->visible) return;
        auto b = w->bounds;
        Point p{b.x + b.width / 2, b.y + b.height / 2};
        bool any = false;
        if (w->WantsInput() && !w->WantsScroll() && p.x >= 0 && p.x < m_width && p.y >= 0 && p.y < m_height &&
            HitTest(m_root.get(), p, any) == w)
            controls.push_back(w);
        for (auto& child : w->Children())
            self(self, child.get());
    };
    visit(visit, m_root.get());
    return controls;
}

void UiWindow::Edit(const EditKey& key, const XKeyEvent& event, const std::string& paste)
{
    auto field = dynamic_cast<TextField*>(m_focusedWidget);
    if (!field) return;
    bool changed = paste.empty() ? field->editor.Key(field->text, key, event, m_clip)
                                 : field->editor.Insert(field->text, paste);
    m_dirty = true;
    if (changed && field->onChange) field->onChange(field->text);
}

// --- input dispatch ------------------------------------------------------------

Widget* UiWindow::HitTest(Widget* widget, Point p, bool& hitSomething)
{
    if (!widget || !widget->visible)
        return nullptr;

    // A clipping container (see ScrollView) only ever exposes its
    // children to hit-testing when the point is within its own
    // visible bounds - otherwise a child scrolled outside that area
    // could still be "hit" purely because its stale absolute
    // coordinates happen to overlap some unrelated widget elsewhere
    // in the window.
    if (widget->ClipsHitTesting() && !widget->bounds.Contains(p))
        return nullptr;

    // Later (topmost) children are hit-tested first.
    auto& children = widget->Children();
    for (auto it = children.rbegin(); it != children.rend(); ++it)
    {
        Widget* hit = HitTest(it->get(), p, hitSomething);
        if (hit)
            return hit;
    }

    if (widget->bounds.Contains(p))
    {
        hitSomething = true;
        if (widget->WantsInput())
            return widget;
    }

    return nullptr;
}

Widget* UiWindow::HitTestForScroll(Widget* widget, Point p)
{
    if (!widget || !widget->visible)
        return nullptr;

    // Same clip early-out as HitTest(): a point outside a clipping
    // container's own bounds can't hit anything inside it, however
    // deep that child's stale absolute coordinates might otherwise
    // place it.
    if (widget->ClipsHitTesting() && !widget->bounds.Contains(p))
        return nullptr;

    // Descend first so a ScrollView nested inside another scrollable
    // area (not a real case today, but keeps this consistent with
    // HitTest()'s "most specific match wins" rule) still resolves to
    // the innermost one.
    auto& children = widget->Children();
    for (auto it = children.rbegin(); it != children.rend(); ++it)
    {
        Widget* hit = HitTestForScroll(it->get(), p);
        if (hit)
            return hit;
    }

    if (widget->WantsScroll() && widget->bounds.Contains(p))
        return widget;

    return nullptr;
}

void UiWindow::HandleEvent(XEvent& event)
{
    std::string paste;
    if (m_clip.Handle(event, m_window, paste))
    {
        if (!paste.empty()) Edit({}, {}, paste);
        return;
    }
    if (event.type == LeaveNotify || event.type == ButtonPress || event.type == KeyPress) HideTip();
    switch (event.type)
    {
    case FocusIn:
        if (m_ic) XSetICFocus(m_ic);
        break;
    case FocusOut:
        if (m_ic) XUnsetICFocus(m_ic);
        m_clip.Cancel();
        break;
    case LeaveNotify:
        m_pointer = {-1, -1};
        m_dirty = true;
        break;
    case Expose:
        if (event.xexpose.count == 0 && event.xexpose.window == m_window) m_dirty = true;
        break;

    case ConfigureNotify:
        if (event.xconfigure.width != m_width || event.xconfigure.height != m_height)
        {
            ResizeBacking(event.xconfigure.width, event.xconfigure.height);
            if (m_resizeHandler) m_resizeHandler(m_width, m_height);
            m_dirty = true;
        }
        break;

    case ButtonPress:
    {
        Point p{event.xbutton.x, event.xbutton.y};

        if (event.xbutton.button == Button4 || event.xbutton.button == Button5)
        {
            Widget* target = HitTestForScroll(m_root.get(), p);
            if (target) target->OnScroll(p, event.xbutton.button == Button4 ? 1 : -1);
            m_dirty = true;
            break;
        }

        bool hit = false;
        m_pressedWidget = HitTest(m_root.get(), p, hit);

        // A click moves keyboard focus: to the pressed widget if
        // it accepts focus (see TextField), otherwise away from
        // whatever had it before - the same "click outside a text
        // field to leave it" behaviour as any other text input.
        m_tab = -1;
        SetFocus(m_pressedWidget);
        if (auto field = dynamic_cast<TextField*>(m_pressedWidget))
            field->editor.PointAt(field->text, m_font, p.x - field->TextStart(), event.xbutton.state & ShiftMask);

        if (m_pressedWidget) m_pressedWidget->OnPress(p);
        m_dirty = true;
        break;
    }

        case KeyPress:
        {
            auto key = EditKey::Lookup(m_ic, event.xkey);
            auto k = key.sym;
            if (k == XK_Tab || k == XK_ISO_Left_Tab)
            {
                auto list = Controls();
                int n = int(list.size());
                if (!n) break;
                bool back = event.xkey.state & ShiftMask;
                m_tab = m_tab < 0 ? (back ? n - 1 : 0) : (m_tab + n + (back ? -1 : 1)) % n;
                SetFocus(list[m_tab]);
                m_dirty = true;
                break;
            }
            if (k == XK_Page_Down || k == XK_Page_Up)
            {
                Point p{m_width / 2, m_height / 2};
                if (auto scroll = HitTestForScroll(m_root.get(), p))
                {
                    scroll->OnScroll(p, (k == XK_Page_Up ? 1 : -1) * std::max(1, (m_height - 90) / 48));
                    m_tab = -1;
                    m_dirty = true;
                }
                break;
            }
            if (m_focusedWidget)
            {
                Edit(key, event.xkey);
                break;
            }
            if (m_tab < 0) break;
            auto list = Controls();
            if (m_tab >= int(list.size()))
            {
                m_tab = -1;
                break;
            }
            auto w = list[m_tab];
            if (auto slider = dynamic_cast<Slider*>(w))
            {
                if (k != XK_Left && k != XK_Right) break;
                slider->value = std::clamp(slider->value + (k == XK_Left ? -.05f : .05f), 0.f, slider->maxValue);
                if (slider->onChange) slider->onChange(slider->value);
                if (slider->onCommit) slider->onCommit(slider->value);
            }
            else if (k == XK_space || k == XK_Return || k == XK_KP_Enter)
            {
                auto b = w->bounds;
                Point p{b.x + b.width / 2, b.y + b.height / 2};
                w->OnPress(p);
                w->OnRelease(p);
            }
            m_dirty = true;
            break;
        }

        case ButtonRelease:
        {
            Point p{ event.xbutton.x, event.xbutton.y };
            if (m_pressedWidget)
            {
                m_pressedWidget->OnRelease(p);
                m_pressedWidget = nullptr;
            }
            m_dirty = true;
            break;
        }

        case MotionNotify:
        {
            Point p{ event.xmotion.x, event.xmotion.y };
            bool any = false;
            auto hover = HitTest(m_root.get(), p, any);
            if (hover != HitTest(m_root.get(), m_pointer, any))
            {
                m_dirty = true;
                HideTip();
                if (!m_borrowed && !m_pressedWidget && hover && !hover->tooltip.empty())
                    m_tipTimer = SetInterval(450,
                                             [this, tip = hover->tooltip]
                                             {
                                                 CancelInterval(m_tipTimer);
                                                 m_tipTimer = 0;
                                                 m_tip = tip;
                                                 m_dirty = true;
                                             });
            }
            m_pointer = p;
            if (auto field = dynamic_cast<TextField*>(m_pressedWidget))
                field->editor.PointAt(field->text, m_font, p.x - field->TextStart(), true);
            if (m_pressedWidget)
            {
                m_pressedWidget->OnMotion(p, true);
                m_dirty = true;
            }
            break;
        }

        case ClientMessage:
            if (event.xclient.message_type == m_wmProtocolsAtom &&
                static_cast<Atom>(event.xclient.data.l[0]) == m_wmDeleteAtom)
            {
                m_running = false;
            }
            break;

        default:
            break;
    }
}

void UiWindow::Redraw()
{
    UiPaintFrame frame(m_display, m_backing, m_visual, m_width, m_height);
    FillRect({ 0, 0, m_width, m_height }, m_theme.background);

    if (m_root)
    {
        m_root->bounds = { 0, 0, m_width, m_height };
        m_root->Draw(*this);
        if (m_tab >= 0)
        {
            auto list = Controls();
            if (m_tab < int(list.size()))
                DrawBorder(list[m_tab]->bounds, m_theme.accent, 2);
            else
                m_tab = -1;
        }
    }

    if (!m_tip.empty())
    {
        int width = std::min(m_width, TextWidth(m_tip) + 20);
        Rect box{std::clamp(m_pointer.x, 0, m_width - width),
                 std::max(0, std::min(m_height - 30, m_pointer.y + 22)), width, 28};
        FillRect(box, m_theme.surfaceActive);
        DrawBorder(box, m_theme.border);
        DrawTextClipped(box, m_tip, m_theme.foreground, Label::Align::Center);
    }
    XCopyArea(m_display, m_backing, m_window, m_gc, 0, 0, m_width, m_height, 0, 0);
    XFlush(m_display);

    m_dirty = false;
}

// Registry of ancestor windows whose Expose/ConfigureNotify events must be
// serviced immediately while any nested RunModal() dialog loop is active.
namespace
{
struct ModalParentEntry
{
    std::size_t token;
    ::Window window;
    std::function<void(const XEvent&)> handler;
};
thread_local std::vector<ModalParentEntry> g_modalParents;
thread_local std::size_t g_nextModalParentToken = 1;
}

UiWindow::ScopedModalParent::ScopedModalParent(::Window window, std::function<void(const XEvent&)> handler)
    : m_token(g_nextModalParentToken++)
{
    if (window != None && handler)
        g_modalParents.push_back({m_token, window, std::move(handler)});
}

UiWindow::ScopedModalParent::~ScopedModalParent()
{
    std::erase_if(g_modalParents, [this](const ModalParentEntry& e) { return e.token == m_token; });
}

// A transient dialog shares the parent's X connection. Keep serving parent
// clipboard requests AND forward Expose/ConfigureNotify to every active
// ancestor window so parent surfaces never turn black while dialogs are open.
void UiWindow::RunModal(::Window parent, EditClipboard& clipboard)
{
    ScopedModalParent selfGuard(m_window, [this](const XEvent& ev)
    {
        if (ev.type == Expose)
        {
            if (ev.xexpose.count == 0 && m_backing && m_width > 0 && m_height > 0)
            {
                if (m_dirty)
                    Redraw();
                else
                {
                    ClearClip();
                    XCopyArea(m_display, m_backing, m_window, m_gc, 0, 0, m_width, m_height, 0, 0);
                    XFlush(m_display);
                }
            }
        }
        else if (ev.type == ConfigureNotify)
        {
            XEvent copy = ev;
            HandleEvent(copy);
        }
    });

    struct Windows
    {
        ::Window dialog, parent;
    } windows{m_window, parent};
    m_running = true;
    while (m_running)
    {
        if (m_dirty) Redraw();
        XEvent event;
        auto matches = [](Display*, XEvent* e, XPointer data) -> Bool
        {
            auto& ids = *reinterpret_cast<Windows*>(data);
            if (e->xany.window == ids.dialog)
                return True;
            if (e->xany.window == ids.parent &&
                (e->type == ButtonPress || e->type == KeyPress || e->type == SelectionRequest ||
                 e->type == SelectionClear || e->type == ClientMessage))
                return True;
            if (e->type == Expose || e->type == ConfigureNotify)
            {
                for (const auto& entry : g_modalParents)
                    if (entry.window == e->xany.window)
                        return True;
            }
            return False;
        };
        if (!XCheckIfEvent(m_display, &event, matches, reinterpret_cast<XPointer>(&windows)))
        {
            std::vector<pollfd> descriptors{{ConnectionNumber(m_display), POLLIN, 0}};
            for (auto& watch : m_fdWatches) descriptors.push_back({watch.fd, POLLIN, 0});
            if (poll(descriptors.data(), descriptors.size(), -1) > 0)
                for (size_t i = 0; i < m_fdWatches.size(); ++i)
                    if (descriptors[i + 1].revents & POLLIN) m_fdWatches[i].callback();
            continue;
        }
        if (event.xany.window != m_window && (event.type == Expose || event.type == ConfigureNotify))
        {
            for (auto it = g_modalParents.rbegin(); it != g_modalParents.rend(); ++it)
            {
                if (it->window == event.xany.window)
                {
                    auto handler = it->handler;
                    handler(event);
                    break;
                }
            }
            continue;
        }
        if (event.xany.window == parent)
        {
            if (event.type == ClientMessage)
            {
                XPutBackEvent(m_display, &event);
                break;
            }
            std::string ignored;
            clipboard.Handle(event, parent, ignored);
            continue;
        }
        HandleEvent(event);
        if (m_extraEventHandler) m_extraEventHandler(event);
    }
}

void UiWindow::Run()
{
    m_running = true;
    int x11Fd = ConnectionNumber(m_display);

    // Xlib keeps its own event queue in FRONT of the raw socket. Any
    // call in this process that waits for a server reply (XSync,
    // XGetImage, XQueryPointer, a font or icon query ... anywhere,
    // including inside an fd-watch or timer callback below) reads
    // whatever else is waiting on the socket while it waits and parks
    // those events in that queue. poll() on the raw fd only reports
    // NEW socket data, so an event parked there - a WM_DELETE_WINDOW
    // (the window's close button), a ConfigureNotify (a move/resize), a
    // button press - stayed invisible until some unrelated later event
    // happened to wake poll() again: a window that "cannot be closed
    // or moved" for as long as nothing else touched it. TrayIconClient
    // fixed exactly this in 0.21.x; this loop never got the same fix.
    // So the queue is drained unconditionally - before blocking (this
    // is also what flushes our own pending requests) and again after
    // waking - instead of only when poll() reports the X socket.
    // XPending() is an in-memory check first, so this costs nothing
    // when there is really nothing there.
    auto drainXEvents = [&]
    {
        while (m_running && XPending(m_display))
        {
            XEvent event;
            XNextEvent(m_display, &event);
            HandleEvent(event);

            if (m_extraEventHandler)
                m_extraEventHandler(event);
        }
    };

    while (m_running)
    {
        drainXEvents();

        if (!m_running)
            break;

        if (m_dirty)
            Redraw();

        std::vector<pollfd> pfds;
        pfds.push_back({ x11Fd, POLLIN, 0 });
        for (auto& watch : m_fdWatches)
            pfds.push_back({ watch.fd, POLLIN, 0 });

        // No unconditional polling floor: block indefinitely
        // (timeout -1) when nothing is actually pending, rather than
        // waking up several times a second forever regardless of
        // whether any timer is even registered - most windows built
        // on UiWindow never call SetInterval() at all. Whichever
        // timer (if any) is due soonest still wakes this up exactly
        // on time, so level-meter/spinner animation stays just as
        // smooth as before wherever one is actually running.
        bool haveDeadline = false;
        int timeoutMs = 0;

        auto now = std::chrono::steady_clock::now();

        for (auto& timer : m_timers)
        {
            if (timer.cancelled)
                continue;

            // Rounded UP to a whole millisecond (see TrayIconClient::Run()):
            // truncating made the loop spin on poll(..., 0) for up to a
            // millisecond before every timer.
            int remaining = std::max<int>(0,
                static_cast<int>(std::chrono::ceil<std::chrono::milliseconds>(timer.next - now).count()));

            timeoutMs = haveDeadline ? std::min(timeoutMs, remaining) : remaining;
            haveDeadline = true;
        }

        // Drawing icons and text may have queued X input during a synchronous
        // server round trip. Poll other sources too, without sleeping past it.
        poll(pfds.data(), pfds.size(), XPending(m_display) ? 0 : (haveDeadline ? timeoutMs : -1));

        drainXEvents();

        for (std::size_t i = 0; i + 1 < pfds.size() && m_running; ++i)
        {
            const auto ready = pfds[i + 1];
            if (m_fdWatches[i].fd < 0) continue;
            if (ready.revents & (POLLIN | POLLERR | POLLHUP))
            {
                auto callback = m_fdWatches[i].callback;
                callback();
            }
            if ((ready.revents & (POLLNVAL | POLLHUP)) && m_fdWatches[i].fd == ready.fd)
                UnwatchFd(ready.fd);
        }

        // Index-based: a callback may register or cancel timers, which
        // can reallocate the vector under a range-for's reference.
        now = std::chrono::steady_clock::now();
        for (std::size_t i = 0; i < m_timers.size() && m_running; ++i)
        {
            if (m_timers[i].cancelled || now < m_timers[i].next)
                continue;

            TimerCallback callback = m_timers[i].callback;
            TimerId id = m_timers[i].id;

            callback();

            for (Timer& timer : m_timers)
            {
                if (timer.id == id)
                    timer.next = now + timer.interval;
            }
        }

        m_timers.erase(
            std::remove_if(m_timers.begin(), m_timers.end(), [](const Timer& t) { return t.cancelled; }),
            m_timers.end());
    }
}

}
