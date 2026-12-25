#include "EmojiPicker.h"

#include "AtomicFile.h"
#include "Config.h"
#include "Logger.h"
#include "XConnection.h"
#include "Xdg.h"

#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <cairo-xlib.h>
#include <pango/pangocairo.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <limits>
#include <sstream>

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

bool IsAsciiOnly(const std::string& text)
{
    return std::all_of(text.begin(), text.end(), [](unsigned char c) { return c < 128; });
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
    DestroyBackBuffer();
    Display* display = m_connection.GetDisplay();
    if (display)
    {
        if (m_xic) XDestroyIC(m_xic);
        if (m_xim) XCloseIM(m_xim);
        if (m_gc) XFreeGC(display, m_gc);
        if (m_window) XDestroyWindow(display, m_window);
        if (m_clipWindow) XDestroyWindow(display, m_clipWindow);
    }
    if (m_uiFont) pango_font_description_free(m_uiFont);
    if (m_smallFont) pango_font_description_free(m_smallFont);
    if (m_emojiFont) pango_font_description_free(m_emojiFont);
}

void EmojiPicker::ClearGlyphCache()
{
    for (auto& entry : m_glyphLru)
        if (entry.surface) cairo_surface_destroy(entry.surface);
    m_glyphLru.clear();
    m_glyphMap.clear();
}

void EmojiPicker::DestroyBackBuffer()
{
    if (m_surface)
    {
        cairo_surface_destroy(m_surface);
        m_surface = nullptr;
    }
    Display* d = m_connection.GetDisplay();
    if (d && m_frame)
    {
        XFreePixmap(d, m_frame);
        m_frame = 0;
    }
    m_frameW = 0;
    m_frameH = 0;
    m_frameValid = false;
}

void EmojiPicker::EnsureBackBuffer()
{
    Display* d = m_connection.GetDisplay();
    if (!d || !m_window) return;
    int w = std::max(1, m_geometry.width);
    int h = std::max(1, m_geometry.height);
    if (m_frame && m_surface && m_frameW == w && m_frameH == h)
        return;

    DestroyBackBuffer();
    int screen = m_connection.Screen();
    m_frame = XCreatePixmap(d, m_window, static_cast<unsigned int>(w), static_cast<unsigned int>(h),
                            DefaultDepth(d, screen));
    if (!m_frame)
        return;
    m_surface = cairo_xlib_surface_create(d, m_frame, DefaultVisual(d, screen), w, h);
    m_frameW = w;
    m_frameH = h;
    m_frameValid = false;
}

void EmojiPicker::Present()
{
    Display* d = m_connection.GetDisplay();
    if (!d || !m_window || !m_frame || !m_gc || !m_frameValid) return;
    XCopyArea(d, m_frame, m_window, m_gc, 0, 0,
              static_cast<unsigned int>(m_frameW), static_cast<unsigned int>(m_frameH), 0, 0);
    XFlush(d);
}

void EmojiPicker::Configure(const Config& config)
{
    if (m_geometryPath.empty())
        m_geometryPath = (Xdg::DataDir() / "emoji_geometry").string();

    if (!m_positionLoaded)
    {
        LoadPosition();
        m_positionLoaded = true;
    }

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
        m_frameValid = false;
        if (m_open)
            Redraw(true);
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
        m_textAtom = XInternAtom(d, "TEXT", False);
        m_timestampAtom = XInternAtom(d, "TIMESTAMP", False);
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
    }

    if (m_window) return;

    XSetWindowAttributes attrs{};
    attrs.override_redirect = True;
    attrs.background_pixel = m_theme.background;
    attrs.border_pixel = m_theme.border;
    attrs.event_mask = ExposureMask | StructureNotifyMask | KeyPressMask | KeyReleaseMask |
                       ButtonPressMask | PointerMotionMask | LeaveWindowMask | EnterWindowMask;

    m_window = XCreateWindow(
        d,
        m_connection.Root(),
        m_geometry.x, m_geometry.y,
        static_cast<unsigned int>(std::max(1, m_geometry.width)),
        static_cast<unsigned int>(std::max(1, m_geometry.height)),
        kBorderWidth,
        DefaultDepth(d, screen),
        InputOutput,
        DefaultVisual(d, screen),
        CWOverrideRedirect | CWBackPixel | CWBorderPixel | CWEventMask,
        &attrs);

    m_gc = XCreateGC(d, m_window, 0, nullptr);
    XSetGraphicsExposures(d, m_gc, False);
    EnsureBackBuffer();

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

