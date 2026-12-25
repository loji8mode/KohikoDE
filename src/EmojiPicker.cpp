#include "EmojiPicker.h"

#include "Config.h"
#include "XConnection.h"

#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <cairo-xlib.h>
#include <dlfcn.h>
#include <pango/pangocairo.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace Kohiko
{
namespace
{
constexpr int kPad = 10;
constexpr int kSearchY = 10;
constexpr int kSearchH = 32;
constexpr int kCatY = 48;
constexpr int kCatH = 30;
constexpr int kGridY = 84;
constexpr int kHintH = 24;
constexpr int kGridH = EmojiPicker::kHeight - kGridY - kHintH - 4;
constexpr int kGridW = EmojiPicker::kWidth - 2 * kPad - 6;
constexpr int kWheelStep = 40;
constexpr int kEmojiCols = 8;
constexpr int kSymbolCols = 11;
constexpr int kEmojiCellH = 38;
constexpr int kSymbolCellH = 32;
constexpr int kKaomojiCellH = 34;

void SetRgb(cairo_t* cr, std::uint32_t rgb)
{
    cairo_set_source_rgb(
        cr,
        ((rgb >> 16) & 0xFF) / 255.0,
        ((rgb >> 8) & 0xFF) / 255.0,
        (rgb & 0xFF) / 255.0);
}

void RoundRect(cairo_t* cr, double x, double y, double w, double h, double r)
{
    double rad = std::min({r, w * 0.5, h * 0.5});
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - rad, y + rad, rad, -M_PI * 0.5, 0.0);
    cairo_arc(cr, x + w - rad, y + h - rad, rad, 0.0, M_PI * 0.5);
    cairo_arc(cr, x + rad, y + h - rad, rad, M_PI * 0.5, M_PI);
    cairo_arc(cr, x + rad, y + rad, rad, M_PI, M_PI * 1.5);
    cairo_close_path(cr);
}

PangoFontDescription* MakePangoFont(const std::string& family, int pixelSize, bool bold = false)
{
    auto* desc = pango_font_description_new();
    std::string fam = family;
    auto colon = fam.find(':');
    if (colon != std::string::npos) fam = fam.substr(0, colon);
    if (fam.empty()) fam = "Noto Sans, sans-serif";
    pango_font_description_set_family(desc, fam.c_str());
    pango_font_description_set_weight(desc, bold ? PANGO_WEIGHT_SEMIBOLD : PANGO_WEIGHT_NORMAL);
    pango_font_description_set_absolute_size(desc, pixelSize * PANGO_SCALE);
    return desc;
}

bool IsDarkTheme(const UiTheme& theme)
{
    int r = (theme.background >> 16) & 0xFF;
    int g = (theme.background >> 8) & 0xFF;
    int b = theme.background & 0xFF;
    return (r * 299 + g * 587 + b * 114) < 128000;
}

} // namespace

EmojiPicker::EmojiPicker(XConnection& connection)
    : m_connection(connection)
{
    m_searchEdit.multiline = false;
}

EmojiPicker::~EmojiPicker()
{
    ClearGlyphCache();
    Display* display = m_connection.GetDisplay();
    if (display)
    {
        if (m_xic) XDestroyIC(m_xic);
        if (m_xim) XCloseIM(m_xim);
        if (m_surface) cairo_surface_destroy(m_surface);
        if (m_window) XDestroyWindow(display, m_window);
        if (m_clipWindow) XDestroyWindow(display, m_clipWindow);
    }
    if (m_uiFont) pango_font_description_free(m_uiFont);
    if (m_smallFont) pango_font_description_free(m_smallFont);
    if (m_emojiFont) pango_font_description_free(m_emojiFont);
    if (m_xtstLib) dlclose(m_xtstLib);
}

void EmojiPicker::ClearGlyphCache()
{
    for (auto& entry : m_glyphLru)
        if (entry.surface) cairo_surface_destroy(entry.surface);
    m_glyphLru.clear();
    m_glyphMap.clear();
}

void EmojiPicker::Configure(const Config& config)
{
    UiTheme newTheme = UiTheme::From(config);
    std::string newFont = NativeFont(config, 13);
    bool changed = !(newTheme == m_theme) || newFont != m_fontSpec;
    m_theme = newTheme;
    m_fontSpec = newFont;

    if (m_uiFont) pango_font_description_free(m_uiFont);
    if (m_smallFont) pango_font_description_free(m_smallFont);
    if (m_emojiFont) pango_font_description_free(m_emojiFont);
    m_uiFont = MakePangoFont(m_fontSpec, 13);
    m_smallFont = MakePangoFont(m_fontSpec, 11);
    m_emojiFont = MakePangoFont("Noto Color Emoji, " + m_fontSpec, 22);

    if (changed)
        ClearGlyphCache();

    if (m_window)
    {
        Display* d = m_connection.GetDisplay();
        XSetWindowBackground(d, m_window, m_theme.background);
        XSetWindowBorder(d, m_window, m_theme.border);
        if (m_open)
            Redraw();
    }
}

