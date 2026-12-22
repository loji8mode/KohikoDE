#include "Applications.h"
#include "AtomicFile.h"
#include "DesktopEntry.h"
#include "Utils.h"
#include "Xdg.h"

#include <gio/gdesktopappinfo.h>

#include <algorithm>
#include <filesystem>
#include <map>
#include <cstring>
#include <memory>
#include <set>
#include <stdexcept>
#include <string_view>

namespace Kohiko::Applications
{
namespace
{
namespace fs = std::filesystem;
using Error = std::runtime_error;
template<class T> using Object = std::unique_ptr<T, decltype(&g_object_unref)>;

template<class T> Object<T> Own(T* object)
{
    return {object, g_object_unref};
}

std::string Take(char* raw)
{
    std::string text = raw ? raw : "";
    g_free(raw);
    return text;
}

Error Failure(GError* error, const std::string& fallback)
{
    std::string message = error ? error->message : fallback;
    g_clear_error(&error);
    return Error(message);
}

bool ValidType(const std::string& type)
{
    auto slash = type.find('/');
    return slash > 0 && slash < type.size() - 1 && slash == type.rfind('/') &&
        type.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789!#$&^_+.-/") == type.npos;
}

bool ValidId(const std::string& id)
{
    return id.ends_with(".desktop") && id.size() > 8 &&
        id.find_first_of("/;\r\n\t") == id.npos;
}

// Resolve using the native association database. This includes user additions,
// removed associations, desktop-specific defaults and MIME inheritance.
std::set<std::string> Associated(const std::string& type)
{
    std::set<std::string> ids;
    GList* list = g_app_info_get_all_for_type(type.c_str());
    for (GList* it = list; it; it = it->next)
        if (auto id = g_app_info_get_id(G_APP_INFO(it->data))) ids.insert(id);
    g_list_free_full(list, g_object_unref);
    return ids;
}

bool Recursive(const char* program)
{
    if (!program) return false;
    auto name = fs::path(program).filename();
    return name == "kohiko-open" || name == "xdg-open" || name == "gio" ||
           name == "gvfs-open" || name == "gnome-open" || name == "sensible-browser";
}

// GIO expands field codes as argv. Do not let a desktop file hand a
// substituted target back to the opener, or make it interpreter source.
bool SafeHandler(GDesktopAppInfo* info)
{
    auto line = g_app_info_get_commandline(G_APP_INFO(info));
    if (!line) return g_desktop_app_info_get_boolean(info, "DBusActivatable");
    if (!ValidDesktopExec(line)) return false;
    char** raw = nullptr;
    if (!g_shell_parse_argv(line, nullptr, &raw, nullptr)) return false;
    std::unique_ptr<char*, decltype(&g_strfreev)> words(raw, g_strfreev);
    int program = 0;
    if (fs::path(raw[0]).filename() == "env")
    {
        ++program;
        while (raw[program] && (raw[program][0] == '-' || std::strchr(raw[program], '='))) ++program;
    }
    if (!raw[program] || Recursive(raw[program])) return false;
    const auto name = fs::path(raw[program]).filename().string();
    if (name == "sh" || name == "bash" || name == "zsh" || name == "fish" ||
        name == "dash" || name == "ksh" || name == "eval") return false;
    for (int i = program + 1; raw[i]; ++i)
    {
        std::string_view argument(raw[i]);
        if ((argument == "-c" || argument == "-e" || argument == "--eval") && raw[i+1] &&
            std::string_view(raw[i+1]).find('%') != std::string_view::npos) return false;
    }
    return true;
}

bool Eligible(GDesktopAppInfo* info)
{
    return info && !g_desktop_app_info_get_is_hidden(info) &&
        g_desktop_app_info_get_show_in(info, nullptr) && SafeHandler(info);
}

void GuardDispatch(GAppLaunchContext* context, const std::string& id, const std::vector<Target>& targets)
{
    if (targets.empty()) return;
    // Also bound indirect cycles through wrapper scripts. Children inherit
    // a short-lived chain of desktop IDs, never the opened URLs.
    auto now = g_get_monotonic_time() / G_USEC_PER_SEC;
    const char* start = g_getenv("KOHIKO_OPEN_TIME");
    const char* chain = g_getenv("KOHIKO_OPEN_CHAIN");
    auto first = start ? g_ascii_strtoll(start, nullptr, 10) : 0;
    std::string history = ";";
    if (chain && first > 0 && first <= now && now - first < 5)
        history = chain;
    else first = now;
    if (history.find(";" + id + ";") != std::string::npos ||
        std::count(history.begin(), history.end(), ';') > 8)
        throw Error("Recursive open handler");
    g_app_launch_context_setenv(context, "KOHIKO_OPEN_TIME", std::to_string(first).c_str());
    g_app_launch_context_setenv(context, "KOHIKO_OPEN_CHAIN", (history + id + ";").c_str());
}

std::string Lookup(const std::string& type)
{
    if (!ValidType(type)) throw Error("Invalid MIME type");
    auto app = Own(g_app_info_get_default_for_type(type.c_str(), FALSE));
    if (app && G_IS_DESKTOP_APP_INFO(app.get()) && Eligible(G_DESKTOP_APP_INFO(app.get())))
        if (auto id = g_app_info_get_id(app.get()); id && ValidId(id)) return id;
    return {};
}

fs::path UserFile(const std::string& type)
{
    fs::path dir(g_get_user_config_dir());
    if (!dir.is_absolute()) throw Error("XDG configuration directory must be absolute");
    for (auto desktop : Utils::Split(g_getenv("XDG_CURRENT_DESKTOP"), ':'))
    {
        if (desktop.empty() || desktop.find('/') != desktop.npos) continue;
        auto path = dir / (Utils::Lower(desktop) + "-mimeapps.list");
        if (!fs::exists(path)) continue;
        std::unique_ptr<GKeyFile, decltype(&g_key_file_unref)> file(g_key_file_new(), g_key_file_unref);
        if (!g_key_file_load_from_file(file.get(), path.c_str(), G_KEY_FILE_NONE, nullptr))
            throw Error("Cannot read " + path.string());
        if (g_key_file_has_key(file.get(), "Default Applications", type.c_str(), nullptr)) return path;
    }
    return dir / "mimeapps.list";
}

// An existing desktop-specific user override wins over mimeapps.list.
// Re-read on save. Keep comments, other defaults, groups and fallbacks.
void WriteDefaults(const fs::path& path, const std::string& id, const std::vector<std::string>& types)
{
    fs::create_directories(path.parent_path());
    std::unique_ptr<GKeyFile, decltype(&g_key_file_unref)> file(g_key_file_new(), g_key_file_unref);
    auto flags = GKeyFileFlags(G_KEY_FILE_KEEP_COMMENTS | G_KEY_FILE_KEEP_TRANSLATIONS);
    if (fs::is_symlink(path)) throw Error("Refusing to replace linked preferences at " + path.string());
    if (fs::exists(path) && !g_key_file_load_from_file(file.get(), path.c_str(), flags, nullptr))
        throw Error("Invalid preferences at " + path.string());
    auto edit = [&](const char* group, const std::string& type, bool remove) {
        auto list = g_key_file_get_string_list(file.get(), group, type.c_str(), nullptr, nullptr);
        std::vector<const char*> result;
        if (!remove) result.push_back(id.c_str());
        for (int i = 0; list && list[i]; ++i)
            if (*list[i] && id != list[i]) result.push_back(list[i]);
        if (!result.empty())
            g_key_file_set_string_list(file.get(), group, type.c_str(), result.data(), result.size());
        else if (list)
            g_key_file_remove_key(file.get(), group, type.c_str(), nullptr);
        g_strfreev(list);
    };
    for (const auto& type : types)
    {
        edit("Default Applications", type, false);
        if (path.filename() == "mimeapps.list")
        {
            edit("Added Associations", type, false);
            edit("Removed Associations", type, true);
        }
    }
    auto data = Take(g_key_file_to_data(file.get(), nullptr, nullptr));
    if (data.empty() || !AtomicWrite(path, data)) throw Error("Cannot save " + path.string());
}

bool HasHandler(const std::vector<Handler>& handlers, const std::string& id)
{
    return std::any_of(handlers.begin(), handlers.end(), [&](auto& h) { return h.id == id; });
}

Object<GDesktopAppInfo> Resolve(const std::string& id, bool autostart)
{
    if (!ValidId(id)) throw Error("Expected a desktop file ID");
    if (!autostart) return Own(g_desktop_app_info_new(id.c_str()));
    for (const auto& dir : Xdg::AutostartDirs())
    {
        auto path = dir / id;
        if (!fs::exists(path)) continue;
        auto entry = ParseDesktopFile(path, 0);
        if (!entry || !ShouldAutostart(*entry)) break;
        return Own(g_desktop_app_info_new_from_filename(path.c_str()));
    }
    return Own<GDesktopAppInfo>(nullptr);
}

// A D-Bus launch must reach the application before a short-lived CLI exits.
// Never retry a timeout via Exec, which could open the request twice.
bool Activate(const std::string& id, const std::vector<Target>& targets, const std::string& action)
{
    auto name = id.substr(0, id.size() - 8);
    if (!g_application_id_is_valid(name.c_str())) return false;
    std::string path = "/" + name;
    std::replace(path.begin(), path.end(), '.', '/');
    std::replace(path.begin(), path.end(), '-', '_');
    auto bus = Own(g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, nullptr));
    if (!bus) return false;
    GVariantBuilder platform;
    g_variant_builder_init(&platform, G_VARIANT_TYPE_VARDICT);
    const char* method = "Activate";
    GVariant* args;
    if (!action.empty())
    {
        method = "ActivateAction";
        args = g_variant_new("(sava{sv})", action.c_str(), nullptr, &platform);
    }
    else if (!targets.empty())
    {
        method = "Open";
        GVariantBuilder uris;
        g_variant_builder_init(&uris, G_VARIANT_TYPE_STRING_ARRAY);
        for (auto& item : targets) g_variant_builder_add(&uris, "s", item.uri.c_str());
        args = g_variant_new("(asa{sv})", &uris, &platform);
    }
    else args = g_variant_new("(a{sv})", &platform);
    GError* error = nullptr;
    auto reply = g_dbus_connection_call_sync(bus.get(), name.c_str(), path.c_str(),
        "org.freedesktop.Application", method, args, nullptr, G_DBUS_CALL_FLAGS_NONE, 10000, nullptr, &error);
    if (reply)
    {
        g_variant_unref(reply);
        return true;
    }
    if (!g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_SERVICE_UNKNOWN) &&
        !g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD))
        throw Failure(error, "D-Bus activation failed");
    g_clear_error(&error);
    return false;
}
}

