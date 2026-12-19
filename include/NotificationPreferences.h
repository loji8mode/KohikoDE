#pragma once

#include <filesystem>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace Kohiko
{
class Config;

struct NotificationApp
{
    std::string id;
    std::string name;
};

struct NotificationPreferences
{
    bool enabled = true;
    int timeoutMs = 0;
    std::set<std::string> disabled;

    static NotificationPreferences From(const Config&);
    static std::string AppId(std::string_view desktopEntry, std::string_view application);
    bool Allows(const std::string& id) const;
    std::string DisabledList() const;
};

std::string NotificationText(std::string_view text, std::size_t maxBytes, bool multiline = false);
std::filesystem::path NotificationAppsPath();
std::vector<NotificationApp> ReadNotificationApps();
void RememberNotificationApp(std::vector<NotificationApp>& apps, NotificationApp app);
}
