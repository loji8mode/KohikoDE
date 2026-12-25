#include "Notepad.h"

#include "AtomicFile.h"
#include "Config.h"
#include "Logger.h"
#include "Monitor.h"
#include "Utils.h"
#include "XConnection.h"
#include "Xdg.h"

#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <cairo-xlib.h>
#include <pango/pangocairo.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace Kohiko
{
namespace
{
constexpr auto kSaveDebounce = std::chrono::milliseconds(1500);
constexpr int kWheelStep = 44;

void SetSourceRgb(cairo_t* cr, std::uint32_t rgb)
{
    cairo_set_source_rgb(
        cr,
        ((rgb >> 16) & 0xFF) / 255.0,
        ((rgb >> 8) & 0xFF) / 255.0,
        (rgb & 0xFF) / 255.0);
}

PangoFontDescription* BuildPangoFont(const std::string& fcPattern)
{
    std::string family = "Noto Sans, sans-serif";
    int pixelSize = 14;
    bool bold = false;

    auto colon = fcPattern.find(':');
    if (colon != std::string::npos)
    {
        auto rawFamily = fcPattern.substr(0, colon);
        if (!rawFamily.empty())
            family = rawFamily;
        std::string opts = fcPattern.substr(colon + 1);
        size_t pos = 0;
        while (pos < opts.size())
        {
            size_t next = opts.find(':', pos);
            std::string tok = opts.substr(pos, next == std::string::npos ? std::string::npos : next - pos);
            if (tok.rfind("pixelsize=", 0) == 0)
            {
                int val = std::atoi(tok.c_str() + 10);
                if (val >= 6 && val <= 96) pixelSize = val;
            }
            else if (tok.rfind("size=", 0) == 0)
            {
                int val = std::atoi(tok.c_str() + 5);
                if (val >= 6 && val <= 96) pixelSize = val;
            }
            else if (tok == "weight=bold" || tok == "bold")
            {
                bold = true;
            }
            if (next == std::string::npos) break;
            pos = next + 1;
        }
    }
    else if (!fcPattern.empty())
    {
        family = fcPattern;
    }

    auto* desc = pango_font_description_new();
    pango_font_description_set_family(desc, family.c_str());
    pango_font_description_set_weight(desc, bold ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL);
    pango_font_description_set_absolute_size(desc, pixelSize * PANGO_SCALE);
    return desc;
}

void ApplyParagraphWrap(PangoLayout* layout, int innerWidth)
{
    pango_layout_set_width(layout, std::max(1, innerWidth) * PANGO_SCALE);
    pango_layout_set_wrap(layout, PANGO_WRAP_WORD_CHAR);
}

} // namespace

Notepad::Notepad(XConnection& connection)
    : m_connection(connection)
{
    m_edit.multiline = true;
}

Notepad::~Notepad()
{
    FlushSave();
    DestroyLayout();
    DestroyBacking();

    Display* display = m_connection.GetDisplay();
    if (!display)
        return;

    if (m_xic)
        XDestroyIC(m_xic);
    if (m_xim)
        XCloseIM(m_xim);
    if (m_gc)
    {
        XFreeGC(display, m_gc);
        m_gc = nullptr;
    }
    if (m_fontDesc)
        pango_font_description_free(m_fontDesc);
    if (m_window)
        XDestroyWindow(display, m_window);
}

Rect Notepad::ComputeDefaultGeometry(const Rect& monitorGeometry) const
{
    Rect geometry;
    geometry.width = std::max(kMinWidth, static_cast<int>(static_cast<float>(monitorGeometry.width) * m_widthFraction));
    geometry.height = std::max(kMinHeight, static_cast<int>(static_cast<float>(monitorGeometry.height) * m_heightFraction));
    geometry.width = std::min(geometry.width, std::max(1, monitorGeometry.width));
    geometry.height = std::min(geometry.height, std::max(1, monitorGeometry.height));
    geometry.x = monitorGeometry.x + (monitorGeometry.width - geometry.width) / 2;
    geometry.y = monitorGeometry.y + (monitorGeometry.height - geometry.height) / 2;
    return geometry;
}

void Notepad::DestroyLayout()
{
    if (m_layout)
    {
        g_object_unref(m_layout);
        m_layout = nullptr;
    }
    m_layoutDirty = true;
    m_layoutWidth = 0;
}

void Notepad::DestroyBacking()
{
    if (m_surface)
    {
        cairo_surface_destroy(m_surface);
        m_surface = nullptr;
    }
    Display* display = m_connection.GetDisplay();
    if (display && m_frame != None)
    {
        XFreePixmap(display, m_frame);
        m_frame = None;
    }
    m_frameW = 0;
    m_frameH = 0;
    m_frameValid = false;
}

void Notepad::EnsureBacking()
{
    if (!m_window) return;
    Display* display = m_connection.GetDisplay();
    int screen = m_connection.Screen();
    int w = std::max(1, m_geometry.width);
    int h = std::max(1, m_geometry.height);
    if (m_frame != None && m_surface && m_frameW == w && m_frameH == h)
        return;

    DestroyLayout();
    DestroyBacking();

    if (!m_gc)
        m_gc = XCreateGC(display, m_window, 0, nullptr);
    m_frame = XCreatePixmap(
        display,
        m_window,
        static_cast<unsigned int>(w),
        static_cast<unsigned int>(h),
        static_cast<unsigned int>(DefaultDepth(display, screen)));
    m_surface = cairo_xlib_surface_create(
        display,
        m_frame,
        DefaultVisual(display, screen),
        w,
        h);
    m_frameW = w;
    m_frameH = h;
    m_frameValid = false;
}

void Notepad::EnsureLayout()
{
    if (!m_window) return;
    EnsureBacking();
    if (!m_surface) return;

    const int innerWidth = ViewportWidth();
    if (!m_layout)
    {
        cairo_t* cr = cairo_create(m_surface);
        m_layout = pango_cairo_create_layout(cr);
        cairo_destroy(cr);
        m_layoutDirty = true;
    }

    if (m_layoutDirty || m_layoutWidth != innerWidth)
    {
        if (m_fontDesc)
            pango_layout_set_font_description(m_layout, m_fontDesc);
        ApplyParagraphWrap(m_layout, innerWidth);
        pango_layout_set_spacing(m_layout, kLineSpacing * PANGO_SCALE);
        pango_layout_set_text(m_layout, m_text.data(), static_cast<int>(m_text.size()));

        PangoRectangle logical{};
        pango_layout_get_extents(m_layout, nullptr, &logical);
        int layoutH = (logical.y + logical.height + PANGO_SCALE - 1) / PANGO_SCALE;

        // Include trailing empty line / caret height so the last line and caret
        // are always completely reachable at MaxScrollY().
        PangoRectangle endStrong{};
        pango_layout_get_cursor_pos(m_layout, static_cast<int>(m_text.size()), &endStrong, nullptr);
        int endCaretH = std::max(kMinCaretHeight, (endStrong.height + PANGO_SCALE - 1) / PANGO_SCALE);
        int endCaretBottom = (endStrong.y / PANGO_SCALE) + endCaretH;

        m_contentHeight = std::max(layoutH, endCaretBottom);
        m_lineCount = std::max(1, pango_layout_get_line_count(m_layout));
        m_layoutWidth = innerWidth;
        m_layoutDirty = false;
    }

    m_scrollY = std::clamp(m_scrollY, 0, MaxScrollY());
}

void Notepad::SyncLayout()
{
    EnsureLayout();
}

void Notepad::Present()
{
    Display* display = m_connection.GetDisplay();
    if (!display || !m_window || m_frame == None || !m_gc || !m_frameValid)
        return;
    XCopyArea(
        display,
        m_frame,
        m_window,
        m_gc,
        0, 0,
        static_cast<unsigned int>(m_frameW),
        static_cast<unsigned int>(m_frameH),
        0, 0);
    XFlush(display);
}

void Notepad::Reposition(const Rect& monitorGeometry)
{
    const int oldW = m_geometry.width;
    const int oldH = m_geometry.height;
    if (!m_hasSavedGeometry)
        m_geometry = ComputeDefaultGeometry(monitorGeometry);
    else
    {
        m_geometry.width = std::max(kMinWidth, std::min(m_geometry.width, std::max(kMinWidth, monitorGeometry.width - 2 * kBorderWidth)));
        m_geometry.height = std::max(kMinHeight, std::min(m_geometry.height, std::max(kMinHeight, monitorGeometry.height - 2 * kBorderWidth)));
        m_geometry = m_geometry.ClampedTo(monitorGeometry, kBorderWidth);
    }

    if (m_window != 0)
    {
        if (m_geometry.width != oldW || m_geometry.height != oldH)
        {
            m_connection.MoveResizeWindow(m_window, m_geometry);
            EnsureBacking();
            if (m_geometry.width != oldW)
                m_layoutDirty = true;
            EnsureLayout();
        }
        else
        {
            m_connection.MoveWindowTo(m_window, m_geometry.x, m_geometry.y);
        }
    }
}

void Notepad::EnsureVisible(const std::vector<std::pair<std::string, Rect>>& monitors,
                            const std::string& fallbackName, const Rect& fallbackWorkArea)
{
    const int oldW = m_geometry.width;
    const int oldH = m_geometry.height;
    if (!m_hasSavedGeometry)
    {
        m_geometry = ComputeDefaultGeometry(fallbackWorkArea);
        m_monitorName = fallbackName;
    }
    else
    {
        const std::pair<std::string, Rect>* target = nullptr;
        if (!m_monitorName.empty())
        {
            for (const auto& m : monitors)
            {
                if (m.first == m_monitorName)
                {
                    target = &m;
                    break;
                }
            }
        }
        if (!target)
        {
            Point center(m_geometry.CenterX(), m_geometry.CenterY());
            for (const auto& m : monitors)
            {
                if (m.second.Contains(center))
                {
                    target = &m;
                    break;
                }
            }
        }
        const std::string& targetName = target ? target->first : fallbackName;
        const Rect& area = target ? target->second : fallbackWorkArea;

        int maxW = std::max(kMinWidth, area.width - 2 * kBorderWidth);
        int maxH = std::max(kMinHeight, area.height - 2 * kBorderWidth);
        m_geometry.width = std::clamp(m_geometry.width, kMinWidth, maxW);
        m_geometry.height = std::clamp(m_geometry.height, kMinHeight, maxH);
        m_geometry = m_geometry.ClampedTo(area, kBorderWidth);
        m_monitorName = targetName;
    }

    if (m_window != 0)
    {
        if (m_geometry.width != oldW || m_geometry.height != oldH)
        {
            m_connection.MoveResizeWindow(m_window, m_geometry);
            EnsureBacking();
            if (m_geometry.width != oldW)
                m_layoutDirty = true;
            EnsureLayout();
        }
        else
        {
            m_connection.MoveWindowTo(m_window, m_geometry.x, m_geometry.y);
        }
    }
}

void Notepad::SetPosition(Point topLeft, const std::string& monitorName, bool persist)
{
    m_geometry.x = topLeft.x;
    m_geometry.y = topLeft.y;
    if (!monitorName.empty())
        m_monitorName = monitorName;
    m_hasSavedGeometry = true;

    if (m_window != 0)
    {
        m_connection.MoveWindowTo(m_window, m_geometry.x, m_geometry.y);
        XFlush(m_connection.GetDisplay());
    }
    if (persist)
        SaveGeometry();
}

void Notepad::SetGeometry(const Rect& rect, const std::string& monitorName, bool persist)
{
    Rect next = rect;
    next.width = std::max(1, next.width);
    next.height = std::max(1, next.height);

    const bool sizeChanged = (next.width != m_geometry.width || next.height != m_geometry.height);
    const bool widthChanged = (next.width != m_geometry.width);
    const bool posChanged = (next.x != m_geometry.x || next.y != m_geometry.y);

    if (!sizeChanged && !posChanged)
    {
        if (!monitorName.empty())
            m_monitorName = monitorName;
        m_hasSavedGeometry = true;
        if (persist)
            SaveGeometry();
        return;
    }

    if (!sizeChanged)
    {
        SetPosition({next.x, next.y}, monitorName, persist);
        return;
    }

    m_geometry = next;
    if (!monitorName.empty())
        m_monitorName = monitorName;
    m_hasSavedGeometry = true;

    if (m_window != 0)
    {
        m_connection.MoveResizeWindow(m_window, m_geometry);
        EnsureBacking();
        if (widthChanged)
            m_layoutDirty = true;
        EnsureLayout();
    }
    if (persist)
        SaveGeometry();
    if (m_open)
        Redraw();
}

void Notepad::Configure(const Config& config, const Rect& monitorGeometry)
{
    m_widthFraction = config.GetPercent("notepad.width", 0.4f);
    m_heightFraction = config.GetPercent("notepad.height", 0.5f);

    if (m_savePath.empty())
    {
        std::filesystem::path path = Xdg::ConfigDir() / "notepad.txt";
        std::error_code ec;
        // Earlier versions used ~/.config even with XDG_CONFIG_HOME set.
        if (const char* home = std::getenv("HOME"); home && !std::filesystem::exists(path, ec) && !ec)
        {
            auto legacy = std::filesystem::path(home) / ".config/kohiko/notepad.txt";
            if (std::filesystem::is_regular_file(legacy, ec))
                path = std::move(legacy);
        }
        m_savePath = path.string();
    }
    m_geometryPath = (Xdg::DataDir() / "notepad_geometry").string();

    if (!m_geometryLoaded)
    {
        LoadGeometry();
        m_geometryLoaded = true;
    }

    if (!m_hasSavedGeometry)
        m_geometry = ComputeDefaultGeometry(monitorGeometry);

    Display* display = m_connection.GetDisplay();
    int screen = m_connection.Screen();

    m_theme = UiTheme::From(config);
    m_fontSpec = NativeFont(config);
    if (m_fontDesc)
        pango_font_description_free(m_fontDesc);
    m_fontDesc = BuildPangoFont(m_fontSpec);
    m_layoutDirty = true;

    if (m_window == 0)
    {
        XSetWindowAttributes attrs{};
        attrs.override_redirect = True;
        attrs.background_pixel = m_theme.background;
        attrs.event_mask = ExposureMask | KeyPressMask | KeyReleaseMask |
                           ButtonPressMask | ButtonReleaseMask | Button1MotionMask;

        m_window = XCreateWindow(
            display,
            m_connection.Root(),
            m_geometry.x, m_geometry.y,
            static_cast<unsigned int>(std::max(1, m_geometry.width)),
            static_cast<unsigned int>(std::max(1, m_geometry.height)),
            kBorderWidth,
            DefaultDepth(display, screen),
            InputOutput,
            DefaultVisual(display, screen),
            CWOverrideRedirect | CWBackPixel | CWEventMask,
            &attrs);

        EnsureBacking();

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
            static_cast<unsigned int>(std::max(1, m_geometry.width)),
            static_cast<unsigned int>(std::max(1, m_geometry.height)));
        XSetWindowBackground(display, m_window, m_theme.background);
        EnsureBacking();
    }

    if (!m_loaded)
    {
        Load();
        m_loaded = true;
    }

    EnsureLayout();

    if (m_open)
        Redraw();
}