Target Identify(const std::string& input)
{
    if (input.empty()) throw Error("Empty open target");
    auto scheme = Utils::Lower(Take(g_uri_parse_scheme(input.c_str())));
    if (!scheme.empty() && scheme != "file")
    {
        if (input.find_first_of("\r\n") != input.npos ||
            !g_utf8_validate(input.c_str(), -1, nullptr)) throw Error("Invalid URI");
        // Preserve existing percent escapes, delimiters and UTF-8. Encode
        // spaces once so the URI remains usable by strict browser clients.
        auto uri = Take(g_uri_escape_string(input.c_str(), ":/?#[]@!$&'()*+,;=%", true));
        if ((scheme == "http" || scheme == "https"))
        {
            auto parsed = g_uri_parse(uri.c_str(), G_URI_FLAGS_ENCODED, nullptr);
            bool valid = parsed && g_uri_get_host(parsed) && *g_uri_get_host(parsed);
            if (parsed) g_uri_unref(parsed);
            if (!valid) throw Error("Web URI has no valid host");
        }
        return {uri, "x-scheme-handler/" + scheme};
    }
    auto file = Own(scheme.empty() ? g_file_new_for_path(input.c_str()) : g_file_new_for_uri(input.c_str()));
    if (!g_file_is_native(file.get())) throw Error("Unsupported file URI");
    GError* error = nullptr;
    auto info = Own(g_file_query_info(file.get(), G_FILE_ATTRIBUTE_STANDARD_CONTENT_TYPE,
        G_FILE_QUERY_INFO_NONE, nullptr, &error));
    if (!info) throw Failure(error, "Cannot identify local file");
    auto type = g_file_info_get_content_type(info.get());
    if (!type) throw Error("Unknown content type");
    return {Take(g_file_get_uri(file.get())), type};
}

