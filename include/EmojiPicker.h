#pragma once

#include "EmojiData.h"
#include "TextEdit.h"
#include "Types.h"
#include "UiTheme.h"

#include <X11/Xlib.h>

#include <functional>
#include <list>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

typedef struct _cairo_surface cairo_surface_t;
typedef struct _PangoFontDescription PangoFontDescription;

namespace Kohiko
{

class Config;
class XConnection;

// Native, lazily-initialized X11 Emoji, Kaomoji & Symbol picker (Super+H).
// Single override-redirect utility popup double-buffered to an off-screen
// Pixmap, following the active Kohiko UiTheme (light/dark/custom), placed
// top-right by default with persistent user-dragged position, full keyboard
// navigation, and copy-and-close CLIPBOARD semantics.
class EmojiPicker
{
public:
    static constexpr int kWidth = 396;
    static constexpr int kHeight = 356;
    static constexpr int kBorderWidth = 1;
    static constexpr size_t kRecentDefaultThreshold = 5;

    explicit EmojiPicker(XConnection& connection);
    ~EmojiPicker();

    EmojiPicker(const EmojiPicker&) = delete;
    EmojiPicker& operator=(const EmojiPicker&) = delete;

    void Configure(const Config& config);

    // Lazily loads emoji.tsv and creates the off-screen buffer & window on
    // first Open(). Caller manages WM-level keyboard focus & Escape grab.
    void Open();
    void Close();
    void Raise();

    bool IsOpen() const { return m_open; }
    bool IsSearchFocused() const { return m_searchFocused; }
    bool HasKeyboardFocus() const { return m_keyboardFocused; }
    void SetSearchFocused(bool focused);
    void SetKeyboardFocused(bool focused);

    ::Window WindowId() const { return m_window; }
    const Rect& Geometry() const { return m_geometry; }
    const std::string& MonitorName() const { return m_monitorName; }
    bool HasSavedPosition() const { return m_hasSavedPosition; }

    int Category() const { return m_category; }
    const std::string& Query() const { return m_query; }
    size_t VisibleCount() const { return m_displayItems.size(); }
    size_t TotalCount() const { return m_catalog.Size(); }
    size_t RowCount() const { return m_rows.size(); }
    int LastGridCols() const { return m_maxColsInView; }
    int SelectedIndex() const { return m_selectedCell; }
    int ScrollY() const { return m_scrollY; }
    size_t RecentCount() const { return m_catalog.RecentTexts().size(); }
    const std::string& LastAction() const { return m_lastAction; }
    const std::string& LastCopied() const { return m_lastCopied; }
    bool OwnsClipboard() const { return m_ownsClipboard; }

    void SetOnCloseRequest(std::function<void()> cb) { m_onCloseRequest = std::move(cb); }
    void SetOnFocusRequest(std::function<void()> cb) { m_onFocusRequest = std::move(cb); }
    void SetOnCopied(std::function<void(const std::string& text,
                                        const std::string& label,
                                        int category,
                                        std::shared_ptr<cairo_surface_t> badge)> cb)
    {
        m_onCopied = std::move(cb);
    }

    // Handles Expose, ConfigureNotify, ButtonPress, MotionNotify, LeaveNotify,
    // and CLIPBOARD Selection* events (including after Close() until SelectionClear).
    bool HandleEvent(const XEvent& event);
    bool HandleKeyPress(const XKeyEvent& event);
    void HandleExpose();

    // Persistent position management (reuses Notepad's geometry conventions).
    void EnsureVisible(const std::vector<std::pair<std::string, Rect>>& monitors,
                       const std::string& fallbackName, const Rect& fallbackWorkArea);
    void SetPosition(const Point& topLeft, const std::string& monitorName, bool persist);
    void SetGeometryPath(const std::string& path);

    // Copies an item to CLIPBOARD, updates MRU history, and invokes m_onCopied
    // only on confirmed selection ownership. Does not close the picker.
    bool CopyItem(const EmojiItem& item);

