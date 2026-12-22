#pragma once

#include "Utils.h"
#include <string>

namespace Kohiko
{
enum class ManagementMode { Rules, Adaptive };

inline constexpr const char* ModeKey = "general.window_management_mode";
inline constexpr const char* LegacyModeKey = "general.adaptive_placement";

inline const char* ModeName(ManagementMode mode)
{
    return mode == ManagementMode::Adaptive ? "Adaptive" : "Rules";
}

// An explicit selection always supersedes the preserved 0.21 boolean.
// Never opt a user into learning on an unrecognised value.
template<class Settings>
ManagementMode ReadMode(const Settings& settings)
{
    if (settings.Contains(ModeKey))
        return Utils::Lower(settings.GetScalar(ModeKey)) == "adaptive"
            ? ManagementMode::Adaptive : ManagementMode::Rules;

    const auto old = Utils::Lower(settings.GetScalar(LegacyModeKey));
    return old == "true" || old == "on" || old == "yes" || old == "1"
        ? ManagementMode::Adaptive : ManagementMode::Rules;
}
}
