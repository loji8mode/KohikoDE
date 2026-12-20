#pragma once

#include <X11/Xlib.h>
#include <string>
#include <vector>

namespace Kohiko
{
class PanelKeyboard
{
public:
    void Configure(Display* display, bool enabled);
    bool Handle(const XEvent& event);
    void Cycle() const;
    std::string Label() const;
    std::string Description() const;

private:
    void Refresh();
    Display* m_display = nullptr;
    Atom m_rules = None;
    int m_event = -1;
    unsigned m_group = 0;
    struct Group { std::string label, name; };
    std::vector<Group> m_groups;
};
}
