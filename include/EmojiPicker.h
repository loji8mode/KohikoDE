#pragma once

#include "EmojiData.h"
#include "TextEdit.h"
#include "Types.h"
#include "UiTheme.h"

#include <X11/Xlib.h>

#include <chrono>
#include <cstdint>
#include <functional>
#include <deque>
#include <list>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

typedef struct _cairo_surface cairo_surface_t;
typedef struct _PangoFontDescription PangoFontDescription;

namespace Kohiko
{

class Config;
class XConnection;

// Native, lazily-initialized X11 Emoji, Kaomoji & Symbol picker (Super+H).
// Single override-redirect popup positioned near the pointer, following the
// active Kohiko UiTheme (light/dark/custom), staying open until Escape.
class EmojiPicker
{
public:
    static constexpr int kWidth = 396;
    static constexpr int kHeight = 356;

    explicit EmojiPicker(XConnection& connection);
    ~EmojiPicker();

    EmojiPicker(const EmojiPicker&) = delete;
    EmojiPicker& operator=(const EmojiPicker&) = delete;

    void Configure(const Config& config);

    // Lazily loads emoji.tsv and creates the window on first Open().
    // Does NOT steal keyboard focus!
    void Open(const Point& pointer, const Rect& monitorWorkArea);
    void Close();
    void Raise();

    bool IsOpen() const { return m_open; }
    bool IsSearchFocused() const { return m_searchFocused; }
    void SetSearchFocused(bool focused);
    void ClearSearchFocus();

    ::Window WindowId() const { return m_window; }
    const Rect& Geometry() const { return m_geometry; }

    int Category() const { return m_category; }
    const std::string& Query() const { return m_query; }
    size_t VisibleCount() const { return m_displayItems.size(); }
    size_t TotalCount() const { return m_catalog.Size(); }
    size_t RowCount() const { return m_rows.size(); }
    int LastGridCols() const { return m_maxColsInView; }
    size_t RecentCount() const { return m_catalog.RecentTexts().size(); }
    const std::string& LastAction() const { return m_lastAction; }
    const std::string& StatusText() const { return m_status; }

    void SetOnSelect(std::function<void(const std::string&)> cb) { m_onSelect = std::move(cb); }
    void SetOnSearchFocusRequest(std::function<void()> cb) { m_onSearchFocusRequest = std::move(cb); }

    // Handles Expose, ButtonPress, MotionNotify, Enter/Leave, and clipboard
    // Selection* events for both m_window and m_clipWindow.
    bool HandleEvent(const XEvent& event);
    bool HandleKeyPress(const XKeyEvent& event);
    void HandleExpose();

    // Asynchronous external X11 insertion using XTest Ctrl+V + transient
    // CLIPBOARD ownership with previous clipboard preservation.
    void InjectIntoWindow(::Window target, const std::string& utf8);
    void CancelPastes();
    void ExplainInsertion(const std::string& reason);
    void Reposition(const Point& pointer, const Rect& monitorWorkArea);

    // Non-blocking deadline servicing for EventLoop (zero idle polling).
    std::optional<std::chrono::steady_clock::time_point> NextDeadline() const;
    void Tick();

    // Exposed for unit/live inspection.
    static Rect PlaceNearPointer(const Point& pointer, const Rect& monitorWorkArea, int width = kWidth, int height = kHeight);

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

    enum class PastePhase
    {
        Idle,
        PreservingClipboard,
        ServingPaste,
        RestoringClipboard
    };

    void EnsureWindow();
    void ClearGlyphCache();
    cairo_surface_t* GetCellSurface(const std::string& text, int maxW, int maxH, int fontPx, bool emojiFont);
    void RebuildItems();
    void RebuildLayout();
    int MeasureTextPx(const std::string& text, int fontPx);
    void Redraw();
    void SetStatus(const std::string& text, std::chrono::milliseconds ttl = std::chrono::milliseconds(2200));

    void SetTransientProp(bool transient);
    void StartNextPaste();
    void BeginServingPaste();
    void RestoreClipboard();
    void FinishPaste();
    bool TargetHasFocus(::Window target) const;
    bool ReplySelectionRequest(const XSelectionRequestEvent& req, const std::string& payload);
    bool LoadXTest();
    bool IsTargetValid(::Window target) const;

private:
    XConnection& m_connection;
    UiTheme m_theme;
    std::string m_fontSpec;
    PangoFontDescription* m_uiFont = nullptr;
    PangoFontDescription* m_smallFont = nullptr;
    PangoFontDescription* m_emojiFont = nullptr;

    ::Window m_window = 0;
    ::Window m_clipWindow = 0;
    cairo_surface_t* m_surface = nullptr;
    XIM m_xim = nullptr;
    XIC m_xic = nullptr;

    Atom m_clipboardAtom = None;
    Atom m_utf8Atom = None;
    Atom m_targetsAtom = None;
    Atom m_plainAtom = None;
    Atom m_plainUtf8Atom = None;
    Atom m_timestampAtom = None;
    Atom m_savePropAtom = None;
    Atom m_transientAtom = None, m_managerAtom = None, m_preserveAtom = None, m_restoreAtom = None;

    Rect m_geometry{0, 0, kWidth, kHeight};
    bool m_open = false;
    bool m_searchFocused = false;

    int m_category = static_cast<int>(EmojiCategory::SmileysPeople);
    int m_hoverCategory = -1;
    int m_hoverCell = -1;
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

    std::function<void(const std::string&)> m_onSelect;
    std::function<void()> m_onSearchFocusRequest;

    std::string m_status;
    std::string m_lastAction = "idle";
    std::chrono::steady_clock::time_point m_statusUntil{};
    bool m_hasStatusDeadline = false;

    // Async clipboard injection state machine.
    PastePhase m_pastePhase = PastePhase::Idle;
    struct Paste
    {
        ::Window target;
        std::string text;
    };
    std::deque<Paste> m_pendingPastes;
    std::optional<Paste> m_currentPaste;
    ::Window m_previousClipboardOwner = None;
    bool m_pasteServed = false;
    std::chrono::steady_clock::time_point m_pasteDeadline{};

    void* m_xtstLib = nullptr;
    using XTestFakeKeyEventFn = int (*)(Display*, unsigned int, int, unsigned long);
    XTestFakeKeyEventFn m_xtestFakeKeyEvent = nullptr;
};

} // namespace Kohiko