Rect EmojiPicker::PlaceTopRight(const Rect& monitorWorkArea, int width, int height)
{
    const int margin = std::clamp(std::min(monitorWorkArea.width, monitorWorkArea.height) / 4, 0, 10);
    const int borderTotal = 2 * kBorderWidth;
    width = std::clamp(width, 1, std::max(1, monitorWorkArea.width - 2 * margin - borderTotal));
    height = std::clamp(height, 1, std::max(1, monitorWorkArea.height - 2 * margin - borderTotal));

    const int minX = monitorWorkArea.x + margin;
    const int maxX = std::max(minX, monitorWorkArea.Right() - width - borderTotal - margin);
    const int minY = monitorWorkArea.y + margin;
    const int maxY = std::max(minY, monitorWorkArea.Bottom() - height - borderTotal - margin);

    const int x = std::clamp(monitorWorkArea.Right() - width - borderTotal - margin, minX, maxX);
    const int y = std::clamp(monitorWorkArea.y + margin, minY, maxY);
    return {x, y, width, height};
}

void EmojiPicker::SetGeometryPath(const std::string& path)
{
    m_geometryPath = path;
    m_positionLoaded = false;
    m_hasSavedPosition = false;
    m_monitorName.clear();
}

void EmojiPicker::LoadPosition()
{
    if (m_geometryPath.empty()) return;
    std::ifstream in(m_geometryPath);
    if (!in) return;
    std::string line;
    if (!std::getline(in, line)) return;
    std::istringstream iss(line);
    long long x = 0, y = 0;
    std::string mon;
    if (!(iss >> x >> y))
        return;
    if (std::abs(x) > 100000 || std::abs(y) > 100000)
        return;
    if (iss >> mon && mon != "-")
        m_monitorName = mon;
    else
        m_monitorName.clear();
    m_geometry.x = static_cast<int>(x);
    m_geometry.y = static_cast<int>(y);
    m_geometry.width = kWidth;
    m_geometry.height = kHeight;
    m_hasSavedPosition = true;
}

void EmojiPicker::SavePosition()
{
    if (m_geometryPath.empty() || !m_hasSavedPosition) return;
    std::string name = m_monitorName.empty() ? "-" : m_monitorName;
    std::string data =
        std::to_string(m_geometry.x) + " " +
        std::to_string(m_geometry.y) + " " +
        name + "\n";
    if (!AtomicWrite(m_geometryPath, data))
        Logger::Warning("Could not save Emoji Picker position");
}

