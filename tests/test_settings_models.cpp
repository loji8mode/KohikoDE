#include "AutostartPlan.h"
#include "KeyboardLayoutConfig.h"
#include "KeyCombo.h"
#include "SettingsDialogs.h"
#include "WallpaperRuleConfig.h"

#include <algorithm>
#include <cassert>
#include <clocale>
#include <cstdlib>
#include <iostream>

using namespace Kohiko;

int main()
{
    setenv("TZ", "UTC", 1);
    tzset();
    std::setlocale(LC_TIME, "C");
    std::tm time{};
    time.tm_year = 126;
    time.tm_mon = 11;
    time.tm_mday = 20;
    time.tm_hour = 14;
    time.tm_min = 35;
    time.tm_sec = 8;
    const auto now = std::mktime(&time);
    assert(ClockFormats(false).size() == 4);
    assert(ClockFormats(true).size() == 6);
    assert(FormatSettingsTime("%H:%M", now) == "14:35");
    assert(FormatSettingsTime("%I:%M:%S %p", now) == "02:35:08 PM");
    assert(FormatSettingsTime("%A, %d %B %Y", now) == "Sunday, 20 December 2026");
    assert(ValidateClockFormat("Clock %% %-H:%M (%Z)").empty());
    assert(!ValidateClockFormat("%Q").empty() && !ValidateClockFormat("Clock %").empty());
    assert(!ValidateClockFormat("%H%n%M").empty());

    const auto groups = ParseKeyboardLayouts("us, ua, de", ",phonetic,");
    assert(groups.size() == 3 && groups[0].variant.empty() && groups[1].variant == "phonetic");
    assert(SerializeKeyboardLayouts(groups) == "us,ua,de");
    assert(SerializeKeyboardLayouts(groups, true) == ",phonetic");
    const auto args = KeyboardMapArguments({"evdev", "pc105", "grp:alt_shift_toggle,compose:ralt", groups},
                                          groups, "grp:ctrl_shift_toggle,compose:ralt");
    assert(std::count(args.begin(), args.end(), "compose:ralt") == 1);
    assert(std::find(args.begin(), args.end(), "grp:ctrl_shift_toggle") != args.end());
    assert(std::find(args.begin(), args.end(), "grp:alt_shift_toggle") == args.end());
    assert(KeyboardMapArguments({}, {groups.front()}, "grp:ctrl_shift_toggle").size() == 7);
    assert(!ValidKeyboardToken("us;anything") && ValidKeyboardToken("grp:ctrl_shift_toggle"));
    assert(ResolveBindingKeysym("RETURN") == ResolveBindingKeysym("Return"));
    assert(ResolveBindingButton("BTN5") == 5 && ResolveBindingButton("BTN6") == 0);
    assert(ParseCombo("SUPER+CTRL+Alt+Shift+F1").modifiers == (Mod4Mask | ControlMask | Mod1Mask | ShiftMask));

    StartupEntry custom{false, 3, StartupMode::Minimized, false, "VALUE=a,b app --title \"Two words\""};
    auto parsed = ParseStartupEntry(SerializeStartupEntry(custom));
    assert(parsed && !parsed->enabled && parsed->target == custom.target && parsed->mode == custom.mode);
    assert(!ParseStartupEntry("1,90,normal,app,app.desktop"));
    assert(!ParseStartupEntry("1,0,tray,command,app"));
    AutostartInputs startup;
    startup.workspacePrograms = {{3, "app"}};
    startup.programs = {"app", "term"};
    startup.xdgEntries = {{"com.App", "app --old"}, {"org.Flatpak", "flatpak run org.Flatpak"}};
    startup.managed = {{StartupEntry{true, 2, StartupMode::Normal, true, "com.App.desktop"}, "app"},
                       {StartupEntry{false, 0, StartupMode::Normal, true, "org.Flatpak.desktop"}, "flatpak"}};
    const auto plan = PlanAutostart(startup);
    assert(plan.launch.size() == 2 && plan.launch.front().desktopId == "com.App.desktop");
    assert(plan.launch.front().workspace == 2 && plan.launch.back().command == "term");
    assert(plan.skipped.size() == 4);

    const WallpaperOverride selected{"DP-1", "/tmp/walls/red, blue.png", "fit", {"future-option=keep"}};
    const auto restored = ParseWallpaperOverride(SerializeWallpaperOverride(selected));
    assert(restored && restored->path == selected.path && restored->mode == "fit" &&
           restored->additional == selected.additional);
    auto previous = ParseWallpaperOverride("HDMI-1,path=/tmp/old picture.png");
    assert(previous && previous->mode.empty() && previous->target == "HDMI-1");
    assert(!ParseWallpaperOverride("HDMI-1,mode=fit"));
    std::cout << "PASS: formats, XKB variant ordering and option preservation, shortcut aliases, typed startup and wallpaper rules\n";
}
