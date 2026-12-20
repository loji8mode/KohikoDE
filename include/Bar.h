#pragma once

#include "Font.h"
#include "PanelMetrics.h"
#include "Types.h"
#include "UiTheme.h"

#include <X11/Xlib.h>
#include <array>
#include <chrono>
#include <cstdint>
#include <string>

namespace Kohiko
{
class XConnection;
class SystemTray;

class Bar
{
public:
    explicit Bar(XConnection& connection);
    ~Bar();

    void Configure(const Config&, const Rect& monitorGeometry);
    void Show();
    void Hide();
    bool IsVisible() const;
    ::Window WindowId() const;
    void SetWorkspaces(int count, int current);
    void SetWorkspaceState(std::uint64_t occupied, std::uint64_t urgent);
    void SetPanelState(const PanelValues&, const std::string& layout, const std::string& description);
    void ShowNotification(const std::string& text, int durationMs = 2500);
    void SetScratchpadActive(bool active);
    void SetNotepadActive(bool active);
    void AttachSystemTray(SystemTray*);
    const Rect& PowerButtonRect() const;
    const Rect& KeyboardRect() const { return m_right[0]; }
    const Rect& Geometry() const;
    int WorkspaceAt(int x, int y) const;
    int Height() const;
    void Redraw(bool forceFullRepaint = false);
    void Hover(Point position);

private:
    void DrawText(int x, int baseline, const std::string& text, unsigned long color);
    void ResizeBacking(int width, int height);
    void HideTip();

    XConnection& m_connection;
    ::Window m_window = 0, m_tip = 0;
    GC m_gc = nullptr;
    Font m_font;
    XftDraw* m_xftDraw = nullptr;
    Pixmap m_backing = 0;
    Rect m_geometry;
    int m_height = 26;
    bool m_visible = false, m_invalid = true;
    int m_workspaceCount = 10, m_currentWorkspace = 1;
    int m_firstWorkspace = 1, m_visibleWorkspaces = 0, m_step = 22;
    std::uint64_t m_occupied = 0, m_urgent = 0;
    bool m_scratchpadActive = false, m_notepadActive = false;
    bool m_showCpu = true, m_showTemp = true, m_showKeyboard = true;
    PanelValues m_metrics;
    std::string m_keyboard, m_keyboardDescription;
    std::string m_notificationText, m_tipText;
    std::chrono::steady_clock::time_point m_notificationExpiry;
    std::string m_clockFormat, m_dateFormat, m_fontPattern;
    int m_clockWidth = 80;
    SystemTray* m_tray = nullptr;
    UiTheme m_theme;
    std::array<Rect, 3> m_center{}, m_lastCenter{};
    std::array<Rect, 2> m_right{}, m_lastRight{};
    std::array<std::string, 3> m_centerText{};
    std::string m_drawnLeft, m_drawnKeyboard;
    int m_leftWidth = 0;
};
}
