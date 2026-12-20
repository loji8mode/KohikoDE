#pragma once

#include <X11/Xlib.h>
#include <ctime>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Kohiko
{
class EditClipboard;

struct SettingsChoice
{
    std::string value, title, details, icon, keywords;
    bool applicationIcon = false;
};

using LoadSettingsChoices = std::function<std::vector<SettingsChoice>()>;
using SettingsTextDetails = std::function<std::string(const std::string&)>;

std::optional<std::string> PickSettingsChoice(
    Display*, Window, EditClipboard&, const std::string& title,
    std::vector<SettingsChoice>, const std::string& selected = {},
    LoadSettingsChoices load = {}, bool clockPreview = false);

std::optional<std::string> EditSettingsText(
    Display*, Window, EditClipboard&, const std::string& title,
    const std::string& initial, const std::string& help,
    SettingsTextDetails error = {}, SettingsTextDetails preview = {});

std::span<const std::string_view> ClockFormats(bool date);
std::string FormatSettingsTime(const std::string& format, std::time_t when = std::time(nullptr));
std::string ValidateClockFormat(const std::string& format);
}