    // Pure geometry helper exposed for unit tests.
    static Rect PlaceTopRight(const Rect& monitorWorkArea, int width = kWidth, int height = kHeight);

private:
    struct GridCell
    {
        size_t itemIndex = 0; // index into m_displayItems
        Rect rect;            // relative to grid viewport (x:0..gridW, y:0..contentH)
    };

    struct CachedGlyph
    {
        std::string key;
        cairo_surface_t* surface = nullptr;
        int w = 0;
        int h = 0;
    };

    void EnsureWindow();
    void EnsureBackBuffer();
    void DestroyBackBuffer();
    void Present();
    void ClearGlyphCache();
    cairo_surface_t* GetCellSurface(const std::string& text, int maxW, int maxH, int fontPx, bool emojiFont);
    void RebuildItems();
    void RebuildLayout();
    void EnsureSelectedVisible();
    bool FindCellRowCol(int cellIndex, size_t& outRow, size_t& outCol) const;
    int FindClosestInRow(size_t row, int targetCenterX) const;
    void ActivateCell(int cellIndex);
    int MeasureTextPx(const std::string& text, int fontPx);
    void Redraw(bool present = true);

    bool CopyToClipboard(const std::string& utf8);
    std::shared_ptr<cairo_surface_t> RenderBadgeSurface(const std::string& text, bool isEmoji) const;
    bool ReplySelectionRequest(const XSelectionRequestEvent& req);
    void LoadPosition();
    void SavePosition();

private:
    XConnection& m_connection;
    UiTheme m_theme;
    std::string m_fontSpec;
    PangoFontDescription* m_uiFont = nullptr;
    PangoFontDescription* m_smallFont = nullptr;
    PangoFontDescription* m_emojiFont = nullptr;

    ::Window m_window = 0;
    ::Window m_clipWindow = 0;
    Pixmap m_frame = 0;
    GC m_gc = nullptr;
    cairo_surface_t* m_surface = nullptr;
    int m_frameW = 0;
    int m_frameH = 0;
    bool m_frameValid = false;

    XIM m_xim = nullptr;
    XIC m_xic = nullptr;

    Atom m_clipboardAtom = None;
    Atom m_utf8Atom = None;
    Atom m_targetsAtom = None;
    Atom m_plainAtom = None;
    Atom m_plainUtf8Atom = None;
    Atom m_textAtom = None;
    Atom m_timestampAtom = None;

    Rect m_geometry{0, 0, kWidth, kHeight};
    std::string m_monitorName;
    std::string m_geometryPath;
    bool m_positionLoaded = false;
    bool m_hasSavedPosition = false;

    bool m_open = false;
    bool m_keyboardFocused = false;
    bool m_searchFocused = false;

    int m_category = static_cast<int>(EmojiCategory::SmileysPeople);
    int m_hoverCategory = -1;
    int m_hoverCell = -1;
    int m_selectedCell = -1;
    std::string m_query;
    TextEdit m_searchEdit;
    EditClipboard m_searchClip;
    int m_scrollY = 0;
    int m_contentHeight = 0;
    int m_maxColsInView = 8;

    EmojiCatalog m_catalog;
    std::vector<EmojiItem> m_displayItems;
    std::vector<std::vector<size_t>> m_rows;
    std::vector<GridCell> m_cells;

    // Bounded LRU cache (max 256 surfaces) for fast scrolling & low RAM.
    static constexpr size_t kMaxGlyphCache = 256;
    std::list<CachedGlyph> m_glyphLru;
    std::unordered_map<std::string, std::list<CachedGlyph>::iterator> m_glyphMap;

    std::function<void()> m_onCloseRequest;
    std::function<void()> m_onFocusRequest;
    std::function<void(const std::string&, const std::string&, int, std::shared_ptr<cairo_surface_t>)> m_onCopied;

    std::string m_copiedText;
    std::string m_lastCopied;
    bool m_ownsClipboard = false;
    std::string m_lastAction = "idle";
};

} // namespace Kohiko
