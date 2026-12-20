#pragma once

#include "Font.h"
#include "Types.h"
#include "UiTheme.h"

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace Kohiko
{
// An override-redirect panel dispatched by the tray's existing event loop.
// All pointer and keyboard grabs are released before running an action.
class PopupMenu
{
public:
    ~PopupMenu();
    void SetHeading(std::string title, std::string icon);
    void AddHeading(std::string label);
    void AddItem(const std::string& label, std::function<void()> action, bool enabled = true);
    void AddRow(std::string label, std::string icon, std::string detail, std::string actionLabel,
                std::function<void()> action = {}, std::optional<bool> toggle = {}, bool stayOpen = false);
    void AddSlider(std::string label, float fraction, std::function<void(float)> change, int maxPercent = 100);
    void AddSeparator();
    void SetBuilder(std::function<void(PopupMenu&)> builder);
    void Refresh();
    void SetPalette(const UiTheme& theme) { if (m_theme != theme) { m_theme = theme; if (IsOpen()) Draw(); } }

    bool Show(Display*, int screen, ::Window anchor, const Config&);
    bool Handle(XEvent&);
    bool IsOpen() const { return m_window != 0; }
    void Close();

private:
    struct Item
    {
        std::string label, icon, detail, actionLabel;
        std::function<void()> action;
        std::function<void(float)> change;
        std::optional<bool> toggle;
        bool stayOpen = false;
        bool heading = false;
        bool separator = false;
        float fraction = 0;
        int maxPercent = 100;
    };

    int Height(const Item&) const;
    int At(int x, int y) const;
    void Draw(Rect damage = {});
    Rect Bounds(int contentHeight) const;
    void ResizeFrame();
    void Select(int dir);
    void Activate(int index, int x);
    void Scroll(int amount);

    std::vector<Item> m_items;
    std::function<void(PopupMenu&)> m_builder;
    std::string m_heading, m_icon;
    Display* m_display = nullptr;
    int m_screen = 0;
    ::Window m_window = 0;
    GC m_gc = nullptr;
    Pixmap m_frame = 0;
    XftDraw* m_draw = nullptr;
    UiTheme m_theme;
    Font m_font, m_title;
    Rect m_bounds{}, m_anchor{}, m_output{};
    int m_offset = 0, m_contentHeight = 0;
    int m_hovered = -1, m_pressed = -1;
    bool m_keyboardGrab = false;
};
}