void EmojiPicker::EnsureVisible(const std::vector<std::pair<std::string, Rect>>& monitors,
                                const std::string& fallbackName, const Rect& fallbackWorkArea)
{
    if (m_geometryPath.empty())
        m_geometryPath = (Xdg::DataDir() / "emoji_geometry").string();
    if (!m_positionLoaded)
    {
        LoadPosition();
        m_positionLoaded = true;
    }

    Rect next = m_geometry;
    std::string nextMon = m_monitorName;

    if (!m_hasSavedPosition)
    {
        next = PlaceTopRight(fallbackWorkArea);
        nextMon = fallbackName;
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
            Point center(m_geometry.x + kWidth / 2, m_geometry.y + kHeight / 2);
            for (const auto& m : monitors)
            {
                if (m.second.Contains(center))
                {
                    target = &m;
                    break;
                }
            }
        }

        if (target)
        {
            const Rect& area = target->second;
            const int borderTotal = 2 * kBorderWidth;
            next.width = std::clamp(kWidth, 1, std::max(1, area.width - borderTotal));
            next.height = std::clamp(kHeight, 1, std::max(1, area.height - borderTotal));
            next = next.ClampedTo(area, kBorderWidth);
            nextMon = target->first;
        }
        else
        {
            // Saved monitor disconnected or position fell off all outputs:
            // recover cleanly to the active monitor's top-right work area.
            next = PlaceTopRight(fallbackWorkArea);
            nextMon = fallbackName;
        }
    }

    const bool resized = (next.width != m_geometry.width || next.height != m_geometry.height);
    const bool moved = (next.x != m_geometry.x || next.y != m_geometry.y);
    m_geometry = next;
    m_monitorName = nextMon;

    if (m_window && (moved || resized))
    {
        m_connection.MoveResizeWindow(m_window, m_geometry);
        if (resized)
        {
            EnsureBackBuffer();
            if (m_open)
                Redraw(true);
        }
    }
}

void EmojiPicker::SetPosition(const Point& topLeft, const std::string& monitorName, bool persist)
{
    m_geometry.x = topLeft.x;
    m_geometry.y = topLeft.y;
    if (!monitorName.empty())
        m_monitorName = monitorName;
    m_hasSavedPosition = true;

    if (m_window)
        m_connection.MoveResizeWindow(m_window, m_geometry);
    if (persist)
        SavePosition();
}

void EmojiPicker::Open()
{
    m_catalog.EnsureLoaded();
    EnsureWindow();
    if (!m_window) return;

    if (m_open)
    {
        Raise();
        return;
    }

    m_keyboardFocused = true;
    m_searchFocused = false;
    m_hoverCategory = -1;
    m_hoverCell = -1;
    m_query.clear();
    m_searchEdit.Reset(0);
    // Evaluate after EnsureLoaded() has normalized & deduplicated emoji_recent.
    m_category = (m_catalog.RecentTexts().size() >= kRecentDefaultThreshold)
        ? static_cast<int>(EmojiCategory::Recent)
        : static_cast<int>(EmojiCategory::SmileysPeople);
    RebuildItems();
    RebuildLayout();

    Display* d = m_connection.GetDisplay();
    XSetWindowBackground(d, m_window, m_theme.background);
    XSetWindowBorder(d, m_window, m_theme.border);
    m_connection.MoveResizeWindow(m_window, m_geometry);
    EnsureBackBuffer();

    m_open = true;
    // Compose the complete frame off-screen BEFORE mapping so the popup never
    // flashes blank or partially drawn on first presentation.
    Redraw(/*present=*/false);
    m_connection.MapWindow(m_window);
    m_connection.Raise(m_window);
    Present();
}

void EmojiPicker::Close()
{
    if (!m_open) return;
    m_open = false;
    m_keyboardFocused = false;
    m_searchFocused = false;
    m_hoverCategory = -1;
    m_hoverCell = -1;
    m_searchClip.Cancel();
    if (m_xic) XUnsetICFocus(m_xic);
    if (m_window) m_connection.UnmapWindow(m_window);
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
    if (focused)
        m_keyboardFocused = true;
    if (m_xic)
    {
        if (focused) XSetICFocus(m_xic);
        else XUnsetICFocus(m_xic);
    }
    if (m_open) Redraw(true);
}

void EmojiPicker::SetKeyboardFocused(bool focused)
{
    if (m_keyboardFocused == focused && (focused || !m_searchFocused))
        return;
    m_keyboardFocused = focused;
    if (!focused)
    {
        m_searchFocused = false;
        if (m_xic) XUnsetICFocus(m_xic);
    }
    if (m_open) Redraw(true);
}

