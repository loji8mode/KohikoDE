#pragma once

namespace Kohiko
{
inline constexpr char PANEL_TRAY_ROLE_PROPERTY[] = "_KOHIKO_PANEL_TRAY_ROLE";

enum class PanelTrayRole : unsigned long
{
    External,
    Network,
    Bluetooth,
    Audio
};
}
