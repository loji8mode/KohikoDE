#include "Bar.h"
#include "BarLayout.h"

#include "Config.h"
#include "SystemTray.h"
#include "XConnection.h"
#include "UiDrawing.h"
#include "Utils.h"

#include <cstdlib>
#include <cstring>
#include <ctime>

namespace Kohiko
{

Bar::Bar(
    XConnection& connection)
    :
    m_connection(connection)
{
}

Bar::~Bar()
{
    Display* display = m_connection.GetDisplay();

    if (!display)
        return;

    if (m_xftDraw)
        XftDrawDestroy(m_xftDraw);

    if (m_backing)
        XFreePixmap(display, m_backing);

    m_font.Unload();

    if (m_gc)
        XFreeGC(display, m_gc);

    if (m_tip) XDestroyWindow(display, m_tip);
    if (m_window) XDestroyWindow(display, m_window);
}

void Bar::ResizeBacking(
    int width,
    int height)
{
    Display* display = m_connection.GetDisplay();
    int screen = m_connection.Screen();

    if (m_xftDraw) { XftDrawDestroy(m_xftDraw); m_xftDraw = nullptr; }
    if (m_backing) { XFreePixmap(display, m_backing); m_backing = 0; }

    m_backing = XCreatePixmap(
        display, m_window,
        static_cast<unsigned int>(width > 0 ? width : 1),
        static_cast<unsigned int>(height),
        DefaultDepth(display, screen));

    m_xftDraw = XftDrawCreate(
        display,
        m_backing,
        DefaultVisual(display, screen),
        DefaultColormap(display, screen));
}

void Bar::Configure(
    const Config& config,
    const Rect& monitorGeometry)
{
    const auto previous = m_geometry;
    m_height = config.GetInt("general.bar_height", 26);

    m_outputHeight = monitorGeometry.height;
    m_geometry = monitorGeometry;
    m_geometry.height = m_height;

    Display* display = m_connection.GetDisplay();
    int screen = m_connection.Screen();

    if (m_window == 0)
    {
        XSetWindowAttributes attrs{};
        attrs.override_redirect = True; // this is *our* window - never redirect it back to ourselves as a MapRequest
        attrs.background_pixel = BlackPixel(display, screen);
        attrs.event_mask = ExposureMask | ButtonPressMask | PointerMotionMask | LeaveWindowMask;

        m_window = XCreateWindow(
            display,
            m_connection.Root(),
            m_geometry.x, m_geometry.y,
            static_cast<unsigned int>(m_geometry.width > 0 ? m_geometry.width : 1),
            static_cast<unsigned int>(m_height),
            0,
            DefaultDepth(display, screen),
            InputOutput,
            DefaultVisual(display, screen),
            CWOverrideRedirect | CWBackPixel | CWEventMask,
            &attrs
        );

        m_gc = XCreateGC(display, m_window, 0, nullptr);
        XSetGraphicsExposures(display, m_gc, False);

        ResizeBacking(m_geometry.width, m_height);
    }
    else
    {
        XMoveResizeWindow(
            display,
            m_window,
            m_geometry.x, m_geometry.y,
            static_cast<unsigned int>(m_geometry.width > 0 ? m_geometry.width : 1),
            static_cast<unsigned int>(m_height)
        );

        if (m_geometry.width != previous.width || m_height != previous.height)
            ResizeBacking(m_geometry.width, m_height);
    }

    auto font = NativeFont(config, std::clamp(m_height - 12, 9, 16));
    if (font != m_fontPattern)
    {
        m_font.Load(display, screen, font);
        m_fontPattern = std::move(font);
    }
    m_theme = UiTheme::From(config);
    m_showCpu = config.GetBool("bar.show_cpu", true);
    m_showTemp = config.GetBool("bar.show_cpu_temperature", true);
    m_showKeyboard = config.GetBool("bar.show_keyboard_layout", true);
    m_clockFormat = config.GetString("bar.clock_format", "%H:%M:%S");
    m_dateFormat = config.GetString("bar.date_format", "%A, %d %B %Y");
    m_clockWidth = std::max(68, m_font.TextWidth("88:88:88") + 20);
    if (m_clockFormat != "%H:%M:%S") m_clockWidth = std::max(m_clockWidth, m_font.TextWidth(m_clockFormat) + 28);
    XSetWindowBackground(display, m_window, m_theme.background);
    HideTip();
    m_invalid = true;
}

void Bar::Show()
{
    if (m_window == 0)
        return;

    m_visible = true;

    m_connection.MapWindow(m_window);
    m_connection.Raise(m_window);

    m_invalid = true;
}

void Bar::Hide()
{
    if (m_window == 0)
        return;

    m_visible = false;
    HideTip();
    m_connection.UnmapWindow(m_window);
}

bool Bar::IsVisible() const
{
    return m_visible;
}

::Window Bar::WindowId() const
{
    return m_window;
}

void Bar::SetWorkspaces(
    int count,
    int current)
{
    m_workspaceCount = count;
    m_currentWorkspace = current;
}

void Bar::SetWorkspaceState(std::uint64_t occupied, std::uint64_t urgent)
{
    m_occupied = occupied;
    m_urgent = urgent;
}

void Bar::SetPanelState(const PanelValues& metrics, const std::string& layout)
{
    m_metrics = metrics;
    m_keyboard = layout;
}
void Bar::ShowNotification(
    const std::string& text,
    int durationMs)
{
    m_notificationText = text;
    m_notificationExpiry = std::chrono::steady_clock::now() + std::chrono::milliseconds(durationMs);
}

void Bar::SetScratchpadActive(
    bool active)
{
    m_scratchpadActive = active;
}

void Bar::SetNotepadActive(
    bool active)
{
    m_notepadActive = active;
}

void Bar::AttachSystemTray(
    SystemTray* tray)
{
    m_tray = tray;
}

int Bar::Height() const
{
    return m_height;
}

int Bar::WorkspaceAt(
    int x,
    int y) const
{
    if (y < 0 || y >= m_height || x < 6 || x >= 6 + m_visibleWorkspaces * m_step) return 0;
    return m_firstWorkspace + (x - 6) / m_step;
}

const Rect& Bar::PowerButtonRect() const
{
    return m_right[1];
}

const Rect& Bar::Geometry() const
{
    return m_geometry;
}

namespace
{
std::string FormatTime(const std::string& format)
{
    auto now = std::time(nullptr);
    std::tm local{};
    localtime_r(&now, &local);
    char buffer[256]{};
    return std::strftime(buffer, sizeof(buffer), format.c_str(), &local) ? buffer : "";
}
}

void Bar::Redraw(bool forceFullRepaint)
{
    if (!m_visible || !m_window || !m_backing) return;
    auto* display = m_connection.GetDisplay();
    if (!m_notificationText.empty() && std::chrono::steady_clock::now() >= m_notificationExpiry)
        m_notificationText.clear();

    const int width = m_geometry.width;
    const int clockWidth = std::clamp(m_clockWidth, 1, std::max(1, width - 68));
    const int middle = (width - clockWidth) / 2;
    const int icon = std::max(5, std::min(18, m_height - 6));
    constexpr int gap = 4;
    const int power = std::min(width, std::max(22, icon + 8));
    const int kbd = std::max(30, m_font.TextWidth(m_keyboard) + 12);
    const int badge = std::max(62, m_font.TextWidth("100 °C") + 25);
    const int powerStart = width - power;
    const int rightStart = middle + clockWidth + gap;
    const int room = std::max(0, powerStart - rightStart);
    const int nativeWidth = m_tray ? m_tray->NativeWidth(m_height, room) : 0;
    const int showKbd = m_showKeyboard && !m_keyboard.empty() && kbd <= room - nativeWidth ? kbd : 0;
    const int nativeStart = powerStart - nativeWidth - showKbd;
    const int groupStart = std::max(0, nativeStart - gap / 2);
    const int externalEnd = std::max(0, groupStart - gap);
    const int externalWidth = m_tray ? m_tray->ExternalWidth(m_height, externalEnd - rightStart) : 0;
    const int externalStart = externalEnd - externalWidth;
    m_right[0] = showKbd ? Rect{nativeStart, 0, showKbd, m_height} : Rect{};
    m_right[1] = {powerStart, 0, power, m_height};
    m_right[2] = {groupStart, 1, width - groupStart, m_height - 2};
    m_center[1] = {middle, 0, clockWidth, m_height};
    m_center[2] = m_showTemp && middle + clockWidth + badge + 5 <= externalStart
        ? Rect{middle + clockWidth + 2, 0, badge, m_height} : Rect{};
    m_center[0] = m_showCpu && middle >= badge + 82
        ? Rect{middle - badge - 2, 0, badge, m_height} : Rect{};
    const int availableLeft = m_center[0].width ? m_center[0].x : middle;
    m_step = std::clamp((availableLeft - 6) / std::max(1, m_workspaceCount), 12, BarLayout::kWorkspaceStep);
    m_visibleWorkspaces = std::clamp((availableLeft - 6) / m_step, 0, m_workspaceCount);
    m_firstWorkspace = std::clamp(m_currentWorkspace - m_visibleWorkspaces + 1, 1,
                                  std::max(1, m_workspaceCount - m_visibleWorkspaces + 1));

    const int leftWidth = std::max(0, availableLeft);
    const std::string leftKey = std::to_string(m_visibleWorkspaces) + "," + std::to_string(m_firstWorkspace) + "," +
        std::to_string(m_currentWorkspace) + "," + std::to_string(m_occupied) + "," + std::to_string(m_urgent) +
        (m_scratchpadActive ? ",S" : "") + (m_notepadActive ? ",N" : "") + "," + m_notificationText;
    std::array<std::string,3> centerText{
        m_metrics.cpu ? std::to_string(*m_metrics.cpu) + "%" : "—",
        FormatTime(m_clockFormat),
        m_metrics.temperature ? std::to_string(*m_metrics.temperature) + "°C" : "—"
    };
    const bool layout = m_invalid || m_lastCenter != m_center || m_lastRight != m_right || m_leftWidth != leftWidth;
    const bool left = layout || leftKey != m_drawnLeft;
    const bool right = layout || m_drawnKeyboard != m_keyboard;
    const unsigned nativeBackground = UiTheme::Mix(m_theme.background, m_theme.foreground, 6);
    if (m_tray)
    {
        const int size = std::clamp(m_height - 6, 12, 24);
        const int y = std::max(0, (m_height - size) / 2);
        m_tray->Reposition(m_height, {externalStart, y, externalWidth, size},
                           {powerStart - nativeWidth, y, nativeWidth, size}, nativeBackground);
    }
    if (forceFullRepaint && !layout)
        XCopyArea(display, m_backing, m_window, m_gc, 0, 0, width, m_height, 0, 0);
    if (!left && !right && centerText == m_centerText)
    {
        if (forceFullRepaint) XFlush(display);
        return;
    }

    UiPaintFrame frame(display, m_backing, DefaultVisual(display, m_connection.Screen()), width, m_height);
    const int baseline = (m_height - m_font.Height()) / 2 + m_font.Ascent();
    auto fill = [&](Rect r, unsigned color, int radius = 0) { UiRound(display, m_backing, m_gc, r, color, radius); };
    auto copy = [&](Rect r) {
        if (!layout && r.width > 0)
            XCopyArea(display, m_backing, m_window, m_gc, r.x, 0, r.width, m_height, r.x, 0);
    };
    auto label = [&](Rect r, const std::string& value, unsigned color) {
        if (r.width <= 0) return;
        XRectangle clip{short(r.x), 0, static_cast<unsigned short>(r.width), static_cast<unsigned short>(m_height)};
        XftDrawSetClipRectangles(m_xftDraw, 0, 0, &clip, 1);
        DrawText(r.x + (r.width - m_font.TextWidth(value)) / 2, baseline, value, color);
        XftDrawSetClip(m_xftDraw, nullptr);
    };
    auto symbol = [&](Rect r, std::string_view name, unsigned color) {
        UiSymbol(display, m_backing, m_gc, r, name, color);
    };
    if (layout) fill({0, 0, width, m_height}, m_theme.background);
    if (left)
    {
        fill({0, 0, leftWidth, m_height}, m_theme.background);
        for (int i = 0; i < m_visibleWorkspaces; ++i)
        {
            const int ws = m_firstWorkspace + i;
            const auto bit = std::uint64_t(1) << (ws - 1);
            const Rect cell{6 + i * m_step, 0, m_step, m_height};
            const bool active = ws == m_currentWorkspace, urgent = m_urgent & bit;
            const bool occupied = m_occupied & bit;
            if (active || urgent)
                fill(cell.Shrunk(2), urgent ? m_theme.danger : m_theme.surfaceActive, 6);
            label(cell, std::to_string(ws), urgent ? m_theme.background : active ? m_theme.accent :
                  occupied ? m_theme.foreground : m_theme.muted);
            if (occupied && !active && !urgent && m_height >= 22)
                fill({cell.CenterX() - 1, m_height - 3, 3, 2}, m_theme.accent, 2);
        }
        int x = 8 + m_visibleWorkspaces * m_step;
        for (const auto& [on, glyph] : {std::pair{m_scratchpadActive, "panels-top-left"},
                                       std::pair{m_notepadActive, "sticky-note"}})
        {
            if (!on || x + icon + 6 > leftWidth) continue;
            symbol({x + 2, 0, icon, m_height}, glyph, m_theme.accent);
            x += icon + 6;
        }
        if (!m_notificationText.empty() && x < leftWidth)
        {
            auto notice = m_notificationText;
            while (!notice.empty() && m_font.TextWidth(notice) > leftWidth - x - 3)
                notice.resize(Utils::Utf8PrevBoundary(notice, notice.size()));
            DrawText(x, baseline, notice, m_theme.accent);
        }
        copy({0, 0, leftWidth, m_height});
    }
    for (std::size_t i = 0; i < m_center.size(); ++i)
    {
        auto cell = m_center[i];
        if (!cell.width || (!layout && centerText[i] == m_centerText[i])) continue;
        fill(cell, m_theme.background);
        if (i == 1)
        {
            fill(cell.Shrunk(2), m_theme.surface, 7);
            label(cell, centerText[i], m_theme.foreground);
        }
        else
        {
            symbol({cell.x + 6, 0, icon, m_height}, i ? "thermometer" : "cpu", m_theme.muted);
            label({cell.x + icon + 8, 0, cell.width - icon - 8, m_height}, centerText[i], m_theme.foreground);
        }
        copy(cell);
    }
    if (right)
    {
        // Replace the base pixels before blending the rounded edge again.
        fill(m_right[2], m_theme.background);
        fill(m_right[2], nativeBackground, 6);
        label(m_right[0], m_keyboard, m_theme.foreground);
        symbol({m_right[1].CenterX() - icon / 2, 0, icon, m_height}, "power", m_theme.foreground);
        copy(m_right[2]);
    }
    if (layout) XCopyArea(display, m_backing, m_window, m_gc, 0, 0, width, m_height, 0, 0);
    XFlush(display);
    m_invalid = false;
    m_lastCenter = m_center;
    m_lastRight = m_right;
    m_leftWidth = leftWidth;
    m_centerText = std::move(centerText);
    m_drawnKeyboard = m_keyboard;
    m_drawnLeft = leftKey;
}

void Bar::HideTip()
{
    if (m_tip && !m_tipText.empty())
    {
        XUnmapWindow(m_connection.GetDisplay(), m_tip);
        m_tipText.clear();
    }
}

void Bar::Hover(Point point)
{
    const auto& clock = m_center[1];
    if (!clock.Contains(point)) { HideTip(); return; }
    auto text = FormatTime(m_dateFormat);
    if (text.empty() || m_geometry.width < 48 || m_height >= m_outputHeight) { HideTip(); return; }
    if (text == m_tipText) return;
    m_tipText = text;

    auto* display = m_connection.GetDisplay();
    const int screen = m_connection.Screen();
    auto* visual = DefaultVisual(display, screen);
    const int height = std::max(32, m_font.Height() + 14);
    const int width = std::min(m_geometry.width, m_font.TextWidth(text) + 52);
    const int left = std::clamp(clock.CenterX() - width / 2, 0, m_geometry.width - width);
    const int top = std::min(m_height + 3, std::max(m_height, m_outputHeight - height));
    if (!m_tip)
    {
        XSetWindowAttributes attrs{};
        attrs.override_redirect = True;
        m_tip = XCreateWindow(display, m_connection.Root(), 0, 0, width, height, 0, CopyFromParent,
                             InputOutput, visual, CWOverrideRedirect, &attrs);
        XStoreName(display, m_tip, "Kohiko date");
    }

    const auto backing = XCreatePixmap(display, m_tip, width, height, DefaultDepth(display, screen));
    {
        UiPaintFrame paint(display, backing, visual, width, height);
        UiRound(display, backing, m_gc, {0, 0, width, height}, m_theme.background, 0);
        UiRound(display, backing, m_gc, {0, 0, width, height}, m_theme.border, 10);
        UiRound(display, backing, m_gc, {1, 1, width - 2, height - 2}, m_theme.surface, 9);
        UiRound(display, backing, m_gc, {8, (height - 24) / 2, 24, 24}, m_theme.surfaceActive, 6);
        UiSymbol(display, backing, m_gc, {11, (height - 18) / 2, 18, 18}, "calendar-days", m_theme.accent);
        auto map = DefaultColormap(display, screen);
        auto* draw = XftDrawCreate(display, backing, visual, map);
        TextColor ink(display, visual, map, m_theme.foreground);
        auto label = text;
        const int available = std::max(0, width - 49);
        if (m_font.TextWidth(label) > available)
        {
            while (!label.empty() && m_font.TextWidth(label + "…") > available)
                label.resize(Utils::Utf8PrevBoundary(label, label.size()));
            if (!label.empty()) label += "…";
        }
        const int baseline = (height - m_font.Height()) / 2 + m_font.Ascent();
        m_font.DrawString(draw, 39, baseline, label, ink.Get());
        XftDrawDestroy(draw);
    }
    XMoveResizeWindow(display, m_tip, m_geometry.x + left, m_geometry.y + top, width, height);
    UiShapeWindow(display, m_tip, width, height, 10);
    XSetWindowBackgroundPixmap(display, m_tip, backing);
    XFreePixmap(display, backing);
    XMapRaised(display, m_tip);
    XClearWindow(display, m_tip);
    XFlush(display);
}

void Bar::DrawText(
    int x,
    int baseline,
    const std::string& text,
    unsigned long color)
{
    if (m_window == 0 || text.empty() || !m_xftDraw)
        return;

    Display* display = m_connection.GetDisplay();

    TextColor textColor(
        display,
        DefaultVisual(display, m_connection.Screen()),
        DefaultColormap(display, m_connection.Screen()),
        color);

    m_font.DrawString(m_xftDraw, x, baseline, text, textColor.Get());
}

}
