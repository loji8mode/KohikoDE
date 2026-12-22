#include "PanelKeyboard.h"

#include <X11/XKBlib.h>
#include <X11/Xatom.h>
#include <algorithm>
#include <cctype>
#include <sstream>

namespace Kohiko
{
void PanelKeyboard::Configure(Display* display, bool enabled)
{
    constexpr unsigned events = XkbStateNotifyMask | XkbNamesNotifyMask |
                                XkbMapNotifyMask | XkbNewKeyboardNotifyMask;
    if (m_event >= 0 && !enabled)
    {
        XkbSelectEvents(m_display, XkbUseCoreKbd, events, 0);
        m_event = -1;
        m_groups.clear();
    }
    if (!enabled || m_event >= 0) return;
    m_display = display;
    int opcode, error, major = XkbMajorVersion, minor = XkbMinorVersion;
    if (!XkbQueryExtension(display, &opcode, &m_event, &error, &major, &minor))
    {
        m_event = -1;
        return;
    }
    m_rules = XInternAtom(display, "_XKB_RULES_NAMES", False);
    XkbSelectEvents(display, XkbUseCoreKbd, events, events & ~XkbStateNotifyMask);
    XkbSelectEventDetails(display, XkbUseCoreKbd, XkbStateNotify, XkbAllStateComponentsMask, XkbGroupStateMask);
    Refresh();
}

void PanelKeyboard::Refresh()
{
    m_groups.clear();
    XkbStateRec state{};
    if (XkbGetState(m_display, XkbUseCoreKbd, &state) == Success) m_group = state.group;
    auto* desc = XkbGetMap(m_display, 0, XkbUseCoreKbd);
    if (!desc) return;
    XkbGetNames(m_display, XkbGroupNamesMask, desc);
    XkbGetControls(m_display, XkbAllControlsMask, desc);
    const auto count = desc->ctrls ? std::min<unsigned>(XkbNumKbdGroups, desc->ctrls->num_groups) : 1;

    std::vector<std::string> codes;
    unsigned long remaining, size;
    unsigned char* data = nullptr;
    Atom type;
    int format;
    if (XGetWindowProperty(m_display, DefaultRootWindow(m_display), m_rules, 0, 256, False,
                           XA_STRING, &type, &format, &size, &remaining, &data) == Success &&
        data && type == XA_STRING && format == 8)
    {
        std::istringstream fields(std::string(reinterpret_cast<char*>(data), size));
        std::string layout;
        if (std::getline(fields, layout, '\0') && std::getline(fields, layout, '\0') &&
            std::getline(fields, layout, '\0'))
        {
            std::istringstream list(layout);
            while (std::getline(list, layout, ',')) codes.push_back(layout);
        }
    }
    if (data) XFree(data);
    for (unsigned i = 0; i < count; ++i)
    {
        std::string name, code;
        if (desc->names && desc->names->groups[i] != None)
            if (auto* label = XGetAtomName(m_display, desc->names->groups[i]))
            {
                name = label;
                XFree(label);
            }
        const auto raw = i < codes.size() ? codes[i] : name;
        for (unsigned char c : raw)
        {
            if (!std::isalnum(c) || code.size() == 3) break;
            code += char(std::toupper(c));
        }
        if (code == "US" || code == "GB") code = "EN";
        if (code.empty()) code = "G" + std::to_string(i + 1);
        m_groups.push_back({code, name.empty() ? code : name});
    }
    XkbFreeKeyboard(desc, XkbAllComponentsMask, True);
}

bool PanelKeyboard::Handle(const XEvent& event)
{
    if (m_event < 0) return false;
    if (event.type == PropertyNotify && event.xproperty.window == DefaultRootWindow(m_display) &&
        event.xproperty.atom == m_rules)
    {
        Refresh();
        return true;
    }
    if (event.type != m_event) return false;
    const auto& xkb = reinterpret_cast<const XkbEvent&>(event);
    if (xkb.any.xkb_type == XkbStateNotify)
    {
        m_group = xkb.state.group;
        return true;
    }
    Refresh();
    return true;
}

void PanelKeyboard::Cycle() const
{
    if (m_groups.size() > 1)
        XkbLockGroup(m_display, XkbUseCoreKbd, (m_group + 1) % m_groups.size());
}

std::string PanelKeyboard::Label() const
{
    return m_group < m_groups.size() ? m_groups[m_group].label : "";
}

std::string PanelKeyboard::Description() const
{
    return m_group < m_groups.size() ? m_groups[m_group].name + " · Click to switch layout" : "";
}
}