std::vector<Handler> Compatible(const std::vector<IndexedApp>& apps, const std::string& type)
{
    if (!ValidType(type)) throw Error("Invalid MIME type");
    auto ids = Associated(type);
    auto current = Lookup(type);
    std::vector<Handler> result;
    for (const auto& app : apps)
    {
        std::string id = app.desktopId + ".desktop";
        if (Recursive(app.execBinary.c_str())) continue;
        if (id != current && !ids.contains(id) &&
            std::find(app.mimeTypes.begin(), app.mimeTypes.end(), type) == app.mimeTypes.end()) continue;
        auto info = Resolve(id, false);
        if (Eligible(info.get())) result.push_back({id, app.name, app.iconPath});
    }
    return result;
}

std::string Default(const std::string& type)
{
    return Lookup(type);
}

std::vector<Choice> Preferences()
{
    const auto apps = AppIndex::Catalog(true, false);
    std::vector<Choice> result;
    auto add = [&](std::string label, std::string type) {
        auto handlers = Compatible(apps, type);
        auto current = Lookup(type);
        result.push_back({label, {type}, std::move(handlers), current});
    };
    add("Web browser (HTTPS)", "x-scheme-handler/https");
    add("Web browser (HTTP)", "x-scheme-handler/http");
    add("File manager", "inode/directory");
    add("Text editor", "text/plain");
    add("Image viewer (PNG)", "image/png");
    add("Image viewer (JPEG)", "image/jpeg");
    add("Audio player (MP3)", "audio/mpeg");
    add("Video player (MP4)", "video/mp4");
    add("PDF viewer", "application/pdf");
    add("Email client", "x-scheme-handler/mailto");
    add("HTML documents", "text/html");
    add("ZIP archives", "application/zip");
    add("OpenDocument text", "application/vnd.oasis.opendocument.text");
    return result;
}

