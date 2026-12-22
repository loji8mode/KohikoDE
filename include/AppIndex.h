#pragma once

#include <filesystem>
#include <string>
#include <vector>

// Shared XDG desktop inventory. One record per winning desktop ID,
// including registered NoDisplay handlers for explicit MIME selection.
// Keep launcher scoring fields out of the persistent cache.
namespace Kohiko
{

struct IndexedApp
{
    std::string desktopId;
    std::string name;
    std::string originalName;
    std::string genericName;
    std::string comment;
    std::string exec;          // metadata only, launch by desktop ID
    std::string sourcePath;
    std::vector<std::string> mimeTypes;
    bool noDisplay = false;
    bool helper = false;
    std::string icon;          // raw Icon= value, kept for debugging/cache purposes
    std::string iconPath;      // resolved absolute path - "" if it couldn't be found anywhere
    std::string startupWMClass;
    std::string execBinary;

    std::vector<std::string> categories;
    std::vector<std::string> keywords;

    // --- derived fields, filled in once by Scoring::PrepareForSearch()
    // after the index is built or loaded, and never recomputed again
    // while it stays in memory - see LauncherScoring.h. ---
    int popularity = 0;
    std::string originalLower;
    std::string idLower;
    std::string nameLower;
    std::string genericNameLower;
    std::string commentLower;
    std::string execLower;
    std::string nameHumpInitials;
    std::vector<std::string> keywordsLower;
    std::vector<std::string> categoriesLower;
};

namespace AppIndex
{

// A directory or file stamp. The first record identifies the environment.
struct DirStamp
{
    std::string path;
    std::filesystem::file_time_type mtime;
    bool operator==(const DirStamp&) const = default;
};

// The real work: scans Xdg::ApplicationDirs(), parses every
// .desktop file, filters, deduplicates, merges AppStream metadata and
// resolves icons via IconResolver. Pure filesystem/string work (never
// touches X11/Imlib2) - safe to run on a background thread, which is
// exactly how Launcher uses it (see Launcher::RebuildIndexAndFiles()).
//
// `includeHiddenNoDisplay` mirrors `launcher.show_hidden=`;
// `strictFiltering` mirrors `launcher.strict_filtering=` and enables
// the extra heuristic pass for non-app helper entries that don't
// already set NoDisplay=true (see DesktopEntry::LooksLikeHelperEntry).
std::vector<IndexedApp> Build(
    bool includeHiddenNoDisplay,
    bool strictFiltering
);

// The shared on-disk snapshot includes NoDisplay handlers. Filter it
// for menus only after loading. Reuse unchanged metadata and icon paths.
std::vector<IndexedApp> Catalog(bool includeNoDisplay, bool strictFiltering, bool resolveIcons = true);
std::vector<IndexedApp> Refresh(const std::vector<IndexedApp>& previous,
    const std::vector<DirStamp>& old, bool includeNoDisplay, bool strictFiltering);

// A stamp for every directory Build() would scan, as of right now.
std::vector<DirStamp> CurrentDirStamps();

// True if `stamps` (as returned by a previous CurrentDirStamps() call,
// normally the one saved alongside a cache) still matches reality -
// i.e. Build() would produce the same result, so there's no need to
// re-scan/re-parse anything.
bool IsFresh(
    const std::vector<DirStamp>& stamps
);

// Cache location: $XDG_CACHE_HOME/kohiko/app_index.cache (see Xdg.h).
bool LoadCache(
    std::vector<IndexedApp>& outApps,
    std::vector<DirStamp>& outStamps
);

void SaveCache(
    const std::vector<IndexedApp>& apps,
    const std::vector<DirStamp>& stamps
);

}

}
