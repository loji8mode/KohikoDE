#pragma once

#include "SettingsDialogs.h"

namespace Kohiko
{
std::string BindingLabel(const std::string& combo, bool mouse = false);
std::optional<std::string> EditShortcut(
    Display*, Window, EditClipboard&, const std::string& title, const std::string& combo,
    const std::string& defaultCombo, bool mouse, SettingsTextDetails conflict,
    SettingsTextDetails onApply = {});
}