int EmojiPicker::MeasureTextPx(const std::string& text, int fontPx)
{
    if (text.empty()) return 0;
    cairo_surface_t* scratch = nullptr;
    cairo_surface_t* target = m_surface;
    if (!target)
    {
        scratch = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
        target = scratch;
    }
    cairo_t* cr = cairo_create(target);
    PangoLayout* layout = pango_cairo_create_layout(cr);
    auto* desc = MakePangoFont(m_fontSpec.empty() ? "Noto Sans, sans-serif" : m_fontSpec, fontPx);
    pango_layout_set_font_description(layout, desc);
    pango_layout_set_text(layout, text.data(), static_cast<int>(text.size()));
    int w = 0, h = 0;
    pango_layout_get_pixel_size(layout, &w, &h);
    pango_font_description_free(desc);
    g_object_unref(layout);
    cairo_destroy(cr);
    if (scratch) cairo_surface_destroy(scratch);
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
        m_selectedCell = -1;
        m_scrollY = 0;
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
    }
    else
    {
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

    m_selectedCell = m_cells.empty() ? -1 : 0;
    m_scrollY = 0;
}

void EmojiPicker::EnsureSelectedVisible()
{
    if (m_selectedCell < 0 || m_selectedCell >= static_cast<int>(m_cells.size()))
        return;
    const Rect& r = m_cells[static_cast<size_t>(m_selectedCell)].rect;
    int maxScroll = std::max(0, m_contentHeight - kGridH);
    if (r.y < m_scrollY)
        m_scrollY = r.y;
    else if (r.Bottom() > m_scrollY + kGridH)
        m_scrollY = r.Bottom() - kGridH;
    m_scrollY = std::clamp(m_scrollY, 0, maxScroll);
}

bool EmojiPicker::FindCellRowCol(int cellIndex, size_t& outRow, size_t& outCol) const
{
    if (cellIndex < 0 || cellIndex >= static_cast<int>(m_cells.size()))
        return false;
    const size_t target = static_cast<size_t>(cellIndex);
    for (size_t r = 0; r < m_rows.size(); ++r)
    {
        for (size_t c = 0; c < m_rows[r].size(); ++c)
        {
            if (m_rows[r][c] == target)
            {
                outRow = r;
                outCol = c;
                return true;
            }
        }
    }
    return false;
}

int EmojiPicker::FindClosestInRow(size_t row, int targetCenterX) const
{
    if (row >= m_rows.size() || m_rows[row].empty())
        return -1;
    int bestCell = static_cast<int>(m_rows[row][0]);
    int bestDist = std::numeric_limits<int>::max();
    for (size_t cellIdx : m_rows[row])
    {
        int dist = std::abs(m_cells[cellIdx].rect.CenterX() - targetCenterX);
        if (dist < bestDist)
        {
            bestDist = dist;
            bestCell = static_cast<int>(cellIdx);
        }
    }
    return bestCell;
}

bool EmojiPicker::CopyItem(const EmojiItem& item)
{
    const bool copied = CopyToClipboard(item.text);
    if (copied)
    {
        m_catalog.RecordRecent(item.text);
        m_lastCopied = item.text;
        m_lastAction = "copied";
        if (m_onCopied)
        {
            const bool isKaomoji = item.category == static_cast<int>(EmojiCategory::Kaomoji);
            const bool isEmoji = item.category >= 1 && item.category <= 8;
            std::shared_ptr<cairo_surface_t> badge;
            if (!isKaomoji)
                badge = RenderBadgeSurface(item.text, isEmoji);
            m_onCopied(item.text, item.enName, item.category, std::move(badge));
        }
    }
    else
    {
        m_lastAction = "copy_failed";
    }
    return copied;
}

