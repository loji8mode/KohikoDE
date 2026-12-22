#include "DesktopEntry.h"

#include <glib.h>
#include <memory>
#include "Utils.h"

#include <unistd.h>

#include <array>
#include <cstdlib>

namespace Kohiko
{

namespace
{

constexpr const char* kGroup = "Desktop Entry";

std::string Take(char* value)
{
    std::string text = value ? value : "";
    g_free(value);
    return text;
}
}

static std::string Program(const std::string& exec)
{
    char** argv = nullptr;
    if (!g_shell_parse_argv(exec.c_str(), nullptr, &argv, nullptr))
        return {};
    std::string binary = argv[0];
    g_strfreev(argv);
    return binary;
}

std::string DesktopEntry::ExecBinary() const
{
    return std::filesystem::path(Program(exec)).filename().string();
}

bool ValidDesktopExec(const std::string& exec)
{
    // Unknown field codes are invalid. A literal percent is written %%.
    int inputs = 0;
    for (size_t i = 0; i < exec.size(); ++i)
    {
        if (exec[i] != '%') continue;
        if (++i == exec.size() || std::string_view("fFuUick%dDnNvm").find(exec[i]) == std::string_view::npos)
            return false;
        if (std::string_view("fFuU").find(exec[i]) != std::string_view::npos && ++inputs > 1)
            return false;
    }
    return true;
}

std::optional<DesktopEntry> ParseDesktopFile(const std::filesystem::path& path, int priority)
{
    std::unique_ptr<GKeyFile, decltype(&g_key_file_unref)> ini(g_key_file_new(), g_key_file_unref);
    auto* file = ini.get();
    if (!g_key_file_load_from_file(file, path.c_str(), G_KEY_FILE_NONE, nullptr) ||
        !g_key_file_has_group(file, kGroup))
        return std::nullopt;

    auto text = [&](const char* key) { return Take(g_key_file_get_string(file, kGroup, key, nullptr)); };
    auto localized = [&](const char* key) {
        return Take(g_key_file_get_locale_string(file, kGroup, key, nullptr, nullptr));
    };
    auto list = [&](const char* key) {
        char** values = g_key_file_get_locale_string_list(file, kGroup, key, nullptr, nullptr, nullptr);
        std::vector<std::string> result;
        for (int i = 0; values && values[i]; ++i)
            if (*values[i]) result.emplace_back(values[i]);
        g_strfreev(values);
        return result;
    };
    auto flag = [&](const char* key) { return g_key_file_get_boolean(file, kGroup, key, nullptr); };
    DesktopEntry entry;
    entry.desktopId = path.stem().string();
    entry.sourcePath = path.string();
    entry.sourcePriority = priority;
    entry.type = text("Type");
    entry.name = localized("Name");
    entry.originalName = text("Name");
    entry.genericName = localized("GenericName");
    entry.comment = localized("Comment");
    entry.icon = text("Icon");
    entry.startupWMClass = text("StartupWMClass");
    entry.tryExec = text("TryExec");
    entry.exec = text("Exec");
    entry.noDisplay = flag("NoDisplay");
    entry.hidden = flag("Hidden");
    entry.terminal = flag("Terminal");
    entry.activatable = flag("DBusActivatable");
    entry.autostartEnabled = !g_key_file_has_key(file, kGroup, "X-GNOME-Autostart-enabled", nullptr) ||
                              flag("X-GNOME-Autostart-enabled");
    entry.categories = list("Categories");
    entry.keywords = list("Keywords");
    entry.onlyShowIn = list("OnlyShowIn");
    entry.notShowIn = list("NotShowIn");
    entry.mimeTypes = list("MimeType");
    return entry;
}

namespace
{

// The session exports a colon-separated desktop list.
std::vector<std::string> CurrentDesktopNames()
{
    const char* raw = std::getenv("XDG_CURRENT_DESKTOP");

    if (!raw || raw[0] == '\0')
        return {};

    return Utils::Split(raw, ':');
}

bool ListContainsAny(
    const std::vector<std::string>& haystack,
    const std::vector<std::string>& needles)
{
    for (const auto& hay : haystack)
    {
        for (const auto& needle : needles)
        {
            if (Utils::Lower(hay) == Utils::Lower(needle))
                return true;
        }
    }

    return false;
}

bool PassesShowIn(
    const DesktopEntry& entry)
{
    std::vector<std::string> current = CurrentDesktopNames();

    if (current.empty())
        return true; // can't tell what desktop this is - don't second-guess the entry

    if (!entry.onlyShowIn.empty() && !ListContainsAny(entry.onlyShowIn, current))
        return false;

    if (!entry.notShowIn.empty() && ListContainsAny(entry.notShowIn, current))
        return false;

    return true;
}

// TryExec=, per spec: "a generic name of an executable... or its full
// path. If the path is not absolute, the file is looked up in the
// $PATH environment variable. If the file is not present or if it is
// not executable, the entry may be ignored." An empty tryExec means
// the key was never set at all, which is not the same thing as it
// being set-but-unresolvable - callers check emptiness separately
// (see ShouldAutostart()), so this only has to handle the "some value
// was given" case.
bool TryExecFound(
    const std::string& tryExec)
{
    if (tryExec.empty()) return false;
    return !Take(g_find_program_in_path(tryExec.c_str())).empty();
}

}

bool ShouldDisplay(
    const DesktopEntry& entry,
    bool includeHiddenNoDisplay)
{
    if (entry.type != "Application")
        return false;

    if (entry.hidden || (entry.noDisplay && !includeHiddenNoDisplay) || entry.name.empty())
        return false;

    if (!ValidDesktopExec(entry.exec) || (!entry.activatable && (entry.exec.empty() || !TryExecFound(Program(entry.exec)))) ||
        (!entry.tryExec.empty() && !TryExecFound(entry.tryExec)))
        return false;

    if (!PassesShowIn(entry))
        return false;

    return true;
}

bool ShouldAutostart(
    const DesktopEntry& entry)
{
    if (entry.type != "Application")
        return false;

    if (entry.hidden)
        return false; // deliberately NOT noDisplay too - see this function's header comment

    if (!ValidDesktopExec(entry.exec) || (entry.exec.empty() && !entry.activatable))
        return false;

    if (!entry.autostartEnabled)
        return false;

    if (!entry.tryExec.empty() && !TryExecFound(entry.tryExec))
        return false;

    if (!PassesShowIn(entry))
        return false;

    return true;
}

bool LooksLikeHelperEntry(
    const DesktopEntry& entry)
{
    // Narrow, deliberately conservative substring patterns for the
    // handful of non-app helper .desktop files that are still
    // NoDisplay=false in the wild (most of the ones the task lists -
    // MIME handlers, Electron auto-updaters, uninstallers - already
    // ship with NoDisplay=true and are caught by ShouldDisplay()
    // instead). Matched against the desktop ID and the Exec binary
    // name, both lower-cased.
    static constexpr std::array<const char*, 12> kPatterns =
    {
        "uninstall",
        "-updater",
        "update-notifier",
        "mimeinfo",
        "mimehandler",
        "-migration",
        "software-properties",
        "-firstrun",
        "-first-run",
        "print-applet",
        "-crash-report",
        "xdg-desktop-portal",
    };

    std::string haystack =
        Utils::Lower(entry.desktopId) + " " +
        Utils::Lower(entry.ExecBinary());

    for (const char* pattern : kPatterns)
    {
        if (haystack.find(pattern) != std::string::npos)
            return true;
    }

    return false;
}

}
