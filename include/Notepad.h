#pragma once

#include "TextEdit.h"
#include "Types.h"
#include "UiTheme.h"

#include <X11/Xlib.h>

#include <chrono>
#include <optional>
#include <string>
#include <vector>

typedef struct _cairo_surface cairo_surface_t;
typedef struct _PangoFontDescription PangoFontDescription;
typedef struct _PangoLayout PangoLayout;

namespace Kohiko
{

class XConnection;
class Config;
class Monitor;

enum class NotepadResult
{
    Editing,
    Closed // Escape - WindowManager hides it (Notepad::Close() flushes pending save)
};

// Minimal native scratchpad (Super+N). Frameless floating window double-buffered
// with an off-screen X11 Pixmap and rendered with PangoCairo so Unicode wrapping,
// combining marks, and color emoji sequences render cleanly across live resizes
// without turning into a full text editor.
class Notepad
{
public:
    static constexpr int kMinWidth = 220;
    static constexpr int kMinHeight = 140;
    static constexpr int kBorderWidth = 0;
    static constexpr int kPadding = 12;
    static constexpr int kLineSpacing = 2;
    static constexpr int kMinCaretHeight = 14;

    explicit Notepad(XConnection& connection);
    ~Notepad();

    void Configure(const Config& config, const Rect& monitorGeometry);

    // First launch keeps the centered default fraction; once the user has moved
    // or resized Notepad, EnsureVisible restores and clamps saved geometry into
    // an accessible monitor work area instead of recentering it.
    void Reposition(const Rect& monitorGeometry);
    void EnsureVisible(const std::vector<std::pair<std::string, Rect>>& monitors,
                       const std::string& fallbackName, const Rect& fallbackWorkArea);

    void SetPosition(Point topLeft, const std::string& monitorName, bool persist);
    void SetGeometry(const Rect& rect, const std::string& monitorName, bool persist);

    void Open();
    void Close();

    bool IsOpen() const;
    bool HasContent() const;
    bool HasSavedGeometry() const { return m_hasSavedGeometry; }
    bool IsSelecting() const { return m_selecting; }
    void CancelSelectionDrag() { m_selecting = false; }

    const Rect& Geometry() const { return m_geometry; }
    const std::string& MonitorName() const { return m_monitorName; }
    const std::string& Text() const { return m_text; }
    size_t Caret() const { return m_edit.caret; }
    size_t SelectionAnchor() const { return m_edit.anchor; }
    int ScrollY() const { return m_scrollY; }
    int ContentHeight() const { return m_contentHeight; }
    int ViewportWidth() const { return std::max(1, m_geometry.width - 2 * kPadding); }
    int ViewportHeight() const { return std::max(1, m_geometry.height - 2 * kPadding); }
    int MaxScrollY() const { return std::max(0, m_contentHeight - ViewportHeight()); }
    int LineCount() const { return m_lineCount; }

    void SetScrollY(int y);
    void ScrollBy(int dy);

    ::Window WindowId() const;

    NotepadResult HandleKeyPress(const XKeyEvent& event);
    void HandleExpose();
    void Blink();
    bool EditEvent(const XEvent& event);

    // Direct UTF-8 insertion (used by the system-wide Emoji Picker).
    bool InsertText(const std::string& utf8);
    // Replace document text (used by unit tests and programmatic updates).
    void SetText(const std::string& utf8, size_t caretOffset = 0, bool markDirty = false);
    // Force layout & scroll-bounds synchronization (safe when hidden or open).
    void SyncLayout();
    size_t IndexFromPoint(int x, int y);

    std::optional<std::chrono::steady_clock::time_point> NextSaveDeadline() const;
    void FlushSave();

private:
    Rect ComputeDefaultGeometry(const Rect& monitorGeometry) const;
    void EnsureBacking();
    void DestroyBacking();
    void DestroyLayout();
    void EnsureLayout();
    void Present();
    void Redraw();
    void MarkDirty();
    void EnsureCaretVisible();
    bool MoveCaretVertically(int direction, bool page, bool extend);
    void Load();
    bool Save();
    void LoadGeometry();
    void SaveGeometry();

private:
    XConnection& m_connection;

    float m_widthFraction = 0.4f;
    float m_heightFraction = 0.5f;

    ::Window m_window = 0;
    Pixmap m_frame = None;
    GC m_gc = nullptr;
    int m_frameW = 0;
    int m_frameH = 0;
    bool m_frameValid = false;
    cairo_surface_t* m_surface = nullptr;
    PangoLayout* m_layout = nullptr;
    bool m_layoutDirty = true;
    int m_layoutWidth = 0;
    int m_lineCount = 1;
    int m_desiredCaretX = -1;

    PangoFontDescription* m_fontDesc = nullptr;
    std::string m_fontSpec;

    XIM m_xim = nullptr;
    XIC m_xic = nullptr;

    Rect m_geometry;
    std::string m_monitorName;
    bool m_hasSavedGeometry = false;
    bool m_open = false;
    bool m_loaded = false;
    bool m_geometryLoaded = false;
    bool m_selecting = false;

    std::string m_text;
    TextEdit m_edit;
    EditClipboard m_clip;
    int m_scrollY = 0;
    int m_contentHeight = 0;
    bool m_caretOn = true;
    bool m_dirty = false;
    std::chrono::steady_clock::time_point m_saveDeadline{};

    std::string m_savePath;
    std::string m_geometryPath;

    UiTheme m_theme;
};

} // namespace Kohiko