void SetDefault(const std::string& id, const std::vector<std::string>& types)
{
    if (!ValidId(id) || types.empty()) throw Error("Missing application or MIME type");
    auto apps = AppIndex::Catalog(true, false);
    std::map<fs::path, std::vector<std::string>> edits;
    for (auto& type : types)
    {
        if (!HasHandler(Compatible(apps, type), id)) throw Error("Incompatible application for " + type);
        edits[UserFile(type)].push_back(type);
    }
    for (auto& [path, group] : edits) WriteDefaults(path, id, group);
}

StartupSupport InspectStartup(const std::string& id)
{
    if (!ValidId(id)) return {};
    auto app = Resolve(id, false);
    if (!app || g_desktop_app_info_get_is_hidden(app.get())) return {};
    StartupSupport result;
    if (auto exec = g_app_info_get_executable(G_APP_INFO(app.get())))
        result.executable = Utils::Lower(fs::path(exec).filename().string());
    result.canTrackProcess = !result.executable.empty() &&
        !g_desktop_app_info_get_boolean(app.get(), "DBusActivatable") &&
        !g_desktop_app_info_get_boolean(app.get(), "Terminal");
    if (Utils::Lower(id) == "hikoplayer.desktop" && result.executable == "hikoplayer")
        result.trayExecutable = Take(g_find_program_in_path("hikoplayer-mini"));
    return result;
}