void EmojiPicker::EnsureWindow()
{
    Display* d = m_connection.GetDisplay();
    if (!d) return;

    if (m_clipboardAtom == None)
    {
        m_clipboardAtom = XInternAtom(d, "CLIPBOARD", False);
        m_utf8Atom = XInternAtom(d, "UTF8_STRING", False);
        m_targetsAtom = XInternAtom(d, "TARGETS", False);
        m_plainAtom = XInternAtom(d, "text/plain", False);
        m_plainUtf8Atom = XInternAtom(d, "text/plain;charset=utf-8", False);
        m_timestampAtom = XInternAtom(d, "TIMESTAMP", False);
        m_savePropAtom = XInternAtom(d, "_KOHIKO_EMOJI_SAVED_CLIP", False);
        m_transientAtom = XInternAtom(d, "_KOHIKO_TRANSIENT_PASTE", False);
        m_managerAtom = XInternAtom(d, "CLIPBOARD_MANAGER", False);
        m_preserveAtom = XInternAtom(d, "_KOHIKO_PRESERVE_CLIPBOARD", False);
        m_restoreAtom = XInternAtom(d, "_KOHIKO_RESTORE_CLIPBOARD", False);
    }

    if (!m_uiFont) m_uiFont = MakePangoFont(m_fontSpec.empty() ? "Noto Sans, sans-serif" : m_fontSpec, 13);
    if (!m_smallFont) m_smallFont = MakePangoFont(m_fontSpec.empty() ? "Noto Sans, sans-serif" : m_fontSpec, 11);
    if (!m_emojiFont) m_emojiFont = MakePangoFont("Noto Color Emoji, Noto Sans, sans-serif", 22);

    int screen = m_connection.Screen();
    if (!m_clipWindow)
    {
        XSetWindowAttributes attrs{};
        attrs.override_redirect = True;
        m_clipWindow = XCreateWindow(d, m_connection.Root(), -30, -30, 1, 1, 0,
                                     DefaultDepth(d, screen), InputOutput,
                                     DefaultVisual(d, screen), CWOverrideRedirect, &attrs);
        XSelectInput(d, m_clipWindow, PropertyChangeMask);
    }

    if (m_window) return;

    XSetWindowAttributes attrs{};
    attrs.override_redirect = True;
    attrs.background_pixel = m_theme.background;
    attrs.border_pixel = m_theme.border;
    attrs.event_mask = ExposureMask | KeyPressMask | KeyReleaseMask | ButtonPressMask | PointerMotionMask |
                       LeaveWindowMask | EnterWindowMask;

    m_window = XCreateWindow(
        d,
        m_connection.Root(),
        m_geometry.x, m_geometry.y,
        static_cast<unsigned int>(kWidth),
        static_cast<unsigned int>(kHeight),
        1,
        DefaultDepth(d, screen),
        InputOutput,
        DefaultVisual(d, screen),
        CWOverrideRedirect | CWBackPixel | CWBorderPixel | CWEventMask,
        &attrs);

    m_surface = cairo_xlib_surface_create(d, m_window, DefaultVisual(d, screen), kWidth, kHeight);

    m_xim = XOpenIM(d, nullptr, nullptr, nullptr);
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

Rect EmojiPicker::PlaceNearPointer(const Point& pointer, const Rect& monitorWorkArea, int width, int height)
{
    const int margin = std::clamp(std::min(monitorWorkArea.width, monitorWorkArea.height) / 4, 0, 6);
    width = std::clamp(width, 1, std::max(1, monitorWorkArea.width - 2 * margin - 2));
    height = std::clamp(height, 1, std::max(1, monitorWorkArea.height - 2 * margin - 2));
    int x = pointer.x + 12;
    int y = pointer.y + 18;
    if (x + width > monitorWorkArea.Right() - margin)
        x = pointer.x - width - 12;
    if (y + height > monitorWorkArea.Bottom() - margin)
        y = pointer.y - height - 12;

    int minX = monitorWorkArea.x + margin;
    int maxX = std::max(minX, monitorWorkArea.Right() - width - margin - 2);
    int minY = monitorWorkArea.y + margin;
    int maxY = std::max(minY, monitorWorkArea.Bottom() - height - margin - 2);
    x = std::clamp(x, minX, maxX);
    y = std::clamp(y, minY, maxY);
    return {x, y, width, height};
}

void EmojiPicker::Open(const Point& pointer, const Rect& monitorWorkArea)
{
    m_catalog.EnsureLoaded();
    EnsureWindow();
    if (!m_window) return;

    if (m_open)
    {
        Raise();
        return;
    }

    m_searchFocused = false;
    m_hoverCategory = -1;
    m_hoverCell = -1;
    RebuildItems();
    RebuildLayout();

    Display* d = m_connection.GetDisplay();
    Reposition(pointer, monitorWorkArea);
    m_open = true;
    XSetWindowBackground(d, m_window, m_theme.background);
    XSetWindowBorder(d, m_window, m_theme.border);
    m_connection.MapWindow(m_window);
    m_connection.Raise(m_window);
    Redraw();
}

void EmojiPicker::Close()
{
    if (!m_open) return;
    m_open = false;
    CancelPastes();
    m_searchFocused = false;
    m_hoverCategory = -1;
    m_hoverCell = -1;
    m_searchClip.Cancel();
    if (m_xic) XUnsetICFocus(m_xic);
    if (m_window) m_connection.UnmapWindow(m_window);
}

void EmojiPicker::Reposition(const Point& pointer, const Rect& monitorWorkArea)
{
    const auto geometry = PlaceNearPointer(pointer, monitorWorkArea);
    if (geometry == m_geometry)
        return;
    m_geometry = geometry;
    m_connection.MoveResizeWindow(m_window, m_geometry);
    cairo_xlib_surface_set_size(m_surface, m_geometry.width, m_geometry.height);
    if (m_open)
        Redraw();
}

void EmojiPicker::Raise()
{
    if (m_open && m_window)
        m_connection.Raise(m_window);
}

void EmojiPicker::SetSearchFocused(bool focused)
{
    if (m_searchFocused == focused) return;
    m_searchFocused = focused;
    if (m_xic)
    {
        if (focused) XSetICFocus(m_xic);
        else XUnsetICFocus(m_xic);
    }
    if (m_open) Redraw();
}

void EmojiPicker::ClearSearchFocus()
{
    SetSearchFocused(false);
}

int EmojiPicker::MeasureTextPx(const std::string& text, int fontPx)
{
    if (!m_surface || text.empty()) return 0;
    cairo_t* cr = cairo_create(m_surface);
    PangoLayout* layout = pango_cairo_create_layout(cr);
    auto* desc = MakePangoFont(m_fontSpec.empty() ? "Noto Sans, sans-serif" : m_fontSpec, fontPx);
    pango_layout_set_font_description(layout, desc);
    pango_layout_set_text(layout, text.data(), static_cast<int>(text.size()));
    int w = 0, h = 0;
    pango_layout_get_pixel_size(layout, &w, &h);
    pango_font_description_free(desc);
    g_object_unref(layout);
    cairo_destroy(cr);
    return w;
}

void EmojiPicker::RebuildItems()
{
    m_displayItems.clear();
    if (!m_query.empty())
    {
        auto indices = m_catalog.Search(m_query, 512);
        const auto& all = m_catalog.All();
        m_displayItems.reserve(indices.size());
        for (size_t idx : indices) m_displayItems.push_back(all[idx]);
    }
    else if (m_category == static_cast<int>(EmojiCategory::Recent))
    {
        m_displayItems = m_catalog.RecentItems();
    }
    else
    {
        auto indices = m_catalog.ItemsInCategory(m_category);
        const auto& all = m_catalog.All();
        m_displayItems.reserve(indices.size());
        for (size_t idx : indices) m_displayItems.push_back(all[idx]);
    }
    m_scrollY = 0;
    m_hoverCell = -1;
}

void EmojiPicker::RebuildLayout()
{
    m_rows.clear();
    m_cells.clear();
    m_contentHeight = 0;
    if (m_displayItems.empty())
    {
        m_maxColsInView = m_category == static_cast<int>(EmojiCategory::Symbols) ? kSymbolCols
                        : m_category == static_cast<int>(EmojiCategory::Kaomoji) ? 3
                                                                                 : kEmojiCols;
        return;
    }

    const int gap = 4;
    const bool pureSearch = !m_query.empty();
    const bool recentCat = !pureSearch && m_category == static_cast<int>(EmojiCategory::Recent);
    const bool kaomojiCat = !pureSearch && m_category == static_cast<int>(EmojiCategory::Kaomoji);
    const bool symbolCat = !pureSearch && m_category == static_cast<int>(EmojiCategory::Symbols);

    if (!pureSearch && !recentCat && !kaomojiCat)
    {
        int cols = symbolCat ? kSymbolCols : kEmojiCols;
        int cellH = symbolCat ? kSymbolCellH : kEmojiCellH;
        int cellW = (kGridW - gap * (cols - 1)) / cols;
        m_maxColsInView = cols;
        int y = 0;
        for (size_t i = 0; i < m_displayItems.size();)
        {
            std::vector<size_t> row;
            for (int c = 0; c < cols && i < m_displayItems.size(); ++c, ++i)
            {
                row.push_back(i);
                m_cells.push_back({i, {c * (cellW + gap), y, cellW, cellH}});
            }
            m_rows.push_back(std::move(row));
            y += cellH + gap;
        }
        m_contentHeight = y;
        return;
    }

    // Dynamic multi-column packing for Kaomoji (3-4 per row, never 1-column!),
    // Recently Used, and mixed search results.
    const int baseCols = kaomojiCat ? 4 : kEmojiCols;
    const int unitW = (kGridW - gap * (baseCols - 1)) / baseCols;
    int maxRowCols = 0;
    int y = 0;
    size_t i = 0;
    while (i < m_displayItems.size())
    {
        std::vector<size_t> row;
        int x = 0;
        int rowH = kaomojiCat ? kKaomojiCellH : kEmojiCellH;
        while (i < m_displayItems.size())
        {
            const auto& item = m_displayItems[i];
            int wantW = unitW;
            if (item.category == static_cast<int>(EmojiCategory::Kaomoji))
            {
                int textW = MeasureTextPx(item.text, 12) + 14;
                if (kaomojiCat)
                {
                    // Pack 3-4 kaomoji per row, giving long kaomoji 2 slots so nothing clips.
                    int slots = textW > unitW ? 2 : 1;
                    if (textW > unitW * 2 + gap) slots = 3;
                    if (slots > baseCols) slots = baseCols;
                    wantW = slots * unitW + (slots - 1) * gap;
                }
                else
                {
                    int minSlots = std::max(2, (textW + unitW - 1) / (unitW + gap));
                    minSlots = std::min(minSlots, baseCols);
                    wantW = minSlots * unitW + (minSlots - 1) * gap;
                }
            }
            else if (item.category == static_cast<int>(EmojiCategory::Symbols))
            {
                wantW = (kGridW - gap * (kSymbolCols - 1)) / kSymbolCols;
            }
            if (!row.empty() && x + wantW > kGridW)
                break;
            int w = std::min(wantW, kGridW - x);
            m_cells.push_back({i, {x, y, w, rowH}});
            row.push_back(i);
            x += w + gap;
            ++i;
            if (x + 28 > kGridW) break;
        }
        maxRowCols = std::max(maxRowCols, static_cast<int>(row.size()));
        m_rows.push_back(std::move(row));
        y += rowH + gap;
    }
    m_maxColsInView = std::max(1, maxRowCols);
    m_contentHeight = y;
}

cairo_surface_t* EmojiPicker::GetCellSurface(const std::string& text, int maxW, int maxH, int fontPx, bool emojiFont)
{
    std::string key = std::to_string(fontPx) + (emojiFont ? ":e:" : ":t:") +
                      std::to_string(maxW) + "x" + std::to_string(maxH) + ":" + text;
    if (auto it = m_glyphMap.find(key); it != m_glyphMap.end())
    {
        m_glyphLru.splice(m_glyphLru.begin(), m_glyphLru, it->second);
        return it->second->surface;
    }

    int sw = std::max(1, maxW);
    int sh = std::max(1, maxH);
    cairo_surface_t* surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, sw, sh);
    cairo_t* cr = cairo_create(surf);
    cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
    cairo_paint(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

    PangoLayout* layout = pango_cairo_create_layout(cr);
    PangoFontDescription* desc = emojiFont
        ? MakePangoFont("Noto Color Emoji, " + (m_fontSpec.empty() ? "Noto Sans, sans-serif" : m_fontSpec), fontPx)
        : MakePangoFont(m_fontSpec.empty() ? "Noto Sans, sans-serif" : m_fontSpec, fontPx);
    pango_layout_set_font_description(layout, desc);
    pango_layout_set_text(layout, text.data(), static_cast<int>(text.size()));
    pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
    pango_layout_set_width(layout, (sw - 4) * PANGO_SCALE);
    pango_layout_set_alignment(layout, PANGO_ALIGN_CENTER);

    int lw = 0, lh = 0;
    pango_layout_get_pixel_size(layout, &lw, &lh);
    // Pango already centers text within the (sw - 4) layout width when
    // PANGO_ALIGN_CENTER is set; moving by (sw - lw)/2 double-centers it.
    double ox = 2.0;
    double oy = std::max(0.0, (sh - lh) * 0.5);
    cairo_move_to(cr, ox, oy);
    SetRgb(cr, m_theme.foreground);
    pango_cairo_show_layout(cr, layout);

    pango_font_description_free(desc);
    g_object_unref(layout);
    cairo_destroy(cr);
    cairo_surface_flush(surf);

    if (m_glyphLru.size() >= kMaxGlyphCache)
    {
        auto& old = m_glyphLru.back();
        m_glyphMap.erase(old.key);
        if (old.surface) cairo_surface_destroy(old.surface);
        m_glyphLru.pop_back();
    }
    m_glyphLru.push_front({key, surf, sw, sh});
    m_glyphMap[key] = m_glyphLru.begin();
    return surf;
}

void EmojiPicker::SetStatus(const std::string& text, std::chrono::milliseconds ttl)
{
    m_status = text;
    m_statusUntil = std::chrono::steady_clock::now() + ttl;
    m_hasStatusDeadline = true;
    if (m_open) Redraw();
}

void EmojiPicker::Redraw()
{
    if (!m_open || !m_surface) return;

    cairo_t* cr = cairo_create(m_surface);
    cairo_scale(cr, double(m_geometry.width) / kWidth, double(m_geometry.height) / kHeight);
    SetRgb(cr, m_theme.background);
    cairo_paint(cr);

    // Subtle outer frame inset line for light/dark theme separation.
    RoundRect(cr, 0.5, 0.5, kWidth - 1, kHeight - 1, 6);
    SetRgb(cr, m_theme.border);
    cairo_set_line_width(cr, 1.0);
    cairo_stroke(cr);

    // 1. Compact search field (accent border ONLY when explicitly focused).
    Rect searchRect{kPad, kSearchY, kWidth - 2 * kPad, kSearchH};
    RoundRect(cr, searchRect.x, searchRect.y, searchRect.width, searchRect.height, 7);
    SetRgb(cr, m_theme.field);
    cairo_fill_preserve(cr);
    SetRgb(cr, m_searchFocused ? m_theme.accent : m_theme.border);
    cairo_set_line_width(cr, m_searchFocused ? 1.6 : 1.0);
    cairo_stroke(cr);

    {
        PangoLayout* layout = pango_cairo_create_layout(cr);
        pango_layout_set_font_description(layout, m_uiFont);
        std::string display = m_query.empty() ? "Search emoji, kaomoji, symbols…" : m_query;
        pango_layout_set_text(layout, display.data(), static_cast<int>(display.size()));
        int tw = 0, th = 0;
        pango_layout_get_pixel_size(layout, &tw, &th);
        cairo_save(cr);
        cairo_rectangle(cr, searchRect.x + 8, searchRect.y + 2, searchRect.width - 16, searchRect.height - 4);
        cairo_clip(cr);
        int textX = searchRect.x + 10;
        int textY = searchRect.y + (searchRect.height - th) / 2;
        cairo_move_to(cr, textX, textY);
        SetRgb(cr, m_query.empty() ? m_theme.muted : m_theme.foreground);
        pango_cairo_show_layout(cr, layout);
        if (m_searchFocused)
        {
            PangoRectangle strong{};
            pango_layout_get_cursor_pos(layout, m_query.empty() ? 0 : static_cast<int>(m_searchEdit.caret), &strong, nullptr);
            int cx = textX + strong.x / PANGO_SCALE;
            SetRgb(cr, m_theme.accent);
            cairo_rectangle(cr, cx, searchRect.y + 7, 1.5, searchRect.height - 14);
            cairo_fill(cr);
        }
        cairo_restore(cr);
        g_object_unref(layout);
    }

    // 2. Single horizontal icon-only category row (11 categories).
    const auto& cats = EmojiCategories();
    const int catCount = static_cast<int>(cats.size());
    const int catBarW = kWidth - 2 * kPad;
    const int catW = catBarW / catCount;
    for (int i = 0; i < catCount; ++i)
    {
        Rect crct{kPad + i * catW, kCatY, catW - 2, kCatH};
        bool selected = m_query.empty() && m_category == i;
        bool hovered = m_hoverCategory == i;
        if (selected || hovered)
        {
            RoundRect(cr, crct.x, crct.y, crct.width, crct.height, 6);
            SetRgb(cr, selected ? m_theme.surfaceActive : m_theme.surfaceHover);
            cairo_fill(cr);
            if (selected)
            {
                SetRgb(cr, m_theme.accent);
                cairo_rectangle(cr, crct.x + 6, crct.Bottom() - 2, crct.width - 12, 2);
                cairo_fill(cr);
            }
        }
        bool isTextIcon = (cats[i].id == EmojiCategory::Kaomoji || cats[i].id == EmojiCategory::Symbols);
        auto* surf = GetCellSurface(cats[i].label, crct.width, crct.height, isTextIcon ? 14 : 16, !isTextIcon);
        if (surf)
        {
            cairo_set_source_surface(cr, surf, crct.x, crct.y);
            cairo_paint(cr);
        }
    }

    // Subtle divider under category row.
    SetRgb(cr, m_theme.border);
    cairo_rectangle(cr, kPad, kGridY - 4, kWidth - 2 * kPad, 1);
    cairo_fill(cr);

    // 3. Scrollable grid viewport (renders ONLY visible cells).
    cairo_save(cr);
    cairo_rectangle(cr, kPad, kGridY, kGridW, kGridH);
    cairo_clip(cr);

    if (m_displayItems.empty())
    {
        PangoLayout* emptyLayout = pango_cairo_create_layout(cr);
        pango_layout_set_font_description(emptyLayout, m_uiFont);
        const char* msg = !m_query.empty() ? "No matches found"
                        : m_category == static_cast<int>(EmojiCategory::Recent) ? "No recently used items yet"
                                                                                : "Emoji dataset unavailable";
        pango_layout_set_text(emptyLayout, msg, -1);
        int ew = 0, eh = 0;
        pango_layout_get_pixel_size(emptyLayout, &ew, &eh);
        cairo_move_to(cr, kPad + (kGridW - ew) / 2, kGridY + (kGridH - eh) / 2);
        SetRgb(cr, m_theme.muted);
        pango_cairo_show_layout(cr, emptyLayout);
        g_object_unref(emptyLayout);
    }
    else
    {
        for (size_t idx = 0; idx < m_cells.size(); ++idx)
        {
            const auto& cell = m_cells[idx];
            int cy = cell.rect.y - m_scrollY;
            if (cy + cell.rect.height < 0) continue;
            if (cy > kGridH) break;
            int sx = kPad + cell.rect.x;
            int sy = kGridY + cy;
            if (static_cast<int>(idx) == m_hoverCell)
            {
                RoundRect(cr, sx, sy, cell.rect.width, cell.rect.height, 6);
                SetRgb(cr, m_theme.surfaceHover);
                cairo_fill(cr);
            }
            const auto& item = m_displayItems[cell.itemIndex];
            bool isEmoji = item.category >= 1 && item.category <= 8;
            bool isKaomoji = item.category == static_cast<int>(EmojiCategory::Kaomoji);
            int px = isEmoji ? 21 : (isKaomoji ? 11 : 16);
            auto* surf = GetCellSurface(item.text, cell.rect.width, cell.rect.height, px, isEmoji);
            if (surf)
            {
                cairo_set_source_surface(cr, surf, sx, sy);
                cairo_paint(cr);
            }
        }
    }
    cairo_restore(cr);

    // Slim scrollbar when overflowing.
    if (m_contentHeight > kGridH)
    {
        int thumbH = std::max(24, (kGridH * kGridH) / m_contentHeight);
        int maxScroll = std::max(1, m_contentHeight - kGridH);
        int thumbY = kGridY + ((kGridH - thumbH) * m_scrollY) / maxScroll;
        std::uint32_t thumbCol = IsDarkTheme(m_theme) ? UiTheme::Mix(m_theme.border, m_theme.foreground, 25)
                                                      : UiTheme::Mix(m_theme.border, m_theme.foreground, 35);
        RoundRect(cr, kWidth - kPad - 2, thumbY, 4, thumbH, 2);
        SetRgb(cr, thumbCol);
        cairo_fill(cr);
    }

    // 4. Minimal bottom hint.
    SetRgb(cr, m_theme.border);
    cairo_rectangle(cr, kPad, kHeight - kHintH - 2, kWidth - 2 * kPad, 1);
    cairo_fill(cr);

    std::string footer = "Esc to close";
    if (m_hasStatusDeadline && std::chrono::steady_clock::now() < m_statusUntil && !m_status.empty())
        footer = m_status;
    else if (m_hoverCell >= 0 && m_hoverCell < static_cast<int>(m_cells.size()))
        footer = m_displayItems[m_cells[m_hoverCell].itemIndex].enName;
    else if (m_hoverCategory >= 0 && m_hoverCategory < catCount)
        footer = cats[m_hoverCategory].tooltip;

    PangoLayout* foot = pango_cairo_create_layout(cr);
    pango_layout_set_font_description(foot, m_smallFont);
    pango_layout_set_text(foot, footer.data(), static_cast<int>(footer.size()));
    pango_layout_set_ellipsize(foot, PANGO_ELLIPSIZE_END);
    pango_layout_set_width(foot, (kWidth - 2 * kPad) * PANGO_SCALE);
    int fw = 0, fh = 0;
    pango_layout_get_pixel_size(foot, &fw, &fh);
    cairo_move_to(cr, kPad, kHeight - kHintH + (kHintH - fh) / 2);
    SetRgb(cr, m_theme.muted);
    pango_cairo_show_layout(cr, foot);
    g_object_unref(foot);

    cairo_destroy(cr);
    cairo_surface_flush(m_surface);
    XFlush(m_connection.GetDisplay());
}

void EmojiPicker::HandleExpose()
{
    Redraw();
}

bool EmojiPicker::HandleKeyPress(const XKeyEvent& event)
{
    if (!m_open || !m_searchFocused) return false;
    auto key = EditKey::Lookup(m_xic, event);
    if (key.sym == XK_Escape) return false; // handled by WindowManager global Escape path
    if (key.sym == XK_Return || key.sym == XK_KP_Enter) return true;
    bool changed = m_searchEdit.Key(m_query, key, event, m_searchClip);
    if (changed)
    {
        RebuildItems();
        RebuildLayout();
    }
    Redraw();
    return true;
}

bool EmojiPicker::HandleEvent(const XEvent& event)
{
    // Restoration may finish after the picker closes.
    if (event.type == SelectionRequest && event.xselectionrequest.owner == m_clipWindow &&
        event.xselectionrequest.selection == m_clipboardAtom)
    {
        const auto& request = event.xselectionrequest;
        const bool serving = m_pastePhase == PastePhase::ServingPaste && m_currentPaste &&
                             TargetHasFocus(m_currentPaste->target);
        if (ReplySelectionRequest(request, serving ? m_currentPaste->text : std::string{}) &&
            !m_pasteServed)
        {
            m_pasteServed = true;
            m_pasteDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(80);
            m_lastAction = "injected";
        }
        return true;
    }
    if (event.type == SelectionClear && event.xselectionclear.window == m_clipWindow &&
        event.xselectionclear.selection == m_clipboardAtom)
    {
        if (m_pastePhase == PastePhase::ServingPaste)
        {
            m_pendingPastes.clear();
            FinishPaste();
        }
        return true;
    }
    if (event.type == SelectionNotify && event.xselection.requestor == m_clipWindow &&
        event.xselection.selection == m_managerAtom)
    {
        const auto& response = event.xselection;
        if (m_pastePhase == PastePhase::PreservingClipboard && response.target == m_preserveAtom)
        {
            auto* d = m_connection.GetDisplay();
            Atom type = None;
            int format = 0;
            unsigned long count = 0, left = 0;
            unsigned char* data = nullptr;
            if (response.property == m_savePropAtom &&
                XGetWindowProperty(d, m_clipWindow, m_savePropAtom, 0, 1, True, XA_WINDOW,
                                   &type, &format, &count, &left, &data) == Success &&
                type == XA_WINDOW && format == 32 && count == 1 && !left && data &&
                *reinterpret_cast<unsigned long*>(data) == m_previousClipboardOwner)
            {
                XFree(data);
                BeginServingPaste();
            }
            else
            {
                if (data) XFree(data);
                ExplainInsertion("Clipboard could not be preserved");
                FinishPaste();
            }
        }
        else if (m_pastePhase == PastePhase::RestoringClipboard && response.target == m_restoreAtom)
        {
            if (response.property == None)
            {
                m_pendingPastes.clear();
                ExplainInsertion("Clipboard changed during paste");
            }
            FinishPaste();
        }
        return true;
    }

    std::string searchPaste;
    if (m_open && m_searchClip.Handle(event, m_window, searchPaste))
    {
        if (event.type == SelectionNotify && !searchPaste.empty() && m_searchEdit.Insert(m_query, searchPaste))
        {
            RebuildItems();
            RebuildLayout();
            Redraw();
        }
        return true;
    }

    if (!m_open || event.xany.window != m_window)
        return false;

    if (event.type == Expose)
    {
        if (event.xexpose.count == 0) Redraw();
        return true;
    }
    if (event.type == LeaveNotify)
    {
        if (m_hoverCategory != -1 || m_hoverCell != -1)
        {
            m_hoverCategory = -1;
            m_hoverCell = -1;
            Redraw();
        }
        return true;
    }
    if (event.type == MotionNotify)
    {
        int x = event.xmotion.x * kWidth / m_geometry.width;
        int y = event.xmotion.y * kHeight / m_geometry.height;
        int newCat = -1;
        int newCell = -1;
        const int catCount = static_cast<int>(EmojiCategories().size());
        const int catW = (kWidth - 2 * kPad) / catCount;
        if (y >= kCatY && y < kCatY + kCatH && x >= kPad && x < kPad + catW * catCount)
            newCat = (x - kPad) / catW;
        else if (y >= kGridY && y < kGridY + kGridH && x >= kPad && x < kPad + kGridW)
        {
            int gx = x - kPad;
            int gy = y - kGridY + m_scrollY;
            for (size_t i = 0; i < m_cells.size(); ++i)
            {
                if (m_cells[i].rect.Contains({gx, gy}))
                {
                    newCell = static_cast<int>(i);
                    break;
                }
            }
        }
        if (newCat != m_hoverCategory || newCell != m_hoverCell)
        {
            m_hoverCategory = newCat;
            m_hoverCell = newCell;
            Redraw();
        }
        return true;
    }
    if (event.type == ButtonPress)
    {
        int x = event.xbutton.x * kWidth / m_geometry.width;
        int y = event.xbutton.y * kHeight / m_geometry.height;
        if (event.xbutton.button == Button4 || event.xbutton.button == Button5)
        {
            int maxScroll = std::max(0, m_contentHeight - kGridH);
            int delta = event.xbutton.button == Button4 ? -kWheelStep : kWheelStep;
            int next = std::clamp(m_scrollY + delta, 0, maxScroll);
            if (next != m_scrollY)
            {
                m_scrollY = next;
                Redraw();
            }
            return true;
        }
        if (event.xbutton.button != Button1)
            return true;

        // 1. Search field click explicitly focuses search input.
        Rect searchRect{kPad, kSearchY, kWidth - 2 * kPad, kSearchH};
        if (searchRect.Contains({x, y}))
        {
            SetSearchFocused(true);
            if (m_onSearchFocusRequest) m_onSearchFocusRequest();
            return true;
        }

        // 2. Category icon click switches category & keeps picker open.
        const int catCount = static_cast<int>(EmojiCategories().size());
        const int catW = (kWidth - 2 * kPad) / catCount;
        if (y >= kCatY && y < kCatY + kCatH && x >= kPad && x < kPad + catW * catCount)
        {
            int cat = (x - kPad) / catW;
            m_category = cat;
            if (!m_query.empty())
            {
                m_query.clear();
                m_searchEdit.Reset(0);
            }
            RebuildItems();
            RebuildLayout();
            Redraw();
            return true;
        }

        // 3. Grid item click inserts item, records recent, keeps picker OPEN.
        if (y >= kGridY && y < kGridY + kGridH && x >= kPad && x < kPad + kGridW)
        {
            int gx = x - kPad;
            int gy = y - kGridY + m_scrollY;
            for (const auto& cell : m_cells)
            {
                if (cell.rect.Contains({gx, gy}))
                {
                    std::string chosen = m_displayItems[cell.itemIndex].text;
                    m_catalog.RecordRecent(chosen);
                    if (m_category == static_cast<int>(EmojiCategory::Recent) && m_query.empty())
                    {
                        RebuildItems();
                        RebuildLayout();
                    }
                    if (m_onSelect) m_onSelect(chosen);
                    Redraw();
                    return true;
                }
            }
        }
        return true;
    }
    return false;
}

void EmojiPicker::SetTransientProp(bool transient)
{
    Display* d = m_connection.GetDisplay();
    if (!d || !m_clipWindow) return;
    unsigned long val = transient ? 1UL : 0UL;
    XChangeProperty(d, m_clipWindow, m_transientAtom, XA_CARDINAL, 32, PropModeReplace,
                    reinterpret_cast<unsigned char*>(&val), 1);
}

bool EmojiPicker::ReplySelectionRequest(const XSelectionRequestEvent& req, const std::string& payload)
{
    Display* d = m_connection.GetDisplay();
    XEvent reply{};
    auto& a = reply.xselection;
    a.type = SelectionNotify;
    a.display = d;
    a.requestor = req.requestor;
    a.selection = req.selection;
    a.target = req.target;
    a.time = req.time;
    a.property = req.property ? req.property : req.target;

    bool served = false;
    if (payload.empty())
        a.property = None;
    else if (req.target == m_targetsAtom)
    {
        Atom supported[] = {m_targetsAtom, m_timestampAtom, m_utf8Atom, m_plainUtf8Atom, m_plainAtom};
        XChangeProperty(d, a.requestor, a.property, XA_ATOM, 32, PropModeReplace,
                        reinterpret_cast<unsigned char*>(supported), 5);
    }
    else if (req.target == m_timestampAtom)
    {
        Time ts = CurrentTime;
        XChangeProperty(d, a.requestor, a.property, XA_INTEGER, 32, PropModeReplace,
                        reinterpret_cast<unsigned char*>(&ts), 1);
    }
    else if (req.target == m_utf8Atom || req.target == m_plainUtf8Atom || req.target == m_plainAtom)
    {
        XChangeProperty(d, a.requestor, a.property, req.target, 8, PropModeReplace,
                        reinterpret_cast<const unsigned char*>(payload.data()), static_cast<int>(payload.size()));
        served = true;
    }
    else
    {
        a.property = None;
    }
    XSendEvent(d, a.requestor, False, 0, &reply);
    XFlush(d);
    return served;
}

bool EmojiPicker::LoadXTest()
{
    if (m_xtestFakeKeyEvent) return true;
    if (!m_xtstLib) m_xtstLib = dlopen("libXtst.so.6", RTLD_LAZY | RTLD_LOCAL);
    if (!m_xtstLib) return false;
    m_xtestFakeKeyEvent = reinterpret_cast<XTestFakeKeyEventFn>(dlsym(m_xtstLib, "XTestFakeKeyEvent"));
    return m_xtestFakeKeyEvent != nullptr;
}

bool EmojiPicker::IsTargetValid(::Window target) const
{
    if (target == None || target == m_window || target == m_clipWindow) return false;
    Display* d = m_connection.GetDisplay();
    XWindowAttributes attrs{};
    // Guard against stale destroyed target IDs inside X error handler.
    return XGetWindowAttributes(d, target, &attrs) != 0 && attrs.map_state == IsViewable;
}

bool EmojiPicker::TargetHasFocus(::Window target) const
{
    if (!IsTargetValid(target))
        return false;
    auto* d = m_connection.GetDisplay();
    auto focus = m_connection.CurrentFocus();
    for (int depth = 0; depth < 16 && focus != None && focus != PointerRoot; ++depth)
    {
        if (focus == target)
            return true;
        if (focus == m_connection.Root())
            break;
        ::Window root, parent;
        ::Window* children = nullptr;
        unsigned int count = 0;
        if (!XQueryTree(d, focus, &root, &parent, &children, &count))
            break;
        if (children) XFree(children);
        focus = parent;
    }
    return false;
}

void EmojiPicker::ExplainInsertion(const std::string& reason)
{
    m_lastAction = "blocked";
    SetStatus(reason);
}

void EmojiPicker::InjectIntoWindow(::Window target, const std::string& utf8)
{
    if (!TargetHasFocus(target))
    {
        ExplainInsertion("Focus the original window to insert");
        return;
    }
    if (!LoadXTest())
    {
        ExplainInsertion("External paste requires XTEST");
        return;
    }
    if (m_pendingPastes.size() >= 8)
    {
        ExplainInsertion("Paste queue is full");
        return;
    }
    m_pendingPastes.push_back({target, utf8});
    if (m_pastePhase == PastePhase::Idle)
        StartNextPaste();
}

void EmojiPicker::StartNextPaste()
{
    if (!m_open || m_pendingPastes.empty())
        return;
    m_currentPaste = std::move(m_pendingPastes.front());
    m_pendingPastes.pop_front();
    auto* d = m_connection.GetDisplay();
    m_previousClipboardOwner = XGetSelectionOwner(d, m_clipboardAtom);
    if (m_previousClipboardOwner == None)
    {
        BeginServingPaste();
        return;
    }
    m_pastePhase = PastePhase::PreservingClipboard;
    m_pasteDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(300);
    XDeleteProperty(d, m_clipWindow, m_savePropAtom);
    XConvertSelection(d, m_managerAtom, m_preserveAtom, m_savePropAtom, m_clipWindow, CurrentTime);
    XFlush(d);
}

void EmojiPicker::BeginServingPaste()
{
    auto* d = m_connection.GetDisplay();
    const auto ctrl = XKeysymToKeycode(d, XK_Control_L);
    const auto v = XKeysymToKeycode(d, XK_v);
    ::Window root, child;
    int x, y, localX, localY;
    unsigned int mask = 0;

    // Check focus and send the shortcut in one short server transaction.
    // Keep physical modifiers and another client's newer copy intact.
    XGrabServer(d);
    const auto lockVariants = m_connection.LockVariants(0);
    const auto lockMask = lockVariants.back();
    const bool ready = m_open && m_currentPaste && ctrl && v &&
        XGetSelectionOwner(d, m_clipboardAtom) == m_previousClipboardOwner &&
        TargetHasFocus(m_currentPaste->target) &&
        XQueryPointer(d, m_connection.Root(), &root, &child, &x, &y, &localX, &localY, &mask) &&
        !(mask & 0xffu & ~lockMask);
    if (ready)
    {
        SetTransientProp(true);
        XSetSelectionOwner(d, m_clipboardAtom, m_clipWindow, CurrentTime);
        m_xtestFakeKeyEvent(d, ctrl, True, 0);
        m_xtestFakeKeyEvent(d, v, True, 0);
        m_xtestFakeKeyEvent(d, v, False, 0);
        m_xtestFakeKeyEvent(d, ctrl, False, 0);
    }
    XUngrabServer(d);
    XFlush(d);
    if (!ready)
    {
        ExplainInsertion("Focus or clipboard changed before paste");
        FinishPaste();
        return;
    }
    m_pastePhase = PastePhase::ServingPaste;
    m_pasteServed = false;
    m_pasteDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(450);
}

void EmojiPicker::RestoreClipboard()
{
    auto* d = m_connection.GetDisplay();
    if (m_previousClipboardOwner != None)
    {
        m_pastePhase = PastePhase::RestoringClipboard;
        m_pasteDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(300);
        XConvertSelection(d, m_managerAtom, m_restoreAtom, m_savePropAtom, m_clipWindow, CurrentTime);
        XFlush(d);
        return;
    }
    XGrabServer(d);
    if (XGetSelectionOwner(d, m_clipboardAtom) == m_clipWindow)
        XSetSelectionOwner(d, m_clipboardAtom, None, CurrentTime);
    XUngrabServer(d);
    XFlush(d);
    FinishPaste();
}

void EmojiPicker::CancelPastes()
{
    m_pendingPastes.clear();
    if (m_pastePhase == PastePhase::ServingPaste)
        RestoreClipboard();
    else if (m_pastePhase == PastePhase::PreservingClipboard)
        FinishPaste();
}

void EmojiPicker::FinishPaste()
{
    m_currentPaste.reset();
    m_previousClipboardOwner = None;
    m_pastePhase = PastePhase::Idle;
    StartNextPaste();
}

std::optional<std::chrono::steady_clock::time_point> EmojiPicker::NextDeadline() const
{
    std::optional<std::chrono::steady_clock::time_point> earliest;
    if (m_pastePhase != PastePhase::Idle)
        earliest = m_pasteDeadline;
    if (m_hasStatusDeadline)
        earliest = earliest ? std::min(*earliest, m_statusUntil) : m_statusUntil;
    return earliest;
}

void EmojiPicker::Tick()
{
    auto now = std::chrono::steady_clock::now();
    if (m_pastePhase != PastePhase::Idle && now >= m_pasteDeadline)
    {
        if (m_pastePhase == PastePhase::ServingPaste)
        {
            if (!m_pasteServed)
                ExplainInsertion("The application did not request paste");
            RestoreClipboard();
        }
        else
        {
            auto* d = m_connection.GetDisplay();
            XGrabServer(d);
            if (XGetSelectionOwner(d, m_clipboardAtom) == m_clipWindow)
                XSetSelectionOwner(d, m_clipboardAtom, None, CurrentTime);
            XUngrabServer(d);
            XFlush(d);
            m_pendingPastes.clear();
            ExplainInsertion("Clipboard service unavailable");
            FinishPaste();
        }
    }

    if (m_hasStatusDeadline && now >= m_statusUntil)
    {
        m_hasStatusDeadline = false;
        m_status.clear();
        if (m_open) Redraw();
    }
}

} // namespace Kohiko