void EmojiPicker::ActivateCell(int cellIndex)
{
    if (cellIndex < 0 || cellIndex >= static_cast<int>(m_cells.size()))
        return;
    const size_t itemIdx = m_cells[static_cast<size_t>(cellIndex)].itemIndex;
    if (itemIdx >= m_displayItems.size())
        return;
    const EmojiItem item = m_displayItems[itemIdx];
    CopyItem(item);
    if (m_onCloseRequest)
        m_onCloseRequest();
    else
        Close();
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

void EmojiPicker::Redraw(bool present)
{
    if (!m_open || !m_window) return;
    EnsureBackBuffer();
    if (!m_surface || !m_frame) return;

    cairo_t* cr = cairo_create(m_surface);
    cairo_scale(cr, double(m_frameW) / kWidth, double(m_frameH) / kHeight);
    SetRgb(cr, m_theme.background);
    cairo_paint(cr);

    // Subtle outer frame inset line for light/dark theme separation.
    RoundRect(cr, 0.5, 0.5, kWidth - 1, kHeight - 1, 6);
    SetRgb(cr, m_theme.border);
    cairo_set_line_width(cr, 1.0);
    cairo_stroke(cr);

    // 1. Compact search field (accent border when explicitly focused).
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
            const bool isSelected = static_cast<int>(idx) == m_selectedCell;
            const bool isHovered = static_cast<int>(idx) == m_hoverCell;
            if (isSelected)
            {
                RoundRect(cr, sx + 0.75, sy + 0.75, cell.rect.width - 1.5, cell.rect.height - 1.5, 6);
                SetRgb(cr, m_theme.surfaceActive);
                cairo_fill_preserve(cr);
                SetRgb(cr, m_theme.accent);
                cairo_set_line_width(cr, m_keyboardFocused && !m_searchFocused ? 1.5 : 1.0);
                cairo_stroke(cr);
            }
            else if (isHovered)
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

    std::string footer = "Enter copy · Esc close";
    if (m_hoverCell >= 0 && m_hoverCell < static_cast<int>(m_cells.size()))
        footer = m_displayItems[m_cells[static_cast<size_t>(m_hoverCell)].itemIndex].enName;
    else if (m_hoverCategory >= 0 && m_hoverCategory < catCount)
        footer = cats[m_hoverCategory].tooltip;
    else if (m_selectedCell >= 0 && m_selectedCell < static_cast<int>(m_cells.size()))
        footer = m_displayItems[m_cells[static_cast<size_t>(m_selectedCell)].itemIndex].enName;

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
    m_frameValid = true;
    if (present)
        Present();
}

void EmojiPicker::HandleExpose()
{
    if (!m_open) return;
    if (m_frameValid && m_frame)
        Present();
    else
        Redraw(true);
}

bool EmojiPicker::HandleKeyPress(const XKeyEvent& event)
{
    if (!m_open || !m_keyboardFocused) return false;
    auto key = EditKey::Lookup(m_xic, event);
    if (key.sym == XK_Escape) return false; // handled by WindowManager global Escape path

    if (m_searchFocused)
    {
        if (key.sym == XK_Down)
        {
            if (!m_cells.empty())
            {
                if (m_selectedCell < 0 || m_selectedCell >= static_cast<int>(m_cells.size()))
                    m_selectedCell = 0;
                SetSearchFocused(false);
                EnsureSelectedVisible();
                Redraw(true);
            }
            return true;
        }
        if (key.sym == XK_Up)
            return true;
        if (key.sym == XK_Return || key.sym == XK_KP_Enter)
        {
            if (m_selectedCell >= 0 && m_selectedCell < static_cast<int>(m_cells.size()))
                ActivateCell(m_selectedCell);
            return true;
        }
        bool changed = m_searchEdit.Key(m_query, key, event, m_searchClip);
        if (changed)
        {
            RebuildItems();
            RebuildLayout();
        }
        Redraw(true);
        return true;
    }

    // Grid keyboard navigation mode.
    if (key.sym == XK_Return || key.sym == XK_KP_Enter)
    {
        if (m_selectedCell >= 0 && m_selectedCell < static_cast<int>(m_cells.size()))
            ActivateCell(m_selectedCell);
        return true;
    }

    const int count = static_cast<int>(m_cells.size());
    if (key.sym == XK_Left)
    {
        if (count > 0)
        {
            int next = (m_selectedCell < 0) ? 0 : std::max(0, m_selectedCell - 1);
            if (next != m_selectedCell)
            {
                m_selectedCell = next;
                EnsureSelectedVisible();
                Redraw(true);
            }
        }
        return true;
    }
    if (key.sym == XK_Right)
    {
        if (count > 0)
        {
            int next = (m_selectedCell < 0) ? 0 : std::min(count - 1, m_selectedCell + 1);
            if (next != m_selectedCell)
            {
                m_selectedCell = next;
                EnsureSelectedVisible();
                Redraw(true);
            }
        }
        return true;
    }
    if (key.sym == XK_Up)
    {
        size_t row = 0, col = 0;
        if (count == 0 || !FindCellRowCol(m_selectedCell, row, col) || row == 0)
        {
            SetSearchFocused(true);
            return true;
        }
        int cx = m_cells[static_cast<size_t>(m_selectedCell)].rect.CenterX();
        int next = FindClosestInRow(row - 1, cx);
        if (next >= 0 && next != m_selectedCell)
        {
            m_selectedCell = next;
            EnsureSelectedVisible();
            Redraw(true);
        }
        return true;
    }
    if (key.sym == XK_Down)
    {
        size_t row = 0, col = 0;
        if (count > 0 && FindCellRowCol(m_selectedCell, row, col) && row + 1 < m_rows.size())
        {
            int cx = m_cells[static_cast<size_t>(m_selectedCell)].rect.CenterX();
            int next = FindClosestInRow(row + 1, cx);
            if (next >= 0 && next != m_selectedCell)
            {
                m_selectedCell = next;
                EnsureSelectedVisible();
                Redraw(true);
            }
        }
        return true;
    }
    if (key.sym == XK_Home)
    {
        if (count > 0 && m_selectedCell != 0)
        {
            m_selectedCell = 0;
            EnsureSelectedVisible();
            Redraw(true);
        }
        return true;
    }
    if (key.sym == XK_End)
    {
        if (count > 0 && m_selectedCell != count - 1)
        {
            m_selectedCell = count - 1;
            EnsureSelectedVisible();
            Redraw(true);
        }
        return true;
    }
    if (key.sym == XK_Prior || key.sym == XK_Next)
    {
        size_t row = 0, col = 0;
        if (count > 0 && FindCellRowCol(m_selectedCell, row, col))
        {
            int stepRows = std::max(1, kGridH / (kEmojiCellH + 4));
            size_t targetRow = (key.sym == XK_Prior)
                ? (row > static_cast<size_t>(stepRows) ? row - static_cast<size_t>(stepRows) : 0)
                : std::min(m_rows.size() - 1, row + static_cast<size_t>(stepRows));
            int cx = m_cells[static_cast<size_t>(m_selectedCell)].rect.CenterX();
            int next = FindClosestInRow(targetRow, cx);
            if (next >= 0 && next != m_selectedCell)
            {
                m_selectedCell = next;
                EnsureSelectedVisible();
                Redraw(true);
            }
        }
        return true;
    }

    // Consume non-global keys while the picker holds keyboard focus so nothing
    // leaks into the underlying application.
    return true;
}

bool EmojiPicker::HandleEvent(const XEvent& event)
{
    // Standard CLIPBOARD serving persists after Close() until SelectionClear.
    if (m_clipWindow && event.type == SelectionRequest &&
        event.xselectionrequest.owner == m_clipWindow &&
        event.xselectionrequest.selection == m_clipboardAtom)
    {
        ReplySelectionRequest(event.xselectionrequest);
        return true;
    }
    if (m_clipWindow && event.type == SelectionClear &&
        event.xselectionclear.window == m_clipWindow &&
        event.xselectionclear.selection == m_clipboardAtom)
    {
        m_ownsClipboard = false;
        return true;
    }

    std::string searchPaste;
    if (m_open && m_searchClip.Handle(event, m_window, searchPaste))
    {
        if (event.type == SelectionNotify && !searchPaste.empty() && m_searchEdit.Insert(m_query, searchPaste))
        {
            RebuildItems();
            RebuildLayout();
            Redraw(true);
        }
        return true;
    }

    if (!m_open || !m_window || event.xany.window != m_window)
        return false;

    if (event.type == ConfigureNotify)
    {
        if (event.xconfigure.width > 0 && event.xconfigure.height > 0 &&
            (event.xconfigure.width != m_frameW || event.xconfigure.height != m_frameH))
        {
            m_geometry.width = event.xconfigure.width;
            m_geometry.height = event.xconfigure.height;
            EnsureBackBuffer();
            Redraw(true);
        }
        return true;
    }
    if (event.type == Expose)
    {
        if (event.xexpose.count == 0)
            HandleExpose();
        return true;
    }
    if (event.type == LeaveNotify)
    {
        if (m_hoverCategory != -1 || m_hoverCell != -1)
        {
            m_hoverCategory = -1;
            m_hoverCell = -1;
            Redraw(true);
        }
        return true;
    }
    if (event.type == MotionNotify)
    {
        // Coalesce burst pointer motion events so hover sweeps redraw only
        // for the latest cursor position instead of falling behind.
        XEvent latest = event;
        Display* d = m_connection.GetDisplay();
        while (d && XCheckTypedWindowEvent(d, m_window, MotionNotify, &latest))
        {
        }
        int x = latest.xmotion.x * kWidth / std::max(1, m_geometry.width);
        int y = latest.xmotion.y * kHeight / std::max(1, m_geometry.height);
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
            Redraw(true);
        }
        return true;
    }
    if (event.type == ButtonPress)
    {
        int x = event.xbutton.x * kWidth / std::max(1, m_geometry.width);
        int y = event.xbutton.y * kHeight / std::max(1, m_geometry.height);
        if (event.xbutton.button == Button4 || event.xbutton.button == Button5)
        {
            int maxScroll = std::max(0, m_contentHeight - kGridH);
            int delta = event.xbutton.button == Button4 ? -kWheelStep : kWheelStep;
            int next = std::clamp(m_scrollY + delta, 0, maxScroll);
            if (next != m_scrollY)
            {
                m_scrollY = next;
                Redraw(true);
            }
            return true;
        }
        if (event.xbutton.button != Button1)
            return true;

        // Reclaim keyboard focus if the user clicked outside earlier.
        if (!m_keyboardFocused)
        {
            m_keyboardFocused = true;
            if (m_onFocusRequest) m_onFocusRequest();
        }

        // 1. Search field click focuses search input & keeps picker open.
        Rect searchRect{kPad, kSearchY, kWidth - 2 * kPad, kSearchH};
        if (searchRect.Contains({x, y}))
        {
            SetSearchFocused(true);
            if (m_onFocusRequest) m_onFocusRequest();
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
            SetSearchFocused(false);
            RebuildItems();
            RebuildLayout();
            Redraw(true);
            return true;
        }

        // 3. Grid item click copies exact Unicode sequence, updates MRU & closes.
        if (y >= kGridY && y < kGridY + kGridH && x >= kPad && x < kPad + kGridW)
        {
            int gx = x - kPad;
            int gy = y - kGridY + m_scrollY;
            for (size_t i = 0; i < m_cells.size(); ++i)
            {
                if (m_cells[i].rect.Contains({gx, gy}))
                {
                    m_selectedCell = static_cast<int>(i);
                    ActivateCell(static_cast<int>(i));
                    return true;
                }
            }
        }
        return true;
    }
    return false;
}

