#include "AppIndex.h"
#include "AtomicFile.h"
#include <unordered_set>
#include <cstdlib>

#include "DesktopEntry.h"
#include "IconResolver.h"
#include "Utils.h"
#include "Xdg.h"

#include <algorithm>
#include <array>
#include <fstream>
#include <sstream>
#include <system_error>
#include <unordered_map>

namespace Kohiko::AppIndex
{

namespace
{

namespace fs = std::filesystem;

// ---------------------------------------------------------------
// Step 1: parse every .desktop file in every application directory,
// in priority order, dropping anything ShouldDisplay()/
// LooksLikeHelperEntry() says isn't a real, launchable application.
// ---------------------------------------------------------------

// freedesktop desktop-id: the path from the applications/ directory
// down to the file, with '/' replaced by '-' and ".desktop" dropped -
// e.g. applications/kde4/foo.desktop -> "kde4-foo". Nearly everything
// lives directly under applications/, where this is just the
// filename stem, but a handful of desktop environments do nest.
std::string ComputeDesktopId(
    const fs::path& base,
    const fs::path& file)
{
    fs::path relative = file.lexically_relative(base);
    std::string id = relative.string();

    for (char& c : id)
    {
        if (c == '/')
            c = '-';
    }

    constexpr std::string_view suffix = ".desktop";

    if (id.size() > suffix.size())
        id.erase(id.size() - suffix.size());

    return id;
}

// Step 4: a minimal AppStream reader - not a general XML parser, just
// enough tag-scraping to pull <id>/<name>/<summary> out of the simple,
// non-nested elements every metainfo.xml file has (see
// Xdg::AppStreamDirs()). Used to fill in a better Comment when a
// .desktop file's own is missing, and nothing else - deliberately
// small given how narrow that one use is.
// ---------------------------------------------------------------

struct AppStreamInfo
{
    std::string summary;
};

std::string ExtractTagContent(
    const std::string& xml,
    const std::string& tag)
{
    std::string openPrefix = "<" + tag;
    std::string closeTag = "</" + tag + ">";

    std::size_t openStart = xml.find(openPrefix);

    // Skip past any occurrence that isn't really this tag (e.g. "<id"
    // inside "<identifier") and any translated variant carrying an
    // xml:lang attribute - only the bare, untranslated tag is wanted.
    while (openStart != std::string::npos)
    {
        std::size_t afterName = openStart + openPrefix.size();
        char next = afterName < xml.size() ? xml[afterName] : '\0';

        std::size_t openEnd = xml.find('>', openStart);

        if (openEnd == std::string::npos)
            return "";

        bool exactTag = (next == '>' || next == ' ' || next == '/');
        bool translated = xml.substr(afterName, openEnd - afterName).find("xml:lang") != std::string::npos;

        if (exactTag && !translated)
        {
            std::size_t closeStart = xml.find(closeTag, openEnd);

            if (closeStart == std::string::npos)
                return "";

            return Utils::Trim(xml.substr(openEnd + 1, closeStart - openEnd - 1));
        }

        openStart = xml.find(openPrefix, openStart + 1);
    }

    return "";
}

std::string NormalizeAppStreamId(
    std::string id)
{
    constexpr std::string_view suffix = ".desktop";

    if (id.size() > suffix.size() &&
        id.compare(id.size() - suffix.size(), suffix.size(), suffix) == 0)
    {
        id.erase(id.size() - suffix.size());
    }

    return id;
}

std::unordered_map<std::string, AppStreamInfo> ScanAppStream()
{
    std::unordered_map<std::string, AppStreamInfo> result;

    for (const auto& dir : Xdg::AppStreamDirs())
    {
        std::error_code ec;

        if (!fs::exists(dir, ec) || ec)
            continue;

        for (const auto& entry : fs::directory_iterator(dir, ec))
        {
            if (ec)
                break;

            if (entry.path().extension() != ".xml")
                continue;

            std::ifstream file(entry.path());

            if (!file.is_open())
                continue;

            std::stringstream buffer;
            buffer << file.rdbuf();
            std::string xml = buffer.str();

            std::string id = ExtractTagContent(xml, "id");

            if (id.empty())
                continue;

            std::string summary = ExtractTagContent(xml, "summary");

            if (summary.empty())
                continue;

            result.emplace(NormalizeAppStreamId(id), AppStreamInfo{summary});
        }
    }

    return result;
}

// ---------------------------------------------------------------
using Time = fs::file_time_type;

Time Modified(const fs::path& path)
{
    std::error_code ec;
    auto time = fs::last_write_time(path, ec);
    return ec ? Time{} : time;
}

std::string Context()
{
    std::string result = "context";
    for (auto key : {"LANG", "LANGUAGE", "LC_MESSAGES", "LC_ALL", "XDG_CURRENT_DESKTOP", "PATH", "HOME"})
    {
        result += ":";
        if (auto value = std::getenv(key)) result += value;
    }
    for (auto& dir : Xdg::ApplicationDirs()) result += ":" + dir.string();
    if (auto path = std::getenv("PATH"))
        for (const auto& dir : Utils::Split(path, ':'))
            if (dir.starts_with("/"))
                result += ":" + std::to_string(Modified(dir).time_since_epoch().count());
    return result;
}

void Filter(std::vector<IndexedApp>& apps, bool includeNoDisplay, bool strict)
{
    std::erase_if(apps, [&](const auto& app) {
        return (!includeNoDisplay && app.noDisplay) || (strict && app.helper);
    });
}

std::vector<IndexedApp> Update(const std::vector<IndexedApp>& previous,
    const std::vector<DirStamp>& old, const std::vector<DirStamp>& now)
{
    std::unordered_map<std::string, const IndexedApp*> reusable;
    std::unordered_map<std::string, Time> times;
    if (!old.empty() && old.front().path == now.front().path)
    {
        for (auto& stamp : old) times.emplace(stamp.path, stamp.mtime);
        for (auto& app : previous) reusable.emplace(app.sourcePath, &app);
    }
    auto dirs = Xdg::ApplicationDirs();
    std::unordered_set<std::string> seen;
    std::vector<IndexedApp> apps;

    std::optional<std::unordered_map<std::string, AppStreamInfo>> summaries;
    for (size_t i = 1; i < now.size(); ++i)
    {
        const auto& stamp = now[i];
        if (!stamp.path.ends_with(".desktop")) continue;
        size_t priority = 0;
        while (priority < dirs.size() && !stamp.path.starts_with(dirs[priority].string() + "/"))
            ++priority;
        if (priority == dirs.size()) continue;
        auto id = ComputeDesktopId(dirs[priority], stamp.path);
        // Claim the ID before parsing. Hidden=true is a tombstone.
        if (!seen.insert(id).second) continue;
        auto cached = reusable.find(stamp.path);
        if (cached != reusable.end() && times[stamp.path] == stamp.mtime)
        {
            apps.push_back(*cached->second);
            continue;
        }
        auto entry = ParseDesktopFile(stamp.path, priority);
        if (!entry || !ShouldDisplay(*entry, true)) continue;
        entry->desktopId = id;
        IndexedApp app;
        app.desktopId = id;
        app.sourcePath = stamp.path;
        app.noDisplay = entry->noDisplay;
        app.helper = LooksLikeHelperEntry(*entry);
        app.name = std::move(entry->name);
        app.originalName = std::move(entry->originalName);
        app.genericName = std::move(entry->genericName);
        app.comment = std::move(entry->comment);
        app.execBinary = entry->ExecBinary();
        app.exec = std::move(entry->exec);
        app.icon = std::move(entry->icon);
        app.startupWMClass = std::move(entry->startupWMClass);
        app.categories = std::move(entry->categories);
        app.keywords = std::move(entry->keywords);
        app.mimeTypes = std::move(entry->mimeTypes);
        if (app.comment.empty() && (old.empty() || reusable.empty()))
        {
            if (!summaries) summaries = ScanAppStream();
            if (auto it = summaries->find(id); it != summaries->end()) app.comment = it->second.summary;
        }

        apps.push_back(std::move(app));
    }
    std::sort(apps.begin(), apps.end(), [](const auto& a, const auto& b) {
        return a.name == b.name ? a.desktopId < b.desktopId : a.name < b.name;
    });
    return apps;
}

fs::path CacheFilePath()
{
    return Xdg::CacheDir() / "app_index.cache";
}

constexpr const char kFieldSep = '\x1f';
constexpr const char* kCacheVersion = "KOHIKO-APPINDEX 5";

// Cached fields never contain real newlines (desktop entry values are
// single-line) or the unit-separator byte in practice, but a rogue
// value here should degrade to "cache miss on next run" rather than
// corrupt the file - so any that do are sanitized away at write time.
std::string SanitizeField(
    std::string value)
{
    for (char& c : value)
    {
        if (c == '\n' || c == '\r' || c == kFieldSep)
            c = ' ';
    }

    return value;
}

std::string JoinList(
    const std::vector<std::string>& items)
{
    std::string joined;

    for (std::size_t i = 0; i < items.size(); ++i)
    {
        if (i > 0)
            joined += ';';

        joined += SanitizeField(items[i]);
    }

    return joined;
}

}

// Theme and requested size are presentation state. Never persist stale
// resolved paths or force the launcher to resolve thousands of unused icons.
static void ResolveIcons(std::vector<IndexedApp>& apps)
{
    IconResolver resolver;
    for (auto& app : apps) app.iconPath = resolver.Resolve(app.icon);
}

std::vector<IndexedApp> Build(bool includeNoDisplay, bool strict)
{
    return Refresh({}, {}, includeNoDisplay, strict);
}

// Files edited in place leave parent mtimes unchanged. Reuse the
// inventory and stat individual paths until a directory actually changes.
static std::vector<DirStamp> Changes(const std::vector<DirStamp>& old)
{
    if (old.empty() || old.front().path != Context()) return CurrentDirStamps();
    auto now = old;
    for (size_t i = 1; i < now.size(); ++i)
    {
        Time time = Modified(now[i].path);
        if (time == now[i].mtime) continue;
        if (!now[i].path.ends_with(".desktop") || time == Time{}) return CurrentDirStamps();
        now[i].mtime = time;
    }
    return now;
}

std::vector<IndexedApp> Refresh(const std::vector<IndexedApp>& previous,
    const std::vector<DirStamp>& old, bool includeNoDisplay, bool strict)
{
    auto apps = Update(previous, old, Changes(old));
    Filter(apps, includeNoDisplay, strict);
    ResolveIcons(apps);
    return apps;
}

std::vector<IndexedApp> Catalog(bool includeNoDisplay, bool strict, bool resolveIcons)
{
    std::vector<IndexedApp> apps;
    std::vector<DirStamp> stamps;
    LoadCache(apps, stamps);
    auto now = Changes(stamps);
    if (now != stamps)
    {
        apps = Update(apps, stamps, now);
        SaveCache(apps, now);
    }
    Filter(apps, includeNoDisplay, strict);
    if (resolveIcons) ResolveIcons(apps);
    return apps;
}

std::vector<DirStamp> CurrentDirStamps()
{
    std::vector<DirStamp> stamps{{Context(), {}}};
    for (const auto& dir : Xdg::ApplicationDirs())
    {
        stamps.push_back({dir.string(), Modified(dir)});
        size_t begin = stamps.size();
        std::error_code ec;
        for (fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end;
             !ec && it != end; it.increment(ec))
        {
            auto path = it->path();
            std::error_code error;
            if (it->is_directory(error) || (path.extension() == ".desktop" && it->is_regular_file(error)))
                stamps.push_back({path.string(), Modified(path)});
        }
        std::sort(stamps.begin() + begin, stamps.end(), [](const auto& a, const auto& b) {
            return a.path < b.path;
        });
    }
    return stamps;
}

bool IsFresh(const std::vector<DirStamp>& stamps)
{
    if (stamps.empty() || stamps.front().path != Context()) return false;
    return std::all_of(stamps.begin() + 1, stamps.end(), [](const auto& stamp) {
        return Modified(stamp.path) == stamp.mtime;
    });
}

bool LoadCache(
    std::vector<IndexedApp>& outApps,
    std::vector<DirStamp>& outStamps)
{
    std::ifstream file(CacheFilePath());

    if (!file.is_open())
        return false;

    std::string line;

    if (!std::getline(file, line) || line != kCacheVersion)
        return false;

    if (!std::getline(file, line))
        return false;

    std::size_t dirCount = 0;

    try { dirCount = std::stoul(line); }
    catch (...) { return false; }

    std::vector<DirStamp> stamps;
    if (dirCount > 200000) return false;
    stamps.reserve(dirCount);

    for (std::size_t i = 0; i < dirCount; ++i)
    {
        if (!std::getline(file, line))
            return false;

        std::size_t sep = line.find(kFieldSep);

        if (sep == std::string::npos)
            return false;

        DirStamp stamp;
        stamp.path = line.substr(0, sep);

        try
        {
            long long ticks = std::stoll(line.substr(sep + 1));
            stamp.mtime = fs::file_time_type(fs::file_time_type::duration(ticks));
        }
        catch (...) { return false; }

        stamps.push_back(std::move(stamp));
    }

    if (!std::getline(file, line))
        return false;

    std::size_t appCount = 0;

    try { appCount = std::stoul(line); }
    catch (...) { return false; }

    std::vector<IndexedApp> apps;
    if (appCount > 100000) return false;
    apps.reserve(appCount);

    for (std::size_t i = 0; i < appCount; ++i)
    {
        if (!std::getline(file, line))
            return false;

        std::vector<std::string> fields;
        std::size_t pos = 0;

        while (true)
        {
            std::size_t sep = line.find(kFieldSep, pos);
            fields.push_back(line.substr(pos, sep == std::string::npos ? std::string::npos : sep - pos));

            if (sep == std::string::npos)
                break;

            pos = sep + 1;
        }

        if (fields.size() != 15)
            return false;

        IndexedApp app;
        app.desktopId = fields[0];
        app.name = fields[1];
        app.genericName = fields[2];
        app.comment = fields[3];
        app.exec = fields[4];
        app.icon = fields[5];
        app.originalName = fields[6];
        app.startupWMClass = fields[7];
        app.categories = Utils::Split(fields[8], ';');
        app.keywords = Utils::Split(fields[9], ';');

        app.sourcePath = fields[10];
        app.mimeTypes = Utils::Split(fields[11], ';');
        app.noDisplay = fields[12] == "1";
        app.helper = fields[13] == "1";
        app.execBinary = fields[14];

        apps.push_back(std::move(app));
    }

    outApps = std::move(apps);
    outStamps = std::move(stamps);
    return true;
}

void SaveCache(
    const std::vector<IndexedApp>& apps,
    const std::vector<DirStamp>& stamps)
{
    std::ostringstream file;

    file << kCacheVersion << '\n';
    file << stamps.size() << '\n';

    for (const auto& stamp : stamps)
        file << SanitizeField(stamp.path) << kFieldSep << stamp.mtime.time_since_epoch().count() << '\n';

    file << apps.size() << '\n';

    for (const auto& app : apps)
    {
        file
            << SanitizeField(app.desktopId) << kFieldSep
            << SanitizeField(app.name) << kFieldSep
            << SanitizeField(app.genericName) << kFieldSep
            << SanitizeField(app.comment) << kFieldSep
            << SanitizeField(app.exec) << kFieldSep
            << SanitizeField(app.icon) << kFieldSep
            << SanitizeField(app.originalName) << kFieldSep
            << SanitizeField(app.startupWMClass) << kFieldSep
            << JoinList(app.categories) << kFieldSep
            << JoinList(app.keywords) << kFieldSep
            << SanitizeField(app.sourcePath) << kFieldSep
            << JoinList(app.mimeTypes) << kFieldSep
            << app.noDisplay << kFieldSep << app.helper << kFieldSep
            << SanitizeField(app.execBinary) << '\n';
    }
    AtomicWrite(CacheFilePath(), file.str());
}

}
