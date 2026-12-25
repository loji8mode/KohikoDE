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
    Display* display = m_connection.GetDisplay();
    if (!display)
        return;

    if (m_xic)
        XDestroyIC(m_xic);
    if (m_xim)
        XCloseIM(m_xim);
    if (m_surface)
        cairo_surface_destroy(m_surface);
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

void Notepad::RecreateSurface()
{
    if (!m_window) return;
    Display* display = m_connection.GetDisplay();
    int screen = m_connection.Screen();
    if (m_surface)
    {
        cairo_xlib_surface_set_size(
            m_surface,
            std::max(1, m_geometry.width),
            std::max(1, m_geometry.height));
        return;
    }
    m_surface = cairo_xlib_surface_create(
        display,
        m_window,
        DefaultVisual(display, screen),
        std::max(1, m_geometry.width),
        std::max(1, m_geometry.height));
}

void Notepad::Reposition(const Rect& monitorGeometry)
{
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
        m_connection.MoveResizeWindow(m_window, m_geometry);
        RecreateSurface();
    }
}

void Notepad::EnsureVisible(const std::vector<std::pair<std::string, Rect>>& monitors,
                            const std::string& fallbackName, const Rect& fallbackWorkArea)
{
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
        m_connection.MoveResizeWindow(m_window, m_geometry);
        RecreateSurface();
    }
}