bool EmojiPicker::CopyToClipboard(const std::string& utf8)
{
    Display* d = m_connection.GetDisplay();
    if (!d || !m_clipWindow || utf8.empty())
        return false;
    m_copiedText = utf8;
    XSetSelectionOwner(d, m_clipboardAtom, m_clipWindow, CurrentTime);
    m_ownsClipboard = (XGetSelectionOwner(d, m_clipboardAtom) == m_clipWindow);
    XFlush(d);
    return m_ownsClipboard;
}

std::shared_ptr<cairo_surface_t> EmojiPicker::RenderBadgeSurface(const std::string& text, bool isEmoji) const
{
    if (text.empty())
        return {};
    constexpr int kBadgeSize = 24;
    cairo_surface_t* raw = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, kBadgeSize, kBadgeSize);
    if (!raw || cairo_surface_status(raw) != CAIRO_STATUS_SUCCESS)
    {
        if (raw) cairo_surface_destroy(raw);
        return {};
    }
    cairo_t* cr = cairo_create(raw);
    cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
    cairo_paint(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

    PangoLayout* layout = pango_cairo_create_layout(cr);
    const std::string baseFont = m_fontSpec.empty() ? "Noto Sans, sans-serif" : m_fontSpec;
    PangoFontDescription* desc = isEmoji
        ? MakePangoFont("Noto Color Emoji, " + baseFont, 18)
        : MakePangoFont(baseFont, 16);
    pango_layout_set_font_description(layout, desc);
    pango_layout_set_text(layout, text.data(), static_cast<int>(text.size()));
    pango_layout_set_width(layout, kBadgeSize * PANGO_SCALE);
    pango_layout_set_alignment(layout, PANGO_ALIGN_CENTER);

    int lw = 0, lh = 0;
    pango_layout_get_pixel_size(layout, &lw, &lh);
    cairo_move_to(cr, 0.0, std::max(0.0, (kBadgeSize - lh) * 0.5));
    SetRgb(cr, m_theme.foreground);
    pango_cairo_show_layout(cr, layout);

    pango_font_description_free(desc);
    g_object_unref(layout);
    cairo_destroy(cr);
    cairo_surface_flush(raw);
    return std::shared_ptr<cairo_surface_t>(raw, cairo_surface_destroy);
}

