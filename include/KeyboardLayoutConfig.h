#pragma once

#include <X11/Xlib.h>
#include <string>
#include <string_view>
#include <vector>

namespace Kohiko
{
struct KeyboardLayout
{
    std::string layout, variant;
    bool operator==(const KeyboardLayout&) const = default;
};

struct KeyboardRules
{
    std::string rules, model, options;
    std::vector<KeyboardLayout> layouts;
};

KeyboardRules ReadKeyboardRules(Display*);
std::vector<KeyboardLayout> ParseKeyboardLayouts(std::string_view layouts, std::string_view variants);
std::string SerializeKeyboardLayouts(const std::vector<KeyboardLayout>&, bool variants = false);
std::vector<std::string> KeyboardSwitchOptions(std::string_view value);
std::vector<std::string> KeyboardMapArguments(
    const KeyboardRules& current, const std::vector<KeyboardLayout>& requested, std::string_view options);
bool ValidKeyboardToken(std::string_view token);
}
