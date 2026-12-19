#pragma once

#include "Config.h"
#include <cstdint>
#include <cstdlib>

namespace Kohiko
{

// The native clients share the Settings and launcher palette.
class Config;
struct UiTheme
{
    std::uint32_t background = 0x121318;
    std::uint32_t field = 0x101318;
    std::uint32_t surface = 0x1a1b22;
    std::uint32_t surfaceHover = 0x22232c;
    std::uint32_t surfaceActive = 0x2a2b36;
    std::uint32_t border = 0x25262f;
    std::uint32_t foreground = 0xe8e8ec;
    std::uint32_t muted = 0x9a9aa4;
    std::uint32_t accent = 0x7c5cf0;
    std::uint32_t accentForeground = 0xffffff;
    std::uint32_t danger = 0xe0554f;
    std::uint32_t success = 0x4fbf7a;

    bool operator==(const UiTheme&) const = default;

    static UiTheme& Default()
    {
        static UiTheme theme;
        return theme;
    }
    static unsigned Mix(unsigned first, unsigned second, int percent)
    {
        unsigned result = 0;
        for (int shift : {0, 8, 16})
            result |= ((((first >> shift) & 255) * (100 - percent) + ((second >> shift) & 255) * percent) / 100) << shift;
        return result;
    }

    static UiTheme From(const Config& config);
};

inline UiTheme UiTheme::From(const Config& config)
{
    auto color = [&](const char* key, const char* fallback)
    {
        auto value = config.GetString(key, fallback);
        char* end = nullptr;
        auto rgb = std::strtoul(value.c_str(), &end, 0);
        return unsigned(end != value.c_str() && !*end && rgb <= 0xffffff ? rgb
                                                                         : std::strtoul(fallback, nullptr, 0));
    };
    UiTheme t;
    t.background = color("bar.background", "0x1e1e2e");
    t.foreground = color("bar.foreground", "0xcdd6f4");
    t.accent = color("bar.active", "0x89b4fa");
    t.border = color("general.border_color_inactive", "0x45475a");
    t.danger = color("lockscreen.error_color", "0xf38ba8");
    t.surface = Mix(t.background, color("lockscreen.field_color", "0x313244"), 70);
    t.field = Mix(t.background, t.foreground, 4);
    t.surfaceHover = Mix(t.surface, t.foreground, 8);
    t.surfaceActive = Mix(t.surface, t.accent, 32);
    t.muted = Mix(t.foreground, t.background, 28);
    t.accentForeground = ((t.accent >> 16) * 299 + ((t.accent >> 8) & 255) * 587 + (t.accent & 255) * 114) > 145000
                             ? 0x121318
                             : 0xffffff;
    return t;
}

inline std::string NativeFont(const Config& config, int pixels = 14, const char* weight = "")
{
    auto choice = config.GetString("ui.font");
    if (choice.empty() || choice == "auto")
    {
        const auto legacy = config.GetString("general.font");
        choice = (legacy.empty() || legacy == "monospace:pixelsize=14")
            ? "Noto Sans,sans-serif:pixelsize=" + std::to_string(pixels) : legacy;
    }
    if (*weight) choice += std::string(":weight=") + weight;
    return choice;
}
}