std::vector<long> LaunchStartupProcess(const std::string& id, const std::string& display)
{
    auto app = Resolve(id, false);
    if (!app || g_desktop_app_info_get_is_hidden(app.get()) ||
        !g_desktop_app_info_get_show_in(app.get(), nullptr))
        throw Error("Application is unavailable: " + id);
    if (auto exec = g_app_info_get_commandline(G_APP_INFO(app.get())); !exec || !ValidDesktopExec(exec))
        throw Error("Application does not provide a valid startup command");
    auto context = Own(g_app_launch_context_new());
    g_app_launch_context_setenv(context.get(), "DISPLAY", display.c_str());
    std::vector<long> pids;
    GError* error = nullptr;
    if (!g_desktop_app_info_launch_uris_as_manager(app.get(), nullptr, context.get(), G_SPAWN_SEARCH_PATH,
            nullptr, nullptr, +[](GDesktopAppInfo*, GPid pid, gpointer target)
            {
                static_cast<std::vector<long>*>(target)->push_back(pid);
            }, &pids, &error))
        throw Failure(error, "Could not launch " + id);
    return pids;
}

void Launch(const std::string& id, const std::vector<Target>& targets, const std::string& action, bool autostart)
{
    auto info = Resolve(id, autostart);
    if (!info || g_desktop_app_info_get_is_hidden(info.get()) ||
        !g_desktop_app_info_get_show_in(info.get(), nullptr))
        throw Error("Application is unavailable: " + id);
    if (auto exec = g_app_info_get_commandline(G_APP_INFO(info.get())); exec && !ValidDesktopExec(exec))
        throw Error("Invalid desktop Exec field code");
    if (!action.empty() && !g_strv_contains(g_desktop_app_info_list_actions(info.get()), action.c_str()))
        throw Error("Unknown desktop action");
    if (!targets.empty() && !Eligible(info.get())) throw Error("Recursive open handler");
    if (g_desktop_app_info_get_boolean(info.get(), "DBusActivatable"))
    {
        if (Activate(id, targets, action)) return;
        // Suppress a second asynchronous D-Bus attempt by GLib on fallback.
        std::unique_ptr<GKeyFile, decltype(&g_key_file_unref)> key(g_key_file_new(), g_key_file_unref);
        auto path = g_desktop_app_info_get_filename(info.get());
        if (!path || !g_key_file_load_from_file(key.get(), path, G_KEY_FILE_NONE, nullptr))
            throw Error("No desktop activation fallback");
        g_key_file_set_boolean(key.get(), "Desktop Entry", "DBusActivatable", FALSE);
        info = Own(g_desktop_app_info_new_from_keyfile(key.get()));
        if (!info || (!targets.empty() && !Eligible(info.get())))
            throw Error("No available desktop activation fallback");
    }
    auto* app = G_APP_INFO(info.get());
    if (!g_app_info_get_commandline(app)) throw Error("Application has no available activation method");
    if (!action.empty())
    {
        g_desktop_app_info_launch_action(info.get(), action.c_str(), nullptr);
        return;
    }
    auto context = Own(g_app_launch_context_new());
    GuardDispatch(context.get(), id, targets);
    GList* uris = nullptr;
    for (auto& target : targets)
        uris = g_list_prepend(uris, const_cast<char*>(target.uri.c_str()));
    GError* error = nullptr;
    uris = g_list_reverse(uris);
    bool ok = g_app_info_launch_uris(app, uris, context.get(), &error);
    g_list_free(uris);
    if (!ok) throw Failure(error, "Launch failed");
}

void Open(const std::vector<Target>& targets, const std::string& selected, bool remember)
{
    if (targets.empty()) throw Error("Missing file or URI");
    if (remember && selected.empty()) throw Error("Select an application to remember");
    std::map<std::string, std::vector<Target>> groups;
    std::vector<std::string> types;
    std::vector<IndexedApp> apps;
    if (!selected.empty()) apps = AppIndex::Catalog(true, false);
    for (const auto& item : targets)
    {
        std::string id = selected.empty() ? Default(item.type) : selected;
        if (id.empty()) throw Error("No application for " + item.type);
        if (!selected.empty() && !HasHandler(Compatible(apps, item.type), id))
            throw Error("Incompatible application for " + item.type);
        groups[id].push_back(item);
        types.push_back(item.type);
    }
    for (auto& [id, items] : groups) Launch(id, items);
    if (remember) SetDefault(selected, types);
}
}
