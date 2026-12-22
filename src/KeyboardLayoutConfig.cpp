#include "KeyboardLayoutConfig.h"

#include "Utils.h"

#include <X11/Xatom.h>
#include <algorithm>
#include <cctype>
#include <sstream>

namespace Kohiko
{
std::vector<KeyboardLayout> ParseKeyboardLayouts(std::string_view layouts, std::string_view variants)
{
    std::string list(layouts);
    std::replace(list.begin(), list.end(), ',', ' ');
    auto names = Utils::SplitWhitespace(list);
    std::vector<std::string> styles;
    std::istringstream variantList{std::string(variants)};
    for (std::string style; std::getline(variantList, style, ',');)
        styles.push_back(Utils::Trim(style));
    std::vector<KeyboardLayout> result;
    for (std::size_t i = 0; i < names.size(); ++i)
        result.push_back({names[i], i < styles.size() ? Utils::Trim(styles[i]) : ""});
    return result;
}

std::string SerializeKeyboardLayouts(const std::vector<KeyboardLayout>& groups, bool variants)
{
    std::string result;
    std::size_t count = groups.size();
    if (variants)
        while (count && groups[count - 1].variant.empty()) --count;
    for (std::size_t i = 0; i < count; ++i)
    {
        if (i) result += ',';
        result += variants ? groups[i].variant : groups[i].layout;
    }
    return result;
}

KeyboardRules ReadKeyboardRules(Display* display)
{
    KeyboardRules result;
    if (!display) return result;
    const auto atom = XInternAtom(display, "_XKB_RULES_NAMES", False);
    unsigned long size = 0, remaining = 0;
    unsigned char* data = nullptr;
    Atom type = None;
    int format = 0;
    if (XGetWindowProperty(display, DefaultRootWindow(display), atom, 0, 1024, False,
                           XA_STRING, &type, &format, &size, &remaining, &data) == Success &&
        data && type == XA_STRING && format == 8 && !remaining)
    {
        std::istringstream fields(std::string(reinterpret_cast<char*>(data), size));
        std::string names, variants;
        std::getline(fields, result.rules, '\0');
        std::getline(fields, result.model, '\0');
        std::getline(fields, names, '\0');
        std::getline(fields, variants, '\0');
        std::getline(fields, result.options, '\0');
        result.layouts = ParseKeyboardLayouts(names, variants);
    }
    if (data) XFree(data);
    return result;
}

bool ValidKeyboardToken(std::string_view token)
{
    return !token.empty() && std::isalnum(static_cast<unsigned char>(token.front())) &&
        std::all_of(token.begin(), token.end(), [](unsigned char c)
        {
            return std::isalnum(c) || c == ':' || c == '_' || c == '-' || c == '+';
        });
}

std::vector<std::string> KeyboardSwitchOptions(std::string_view value)
{
    auto options = Utils::Split(std::string(value), ',');
    for (auto& option : options) option = Utils::Trim(option);
    std::erase(options, "");
    return options;
}

std::vector<std::string> KeyboardMapArguments(
    const KeyboardRules& current, const std::vector<KeyboardLayout>& requested, std::string_view options)
{
    std::vector<std::string> args{"setxkbmap", "-layout", SerializeKeyboardLayouts(requested),
                                  "-variant", SerializeKeyboardLayouts(requested, true)};
    auto combined = KeyboardSwitchOptions(current.options);
    std::erase_if(combined, [](const std::string& option) { return option.starts_with("grp:"); });
    for (const auto& option : KeyboardSwitchOptions(options))
    {
        if (requested.size() < 2 && option.starts_with("grp:")) continue;
        if (std::find(combined.begin(), combined.end(), option) == combined.end()) combined.push_back(option);
    }
    // setxkbmap appends options unless it first receives an empty -option.
    args.insert(args.end(), {"-option", ""});
    for (const auto& option : combined)
        if (ValidKeyboardToken(option)) args.insert(args.end(), {"-option", option});
    return args;
}
}