void Notepad::SetGeometry(const Rect& rect, const std::string& monitorName, bool persist)
{
    m_geometry = rect;
    m_geometry.width = std::max(1, m_geometry.width);
    m_geometry.height = std::max(1, m_geometry.height);
    if (!monitorName.empty())
        m_monitorName = monitorName;
    m_hasSavedGeometry = true;

    if (m_window != 0)
    {
        m_connection.MoveResizeWindow(m_window, m_geometry);
        RecreateSurface();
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

    if (m_window == 0)
    {
        XSetWindowAttributes attrs{};
        attrs.override_redirect = True;
        attrs.background_pixel = m_theme.background;
        attrs.event_mask = ExposureMask | KeyPressMask | KeyReleaseMask | ButtonPressMask | Button1MotionMask;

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

        RecreateSurface();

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
        RecreateSurface();
    }

    if (!m_loaded)
    {
        Load();
        m_loaded = true;
    }

    if (m_open)
        Redraw();
}

void Notepad::Open()
{
    if (m_window == 0)
        return;

    m_open = true;
    m_caretOn = true;
    m_edit.multiline = true;
    m_edit.caret = ClampGraphemeBoundary(m_text, m_edit.caret);
    m_edit.anchor = ClampGraphemeBoundary(m_text, m_edit.anchor);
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

size_t Notepad::IndexFromPoint(int x, int y)
{
    if (!m_surface) return m_text.size();
    cairo_t* cr = cairo_create(m_surface);
    PangoLayout* layout = pango_cairo_create_layout(cr);
    if (m_fontDesc) pango_layout_set_font_description(layout, m_fontDesc);
    ApplyParagraphWrap(layout, m_geometry.width - 2 * kPadding);
    pango_layout_set_text(layout, m_text.data(), static_cast<int>(m_text.size()));

    int index = 0;
    int trailing = 0;
    int localX = std::max(0, x - kPadding);
    int localY = std::max(0, y - kPadding + m_scrollY);
    pango_layout_xy_to_index(layout, localX * PANGO_SCALE, localY * PANGO_SCALE, &index, &trailing);
    size_t pos = static_cast<size_t>(std::clamp(index, 0, static_cast<int>(m_text.size())));
    while (trailing > 0 && pos < m_text.size())
    {
        pos = Utils::Utf8NextBoundary(m_text, pos);
        --trailing;
    }
    pos = ClampGraphemeBoundary(m_text, pos);

    g_object_unref(layout);
    cairo_destroy(cr);
    return pos;
}

bool Notepad::EditEvent(const XEvent& event)
{
    if (m_open && (event.type == ButtonPress || event.type == MotionNotify) && event.xany.window == m_window)
    {
        if (event.type == ButtonPress && (event.xbutton.button == Button4 || event.xbutton.button == Button5))
        {
            int viewHeight = std::max(1, m_geometry.height - 2 * kPadding);
            int maxScroll = std::max(0, m_contentHeight - viewHeight);
            int delta = event.xbutton.button == Button4 ? -kWheelStep : kWheelStep;
            m_scrollY = std::clamp(m_scrollY + delta, 0, maxScroll);
            Redraw();
            return true;
        }
        bool drag = event.type == MotionNotify;
        if (!drag && event.xbutton.button != Button1) return true;
        int x = drag ? event.xmotion.x : event.xbutton.x;
        int y = drag ? event.xmotion.y : event.xbutton.y;
        m_edit.caret = IndexFromPoint(x, y);
        if (!drag && !(event.xbutton.state & ShiftMask)) m_edit.anchor = m_edit.caret;
        m_caretOn = true;
        Redraw();
        return true;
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
    m_caretOn = true;
    MarkDirty();
    if (m_open)
        Redraw();
    return true;
}

NotepadResult Notepad::HandleKeyPress(const XKeyEvent& event)
{
    auto key = EditKey::Lookup(m_xic, event);
    if (key.sym == XK_Escape)
        return NotepadResult::Closed;
    bool changed = m_edit.Key(m_text, key, event, m_clip);
    m_caretOn = true;
    if (changed)
        MarkDirty();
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

void Notepad::EnsureCaretVisible(void* layoutPtr, int viewHeight)
{
    auto* layout = static_cast<PangoLayout*>(layoutPtr);
    PangoRectangle strong{};
    pango_layout_get_cursor_pos(layout, static_cast<int>(m_edit.caret), &strong, nullptr);
    int top = strong.y / PANGO_SCALE;
    int bottom = (strong.y + strong.height) / PANGO_SCALE;
    int maxScroll = std::max(0, m_contentHeight - viewHeight);
    if (top < m_scrollY)
        m_scrollY = top;
    else if (bottom > m_scrollY + viewHeight)
        m_scrollY = bottom - viewHeight;
    m_scrollY = std::clamp(m_scrollY, 0, maxScroll);
}

void Notepad::Redraw()
{
    if (!m_open || m_window == 0)
        return;
    if (!m_surface)
        RecreateSurface();
    if (!m_surface)
        return;

    cairo_t* cr = cairo_create(m_surface);
    SetSourceRgb(cr, m_theme.background);
    cairo_paint(cr);

    int innerWidth = std::max(1, m_geometry.width - 2 * kPadding);
    int viewHeight = std::max(1, m_geometry.height - 2 * kPadding);

    PangoLayout* layout = pango_cairo_create_layout(cr);
    if (m_fontDesc)
        pango_layout_set_font_description(layout, m_fontDesc);
    ApplyParagraphWrap(layout, innerWidth);
    pango_layout_set_spacing(layout, 2 * PANGO_SCALE);
    pango_layout_set_text(layout, m_text.data(), static_cast<int>(m_text.size()));

    int textW = 0, textH = 0;
    pango_layout_get_pixel_size(layout, &textW, &textH);
    m_contentHeight = textH;
    EnsureCaretVisible(layout, viewHeight);

    cairo_save(cr);
    cairo_rectangle(cr, kPadding, kPadding, innerWidth, viewHeight);
    cairo_clip(cr);

    // Selection highlight using Pango layout geometry so wrapped lines and
    // color emoji clusters highlight accurately.
    auto [selStart, selEnd] = std::minmax(m_edit.anchor, m_edit.caret);
    if (selStart < selEnd)
    {
        std::uint32_t selColor = UiTheme::Mix(m_theme.background, m_theme.accent, 38);
        SetSourceRgb(cr, selColor);
        int lineCount = pango_layout_get_line_count(layout);
        for (int i = 0; i < lineCount; ++i)
        {
            PangoLayoutLine* line = pango_layout_get_line_readonly(layout, i);
            size_t lineStart = static_cast<size_t>(line->start_index);
            size_t lineEnd = lineStart + static_cast<size_t>(line->length);
            if (selEnd <= lineStart || selStart > lineEnd) continue;
            size_t a = std::max(selStart, lineStart);
            size_t b = std::min(selEnd, lineEnd);
            if (a == b && !(selStart <= lineEnd && selEnd > lineEnd)) continue;

            PangoRectangle lineInk{}, lineLogical{};
            PangoLayoutIter* iter = pango_layout_get_iter(layout);
            int cur = 0;
            while (cur < i && pango_layout_iter_next_line(iter)) ++cur;
            pango_layout_iter_get_line_extents(iter, &lineInk, &lineLogical);
            pango_layout_iter_free(iter);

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
        }
    }

    // Draw wrapped UTF-8 text (including color emoji via Pango/fontconfig).
    cairo_move_to(cr, kPadding, kPadding - m_scrollY);
    SetSourceRgb(cr, m_theme.foreground);
    pango_cairo_show_layout(cr, layout);

    // Draw caret.
    if (m_caretOn)
    {
        PangoRectangle strong{};
        pango_layout_get_cursor_pos(layout, static_cast<int>(m_edit.caret), &strong, nullptr);
        int cx = kPadding + strong.x / PANGO_SCALE;
        int cy = kPadding - m_scrollY + strong.y / PANGO_SCALE;
        int ch = std::max(14, strong.height / PANGO_SCALE);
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

    g_object_unref(layout);
    cairo_destroy(cr);
    cairo_surface_flush(m_surface);
    XFlush(m_connection.GetDisplay());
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
