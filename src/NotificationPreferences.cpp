#include "NotificationPreferences.h"
#include "Config.h"
#include "Xdg.h"

#include <glib.h>
#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <unistd.h>

namespace Kohiko
{
namespace
{
constexpr std::size_t MaxApps = 128;

}

std::filesystem::path NotificationAppsPath()
{
    if (const char* state = std::getenv("XDG_STATE_HOME"); state && state[0] == '/')
        return std::filesystem::path(state) / "kohiko" / "notification-apps.tsv";
    auto home = Xdg::Home();
    return home.empty() ? home : home / ".local/state/kohiko/notification-apps.tsv";
}

namespace
{
bool Token(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
           c == '.' || c == '-' || c == '_';
}
}

std::string NotificationText(std::string_view input, std::size_t maxBytes, bool multiline)
{
    if (input.empty()) return {};
    const auto* begin = input.data();
    const auto* end = begin + std::min(input.size(), maxBytes);
    std::string output;
    output.reserve(end - begin);
    for (auto* c = begin; c < end;)
    {
        const auto code = g_utf8_get_char_validated(c, end - c);
        if (code == static_cast<gunichar>(-2)) break;
        if (code == static_cast<gunichar>(-1))
        {
            output += '?';
            ++c;
            continue;
        }
        auto* next = g_utf8_next_char(c);
        if (code == '\n' && multiline)
            output += '\n';
        else if (code == '\n' || code == '\t')
            output += ' ';
        else if (!g_unichar_iscntrl(code) && g_unichar_type(code) != G_UNICODE_FORMAT)
            output.append(c, next - c);
        c = next;
    }
    return output;
}

std::string NotificationPreferences::AppId(std::string_view desktop, std::string_view application)
{
    if (desktop.ends_with(".desktop")) desktop.remove_suffix(8);
    if (!desktop.empty() && desktop.size() <= 160 && desktop.front() != '.' &&
        std::all_of(desktop.begin(), desktop.end(), Token))
        return "desktop:" + std::string(desktop);

    // Preserve UTF-8 identities even when there is no desktop entry. Encode
    // punctuation and non-ASCII bytes so config values remain round-trippable.
    auto name = NotificationText(application, 64);
    std::string id = "name:";
    constexpr char hex[] = "0123456789abcdef";
    for (unsigned char c : name)
    {
        if (Token(c)) id += static_cast<char>(g_ascii_tolower(c));
        else
        {
            id += '%';
            id += hex[c >> 4];
            id += hex[c & 15];
        }
    }
    return id == "name:" ? "name:unknown" : id;
}

NotificationPreferences NotificationPreferences::From(const Config& config)
{
    NotificationPreferences prefs;
    prefs.enabled = config.GetBool("notifications.enabled", true);
    prefs.timeoutMs = std::clamp(config.GetInt("notifications.timeout_ms", 0), 0, 120000);
    std::istringstream fields(config.GetString("notifications.disabled_apps"));
    std::string id;
    while (prefs.disabled.size() < MaxApps && std::getline(fields, id, ','))
        if (id.size() <= 200 && (id.starts_with("name:") || id.starts_with("desktop:")))
            prefs.disabled.insert(id);
    return prefs;
}

bool NotificationPreferences::Allows(const std::string& id) const
{
    return enabled && !disabled.contains(id);
}

std::string NotificationPreferences::DisabledList() const
{
    std::string list;
    for (const auto& id : disabled)
    {
        if (!list.empty()) list += ',';
        list += id;
    }
    return list;
}

std::vector<NotificationApp> ReadNotificationApps()
{
    std::vector<NotificationApp> apps;
    auto path = NotificationAppsPath();
    std::error_code ec;
    if (std::filesystem::file_size(path, ec) > MaxApps * 300 || ec) return apps;
    std::ifstream file(path);
    std::string line;
    while (apps.size() < MaxApps && std::getline(file, line))
    {
        auto split = line.find('\t');
        if (split != line.npos && split <= 200)
            apps.push_back({line.substr(0, split), NotificationText(line.substr(split + 1), 96)});
    }
    return apps;
}

void RememberNotificationApp(std::vector<NotificationApp>& apps, NotificationApp app)
{
    if (apps.size() >= MaxApps || std::any_of(apps.begin(), apps.end(),
            [&](const NotificationApp& seen) { return seen.id == app.id; }))
        return;
    apps.push_back(std::move(app));
    auto path = NotificationAppsPath();
    if (path.empty()) return;
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    if (ec) return;
    std::string temporary = path.string() + ".XXXXXX";
    int fd = mkstemp(temporary.data());
    if (fd < 0) return;
    FILE* file = fdopen(fd, "w");
    if (file)
    {
        bool ok = true;
        for (const auto& entry : apps)
            ok = std::fprintf(file, "%s\t%s\n", entry.id.c_str(), entry.name.c_str()) >= 0 && ok;
        if (std::fclose(file) == 0 && ok) std::filesystem::rename(temporary, path, ec);
    }
    else close(fd);
    std::filesystem::remove(temporary, ec);
}
}