void Notepad::Open()
{
    if (m_window == 0)
        return;

    m_open = true;
    m_selecting = false;
    m_caretOn = true;
    m_desiredCaretX = -1;
    m_edit.multiline = true;
    m_edit.caret = ClampGraphemeBoundary(m_text, m_edit.caret);
    m_edit.anchor = ClampGraphemeBoundary(m_text, m_edit.anchor);
    EnsureLayout();
    EnsureCaretVisible();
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
    m_selecting = false;
    m_clip.Cancel();
    if (m_xic) XUnsetICFocus(m_xic);
    FlushSave();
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

void Notepad::SetScrollY(int y)
{
    EnsureLayout();
    m_scrollY = std::clamp(y, 0, MaxScrollY());
    if (m_open)
        Redraw();
}

void Notepad::ScrollBy(int dy)
{
    SetScrollY(m_scrollY + dy);
}

size_t Notepad::IndexFromPoint(int x, int y)
{
    EnsureLayout();
    if (!m_layout) return m_text.size();

    int localX = std::max(0, x - kPadding);
    int localY = y - kPadding + m_scrollY;
    if (localY < 0)
        localY = 0;
    else if (localY >= m_contentHeight)
        return m_text.size();

    int index = 0;
    int trailing = 0;
    pango_layout_xy_to_index(m_layout, localX * PANGO_SCALE, localY * PANGO_SCALE, &index, &trailing);
    size_t pos = static_cast<size_t>(std::clamp(index, 0, static_cast<int>(m_text.size())));
    while (trailing > 0 && pos < m_text.size())
    {
        pos = Utils::Utf8NextBoundary(m_text, pos);
        --trailing;
    }
    return ClampGraphemeBoundary(m_text, pos);
}

bool Notepad::EditEvent(const XEvent& event)
{
    if (m_open && event.xany.window == m_window)
    {
        if (event.type == ButtonPress)
        {
            if (event.xbutton.button == Button4 || event.xbutton.button == Button5)
            {
                int delta = event.xbutton.button == Button4 ? -kWheelStep : kWheelStep;
                ScrollBy(delta);
                return true;
            }
            if (event.xbutton.button != Button1)
                return true;
            // Never start editor selection on modified clicks (Alt/Super/Ctrl);
            // WM move/resize gestures are already consumed in EventDispatcher.
            if (event.xbutton.state & (Mod1Mask | Mod4Mask | ControlMask))
                return true;

            m_selecting = true;
            m_desiredCaretX = -1;
            m_edit.caret = IndexFromPoint(event.xbutton.x, event.xbutton.y);
            if (!(event.xbutton.state & ShiftMask))
                m_edit.anchor = m_edit.caret;
            m_caretOn = true;
            EnsureCaretVisible();
            Redraw();
            return true;
        }
        if (event.type == MotionNotify)
        {
            if (!m_selecting || !(event.xmotion.state & Button1Mask))
            {
                m_selecting = false;
                return true;
            }
            m_desiredCaretX = -1;
            m_edit.caret = IndexFromPoint(event.xmotion.x, event.xmotion.y);
            m_caretOn = true;
            EnsureCaretVisible();
            Redraw();
            return true;
        }
        if (event.type == ButtonRelease)
        {
            if (event.xbutton.button == Button1)
                m_selecting = false;
            return true;
        }
    }
    std::string paste;
    if (!m_clip.Handle(event, m_window, paste)) return false;
    if (m_open && !paste.empty() && InsertText(paste))
        return true;
    return true;
}

bool Notepad::InsertText(const std::string& utf8)
{
    if (!m_edit.Insert(m_text, utf8))
        return false;
    m_desiredCaretX = -1;
    m_layoutDirty = true;
    m_caretOn = true;
    MarkDirty();
    EnsureCaretVisible();
    if (m_open)
        Redraw();
    return true;
}

void Notepad::SetText(const std::string& utf8, size_t caretOffset, bool markDirty)
{
    m_text = utf8;
    m_edit.Reset(ClampGraphemeBoundary(m_text, std::min(caretOffset, m_text.size())));
    m_desiredCaretX = -1;
    m_layoutDirty = true;
    m_scrollY = 0;
    if (markDirty)
        MarkDirty();
    EnsureLayout();
    EnsureCaretVisible();
    if (m_open)
        Redraw();
}

bool Notepad::MoveCaretVertically(int direction, bool page, bool extend)
{
    EnsureLayout();
    if (!m_layout) return false;

    const int lineCount = std::max(1, pango_layout_get_line_count(m_layout));
    PangoRectangle strong{};
    pango_layout_get_cursor_pos(m_layout, static_cast<int>(m_edit.caret), &strong, nullptr);
    const int caretX = m_desiredCaretX >= 0 ? m_desiredCaretX : strong.x;
    const int caretY = strong.y;

    // Locate current visual line and target visual line extents.
    PangoLayoutIter* iter = pango_layout_get_iter(m_layout);
    int curLineIdx = 0;
    int targetLineIdx = 0;
    std::vector<int> lineTops;
    std::vector<int> lineHeights;
    lineTops.reserve(static_cast<size_t>(lineCount));
    lineHeights.reserve(static_cast<size_t>(lineCount));

    int idx = 0;
    do
    {
        PangoRectangle logical{};
        pango_layout_iter_get_line_extents(iter, nullptr, &logical);
        lineTops.push_back(logical.y);
        lineHeights.push_back(logical.height);
        if (caretY >= logical.y && caretY < logical.y + std::max(1, logical.height))
            curLineIdx = idx;
        else if (idx == lineCount - 1 && caretY >= logical.y)
            curLineIdx = idx;
        ++idx;
    } while (pango_layout_iter_next_line(iter));
    pango_layout_iter_free(iter);

    if (page)
    {
        const int targetY = caretY + direction * ViewportHeight() * PANGO_SCALE;
        if (targetY <= 0)
            targetLineIdx = 0;
        else if (targetY >= lineTops.back() + lineHeights.back())
            targetLineIdx = static_cast<int>(lineTops.size()) - 1;
        else
        {
            targetLineIdx = 0;
            for (size_t i = 0; i < lineTops.size(); ++i)
            {
                if (lineTops[i] <= targetY)
                    targetLineIdx = static_cast<int>(i);
                else
                    break;
            }
        }
        if (direction < 0 && targetLineIdx == curLineIdx && curLineIdx > 0)
            targetLineIdx = curLineIdx - 1;
        else if (direction > 0 && targetLineIdx == curLineIdx && curLineIdx + 1 < static_cast<int>(lineTops.size()))
            targetLineIdx = curLineIdx + 1;
    }
    else
    {
        targetLineIdx = std::clamp(curLineIdx + direction, 0, static_cast<int>(lineTops.size()) - 1);
    }

    m_desiredCaretX = caretX;

    if (targetLineIdx == curLineIdx)
    {
        if (!page && direction < 0)
            m_edit.caret = 0;
        else if (!page && direction > 0)
            m_edit.caret = m_text.size();
    }
    else
    {
        int probeY = lineTops[static_cast<size_t>(targetLineIdx)] +
                     std::max(1, lineHeights[static_cast<size_t>(targetLineIdx)]) / 2;
        int byteIndex = 0;
        int trailing = 0;
        pango_layout_xy_to_index(m_layout, std::max(0, caretX), probeY, &byteIndex, &trailing);
        size_t pos = static_cast<size_t>(std::clamp(byteIndex, 0, static_cast<int>(m_text.size())));
        while (trailing > 0 && pos < m_text.size())
        {
            pos = Utils::Utf8NextBoundary(m_text, pos);
            --trailing;
        }
        m_edit.caret = ClampGraphemeBoundary(m_text, pos);
    }

    if (!extend)
        m_edit.anchor = m_edit.caret;
    m_caretOn = true;
    EnsureCaretVisible();
    return true;
}

NotepadResult Notepad::HandleKeyPress(const XKeyEvent& event)
{
    auto key = EditKey::Lookup(m_xic, event);
    if (key.sym == XK_Escape)
        return NotepadResult::Closed;

    const bool hasNavMod = (event.state & (ControlMask | Mod1Mask | Mod4Mask)) != 0;
    const bool shift = (event.state & ShiftMask) != 0;
    if (!hasNavMod && (key.sym == XK_Up || key.sym == XK_Down ||
                       key.sym == XK_Page_Up || key.sym == XK_Page_Down))
    {
        const int dir = (key.sym == XK_Up || key.sym == XK_Page_Up) ? -1 : 1;
        const bool page = (key.sym == XK_Page_Up || key.sym == XK_Page_Down);
        MoveCaretVertically(dir, page, shift);
        Redraw();
        return NotepadResult::Editing;
    }

    const size_t oldCaret = m_edit.caret;
    const size_t oldAnchor = m_edit.anchor;
    const bool changed = m_edit.Key(m_text, key, event, m_clip);
    const bool caretMoved = (m_edit.caret != oldCaret || m_edit.anchor != oldAnchor);
    const bool isNavKey = (key.sym == XK_Home || key.sym == XK_End ||
                           key.sym == XK_Left || key.sym == XK_Right ||
                           key.sym == XK_Up || key.sym == XK_Down ||
                           key.sym == XK_Page_Up || key.sym == XK_Page_Down);

    if (changed || caretMoved || isNavKey)
    {
        m_desiredCaretX = -1;
        if (changed)
        {
            m_layoutDirty = true;
            MarkDirty();
        }
        m_caretOn = true;
        EnsureCaretVisible();
        Redraw();
    }
    return NotepadResult::Editing;
}

void Notepad::HandleExpose()
{
    if (m_frameValid && m_frameW == m_geometry.width && m_frameH == m_geometry.height)
    {
        Present();
        return;
    }
    Redraw();
}

void Notepad::Blink()
{
    if (!m_open)
        return;
    m_caretOn = !m_caretOn;
    Redraw();
}

void Notepad::EnsureCaretVisible()
{
    EnsureLayout();
    if (!m_layout) return;

    PangoRectangle strong{};
    pango_layout_get_cursor_pos(m_layout, static_cast<int>(m_edit.caret), &strong, nullptr);
    const int top = strong.y / PANGO_SCALE;
    const int caretH = std::max(kMinCaretHeight, (strong.height + PANGO_SCALE - 1) / PANGO_SCALE);
    const int bottom = top + caretH;
    const int viewH = ViewportHeight();
    const int maxScroll = MaxScrollY();

    if (top < m_scrollY)
        m_scrollY = top;
    else if (bottom > m_scrollY + viewH)
        m_scrollY = bottom - viewH;
    m_scrollY = std::clamp(m_scrollY, 0, maxScroll);
}

void Notepad::Redraw()
{
    if (!m_open || m_window == 0)
        return;
    EnsureLayout();
    if (!m_surface || !m_layout)
        return;

    cairo_t* cr = cairo_create(m_surface);
    pango_cairo_update_layout(cr, m_layout);

    SetSourceRgb(cr, m_theme.background);
    cairo_paint(cr);

    const int innerWidth = ViewportWidth();
    const int viewHeight = ViewportHeight();
    m_scrollY = std::clamp(m_scrollY, 0, MaxScrollY());

    cairo_save(cr);
    cairo_rectangle(cr, kPadding, kPadding, innerWidth, viewHeight);
    cairo_clip(cr);

    // Selection highlight using a single linear PangoLayoutIter pass (O(N)).
    auto [selStart, selEnd] = std::minmax(m_edit.anchor, m_edit.caret);
    if (selStart < selEnd)
    {
        std::uint32_t selColor = UiTheme::Mix(m_theme.background, m_theme.accent, 38);
        SetSourceRgb(cr, selColor);
        PangoLayoutIter* iter = pango_layout_get_iter(m_layout);
        do
        {
            PangoLayoutLine* line = pango_layout_iter_get_line_readonly(iter);
            size_t lineStart = static_cast<size_t>(line->start_index);
            size_t lineEnd = lineStart + static_cast<size_t>(line->length);
            if (selEnd <= lineStart || selStart > lineEnd) continue;
            size_t a = std::max(selStart, lineStart);
            size_t b = std::min(selEnd, lineEnd);
            if (a == b && !(selStart <= lineEnd && selEnd > lineEnd)) continue;

            PangoRectangle lineLogical{};
            pango_layout_iter_get_line_extents(iter, nullptr, &lineLogical);

            int x1 = 0, x2 = 0;
            pango_layout_line_index_to_x(line, static_cast<int>(a), FALSE, &x1);
            pango_layout_line_index_to_x(line, static_cast<int>(b), FALSE, &x2);
            if (x2 < x1) std::swap(x1, x2);
            if (selEnd > lineEnd)
                x2 = std::max(x2, lineLogical.x + lineLogical.width + 6 * PANGO_SCALE);
            int rx = kPadding + x1 / PANGO_SCALE;
            int ry = kPadding - m_scrollY + lineLogical.y / PANGO_SCALE;
            int rw = std::max(3, (x2 - x1) / PANGO_SCALE);
            int rh = std::max(1, lineLogical.height / PANGO_SCALE);
            cairo_rectangle(cr, rx, ry, rw, rh);
            cairo_fill(cr);
        } while (pango_layout_iter_next_line(iter));
        pango_layout_iter_free(iter);
    }

    // Draw wrapped UTF-8 text (including color emoji via Pango/fontconfig).
    cairo_move_to(cr, kPadding, kPadding - m_scrollY);
    SetSourceRgb(cr, m_theme.foreground);
    pango_cairo_show_layout(cr, m_layout);

    // Draw caret.
    if (m_caretOn)
    {
        PangoRectangle strong{};
        pango_layout_get_cursor_pos(m_layout, static_cast<int>(m_edit.caret), &strong, nullptr);
        int cx = kPadding + strong.x / PANGO_SCALE;
        int cy = kPadding - m_scrollY + strong.y / PANGO_SCALE;
        int ch = std::max(kMinCaretHeight, (strong.height + PANGO_SCALE - 1) / PANGO_SCALE);
        SetSourceRgb(cr, m_theme.foreground);
        cairo_rectangle(cr, cx, cy, 2, ch);
        cairo_fill(cr);
    }

    cairo_restore(cr);

    // Slim scrollbar when text overflows vertically.
    if (m_contentHeight > viewHeight)
    {
        int trackH = viewHeight;
        int thumbH = std::max(24, (trackH * viewHeight) / m_contentHeight);
        int maxScroll = std::max(1, m_contentHeight - viewHeight);
        int thumbY = kPadding + ((trackH - thumbH) * m_scrollY) / maxScroll;
        SetSourceRgb(cr, UiTheme::Mix(m_theme.background, m_theme.muted, 45));
        cairo_rectangle(cr, m_geometry.width - 5, thumbY, 3, thumbH);
        cairo_fill(cr);
    }

    cairo_destroy(cr);
    cairo_surface_flush(m_surface);
    m_frameValid = true;
    Present();
}

void Notepad::MarkDirty()
{
    m_dirty = true;
    m_saveDeadline = std::chrono::steady_clock::now() + kSaveDebounce;
}

std::optional<std::chrono::steady_clock::time_point> Notepad::NextSaveDeadline() const
{
    if (!m_dirty)
        return std::nullopt;
    return m_saveDeadline;
}

void Notepad::FlushSave()
{
    if (!m_dirty)
        return;
    if (Save())
        m_dirty = false;
    else
    {
        Logger::Warning("Could not save the Notepad note");
        m_saveDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    }
}

void Notepad::Load()
{
    if (m_savePath.empty()) return;
    std::ifstream in(m_savePath, std::ios::binary);
    if (in)
        m_text.assign(std::istreambuf_iterator<char>(in), {});
    m_edit.Reset(m_text.size());
    m_layoutDirty = true;
}

bool Notepad::Save()
{
    return !m_savePath.empty() && AtomicWrite(m_savePath, m_text);
}

void Notepad::LoadGeometry()
{
    if (m_geometryPath.empty()) return;
    std::ifstream in(m_geometryPath);
    if (!in) return;
    Rect r{};
    std::string mon;
    if (in >> r.x >> r.y >> r.width >> r.height)
    {
        if (in >> mon && mon != "-")
            m_monitorName = mon;
        if (r.width >= kMinWidth && r.height >= kMinHeight)
        {
            m_geometry = r;
            m_hasSavedGeometry = true;
        }
    }
}

void Notepad::SaveGeometry()
{
    if (m_geometryPath.empty() || !m_hasSavedGeometry) return;
    std::string name = m_monitorName.empty() ? "-" : m_monitorName;
    std::string data =
        std::to_string(m_geometry.x) + " " +
        std::to_string(m_geometry.y) + " " +
        std::to_string(m_geometry.width) + " " +
        std::to_string(m_geometry.height) + " " +
        name + "\n";
    if (!AtomicWrite(m_geometryPath, data))
        Logger::Warning("Could not save Notepad geometry");
}

} // namespace Kohiko