bool EmojiPicker::ReplySelectionRequest(const XSelectionRequestEvent& req)
{
    Display* d = m_connection.GetDisplay();
    if (!d) return false;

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
    if (!m_ownsClipboard || m_copiedText.empty())
    {
        a.property = None;
    }
    else if (req.target == m_targetsAtom)
    {
        Atom supported[7];
        int count = 0;
        supported[count++] = m_targetsAtom;
        supported[count++] = m_timestampAtom;
        supported[count++] = m_utf8Atom;
        supported[count++] = m_plainUtf8Atom;
        supported[count++] = m_plainAtom;
        supported[count++] = m_textAtom;
        if (IsAsciiOnly(m_copiedText))
            supported[count++] = XA_STRING;
        XChangeProperty(d, a.requestor, a.property, XA_ATOM, 32, PropModeReplace,
                        reinterpret_cast<unsigned char*>(supported), count);
    }
    else if (req.target == m_timestampAtom)
    {
        Time ts = CurrentTime;
        XChangeProperty(d, a.requestor, a.property, XA_INTEGER, 32, PropModeReplace,
                        reinterpret_cast<unsigned char*>(&ts), 1);
    }
    else if (req.target == m_utf8Atom || req.target == m_plainUtf8Atom ||
             req.target == m_plainAtom || req.target == m_textAtom ||
             (req.target == XA_STRING && IsAsciiOnly(m_copiedText)))
    {
        Atom type = (req.target == m_textAtom) ? m_utf8Atom : req.target;
        XChangeProperty(d, a.requestor, a.property, type, 8, PropModeReplace,
                        reinterpret_cast<const unsigned char*>(m_copiedText.data()),
                        static_cast<int>(m_copiedText.size()));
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

} // namespace Kohiko
