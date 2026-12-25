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

// Minimal native scratchpad (Super+N). Frameless floating window rendered with
// PangoCairo so Unicode wrapping, combining marks, and color emoji sequences
// render cleanly across live resizes without turning into a full text editor.
class Notepad
{
public:
    static constexpr int kMinWidth = 220;
    static constexpr int kMinHeight = 140;
    static constexpr int kBorderWidth = 0;
    static constexpr int kPadding = 12;

    explicit Notepad(XConnection& connection);
    ~Notepad();

    void Configure(const Config& config, const Rect& monitorGeometry);

    // First launch keeps the centered default fraction; once the user has moved
    // or resized Notepad, EnsureVisible restores and clamps saved geometry into
    // an accessible monitor work area instead of recentering it.
    void Reposition(const Rect& monitorGeometry);
    void EnsureVisible(const std::vector<std::pair<std::string, Rect>>& monitors,
                       const std::string& fallbackName, const Rect& fallbackWorkArea);

    void SetGeometry(const Rect& rect, const std::string& monitorName, bool persist);

    void Open();
    void Close();

    bool IsOpen() const;
    bool HasContent() const;
    bool HasSavedGeometry() const { return m_hasSavedGeometry; }
    const Rect& Geometry() const { return m_geometry; }
    const std::string& MonitorName() const { return m_monitorName; }
    const std::string& Text() const { return m_text; }
    size_t Caret() const { return m_edit.caret; }
    size_t SelectionAnchor() const { return m_edit.anchor; }

    ::Window WindowId() const;

    NotepadResult HandleKeyPress(const XKeyEvent& event);
    void HandleExpose();
    void Blink();
    bool EditEvent(const XEvent& event);

    // Direct UTF-8 insertion (used by the system-wide Emoji Picker).
    bool InsertText(const std::string& utf8);

    std::optional<std::chrono::steady_clock::time_point> NextSaveDeadline() const;
    void FlushSave();

private:
    Rect ComputeDefaultGeometry(const Rect& monitorGeometry) const;
    void RecreateSurface();
    void Redraw();
    void MarkDirty();
    void EnsureCaretVisible(void* layoutPtr, int viewHeight);
    size_t IndexFromPoint(int x, int y);
    void Load();
    bool Save();
    void LoadGeometry();
    void SaveGeometry();

private:
    XConnection& m_connection;

    float m_widthFraction = 0.4f;
    float m_heightFraction = 0.5f;

    ::Window m_window = 0;
    cairo_surface_t* m_surface = nullptr;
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
