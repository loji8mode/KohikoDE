#pragma once

#include <filesystem>

#include "AppIndex.h"
#include "Font.h"
#include "HistoryStore.h"
#include "LauncherIcons.h"
#include "Types.h"

#include <X11/Xlib.h>

#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace Kohiko
{

class XConnection;
class Config;

// What happened to one XKeyEvent fed into a currently-open Launcher.
enum class LauncherResult
{
    Editing,    // consumed - the query text changed, just redraw
    Confirmed,  // Enter - Query() is what should be run, then close
    Cancelled   // Escape - close without running anything
};

// What pressing Enter in the Launcher asks the window manager to do,
// captured ONCE, at the moment Enter is accepted, from exactly what was
// selected then - and never read from the Launcher again. Everything in
// it is a value (no pointer, index or reference back into the Launcher's
// result list), so nothing that happens afterwards - a page change, a new
// query, a different selection, the Launcher closing, a background index
// rebuild replacing the result list - can change what gets launched.
//
// It deliberately carries NO workspace: which workspace the application's
// window ends up on is decided when that window maps (the workspace the
// user is looking at then, unless an explicit Window Rule says
// otherwise), not frozen to wherever the Launcher happened to be opened.
struct LaunchRequest
{
    enum class Kind
    {
        Nothing,     // nothing selected / nothing to run (not named None: Xlib #defines it)
        Command,     // run `command` through the shell
        Application,
        Uri,
        OpenFolder   // open the folder containing `path` in the file manager
    };

    Kind kind = Kind::Nothing;
    std::string command;
    std::string path;

    bool IsEmpty() const { return kind == Kind::Nothing; }
};

// Native Super+D launcher. The WM owns focus and all X resources.
// Worker threads publish metadata and immutable icon rasters via eventfd.
struct FileEntry
{
    std::string name;
    std::string path;
    bool isDirectory = false;

    // Precomputed once by ScanHomeFiles(), not per keystroke - see
    // Scoring::SplitWords()/BestFieldMatch() in LauncherScoring.h.
    std::string nameLower;
    std::vector<std::string> nameWords;
};

class Launcher
{
public:

    explicit Launcher(
        XConnection& connection
    );

    ~Launcher();

    void Configure(
        const Config& config,
        const Rect& monitorGeometry
    );

    // Re-centers the (already-created) window on `monitorGeometry`
    // without touching anything Configure() reads from Config - just
    // the same size/position math Configure() itself runs, followed
    // by an XMoveResizeWindow if the window already exists. Called by
    // WindowManager right before Open(), so the launcher always opens
    // centered on whichever monitor currently has the cursor rather
    // than staying pinned to wherever it first opened. A no-op before
    // the first Configure() (m_window still 0).
    void Reposition(
        const Rect& monitorGeometry
    );

    // Opens the box empty, mapped, raised - WindowManager still has to
    // give it real input focus afterwards (it owns focus policy).
    void Open();

    // Unmaps the box. Safe to call even when already closed.
    void Close();

    bool IsOpen() const;

    ::Window WindowId() const;

    // The currently typed line - only meaningful while IsOpen().
    const std::string& Query() const;
    std::string SelectedCommand();
    std::string SelectedPath();
    bool SelectedIsFile() const;

    // Snapshots the current selection into an immutable LaunchRequest
    // (and records the launch in the history, exactly once - the same
    // side effect SelectedCommand() always had). Call it once, when
    // Enter is accepted.
    LaunchRequest TakeLaunchRequest();

    // Read-only view of the visible state - what a test (via
    // `kohikoctl launcher`) or a status display needs, and what must
    // survive the Launcher moving between workspaces/monitors.
    std::size_t SelectedIndex() const { return m_selectedIndex; }
    std::size_t ScrollOffset() const { return m_scrollOffset; }
    std::size_t MatchCount() const { return m_matches.size(); }
    const Rect& Geometry() const { return m_geometry; }

    LauncherResult HandleKeyPress(
        const XKeyEvent& event
    );

    void HandleExpose();
    void Resize(int width, int height);
    int ReadyFd() const { return m_icons.Fd(); }
    void OnReady();
    int VisibleRows() const;
    unsigned Decodes() const { return m_icons.Decodes(); }
    std::string SelectedLabel() const
    {
        return m_selectedIndex < m_matches.size() ? m_matches[m_selectedIndex].label : "";
    }
    void HandleButtonPress(const XButtonEvent& event);
    // Called on Kohiko's ~1s idle heartbeat while open, to blink the
    // caret - cheap enough not to need a dedicated timer.
    void Blink();

    // Rebuilds the application index (from .desktop files, via
    // AppIndex::Build()) and the file index (from $HOME) on a
    // background thread, so newly-installed programs and newly-
    // created/removed files show up without restarting Kohiko. Not
    // called automatically after the first Configure() - wired up to
    // CommandType::LauncherReload (default bind Super+Shift+D) and
    // the `reloadlauncher` IPC verb, so it happens on demand instead
    // of on every single Open().
    void ReloadDesktopEntries(bool includeFiles = true);

private:

    // The "about 1/12 of the screen area, clamped" size/position math
    // shared by Configure() (first-ever placement) and Reposition()
    // (re-centering on a different monitor later) - see either call
    // site for why the two need to be kept in sync.
    Rect ComputeGeometry(
        const Rect& monitorGeometry
    ) const;

    void Redraw(bool present = true);
    void Present();
    void KeepVisible();
    int IconSize() const;
    int RowHeight() const;
    int Header() const;
    void UpdateMatches();

    // Appends a "Search <engine> for '<query>'" row to m_matches when
    // appropriate - either a recognized smart prefix ("yt cats") or,
    // when `haveLocalResults` is false, the configured default/
    // fallback engines. See LAUNCHER-SEARCH ENGINES in default.conf.
    void BuildInternetMatches(
        bool haveLocalResults
    );

    void AddInternetMatch(
        const std::string& engineId,
        const std::string& queryText,
        bool priority
    );

    // Coalesce new inotify events while the worker owns a rebuild.
    void StartIndexRebuild(bool includeFiles = true);

    // Runs entirely on m_buildThread: builds/loads the application
    // index and scans $HOME for the file index, then publishes both
    // into m_index/m_files under m_indexMutex. Touches only the
    // filesystem (via AppIndex/IconResolver, both X11-free) - never
    // X11, Imlib2, or Config - so it's safe to run concurrently with
    // the UI thread. `includeHidden`/`strictFiltering` are captured by
    // value from Config at the point the thread is started, rather
    // than read from `this` here, so a later Configure() call can
    // never race this thread's reads of them.
    void RebuildIndexAndFiles(
        bool includeHidden,
        bool strictFiltering,
        bool includeFiles
    );

private:

    XConnection& m_connection;

    ::Window m_window = 0;
    GC m_gc = nullptr;
    Font m_font;
    XftDraw* m_xftDraw = nullptr;
    Pixmap m_frame = 0;
    int m_frameWidth = 0, m_frameHeight = 0;
    int m_caretX = 0;
    LauncherIcons m_icons;
    bool m_indexChanged = false;
    std::atomic<bool> m_appsReady{false};
    std::atomic<bool> m_stopping{false};

    XIM m_xim = nullptr;
    XIC m_xic = nullptr;

    Rect m_geometry;
    bool m_open = false;

    std::string m_query;
    std::size_t m_cursor = 0;
    bool m_caretOn = true;

    unsigned long m_backgroundPixel = 0;
    unsigned long m_foregroundPixel = 0;
    unsigned long m_borderPixel = 0;

    // --- search index - written only by m_buildThread, read only from
    // inside UpdateMatches() while holding m_indexMutex. Nothing else
    // (Redraw(), SelectedCommand(), ...) touches these directly -
    // MatchResult below carries its own copy of whatever a row needs
    // to display/launch, precisely so the lock only ever has to cover
    // UpdateMatches() itself. ---
    std::mutex m_indexMutex;
    std::vector<IndexedApp> m_index;
    std::vector<FileEntry> m_files;
    std::thread m_buildThread;
    bool m_building = false;
    bool m_pendingBuild = false;
    bool m_pendingFiles = false;
    bool m_pendingHidden = false;
    bool m_pendingStrict = false;
    bool m_indexRequested = false; // Configure() only kicks off the first background build once

    HistoryStore m_history;

    enum class MatchType
    {
        Application,
        File,
        Internet
    };

    // Self-contained: everything Redraw()/SelectedCommand()/
    // SelectedPath() need for one result row, copied out of
    // m_index/m_files (or built directly, for Internet rows) while
    // UpdateMatches() holds m_indexMutex - see the comment on
    // m_indexMutex above for why.
    struct MatchResult
    {
        MatchType type;
        std::string label;       // what Redraw() draws
        std::string command;     // Application/Internet - what SelectedCommand() returns
        std::string path;        // File - what SelectedPath() returns
        std::string desktopId;   // Application - what gets passed to HistoryStore::RecordLaunch()
        std::string icon;        // raw desktop name or absolute path
        bool isDirectory = false;
        int score = 0;
        bool priority = false;   // Internet only - a recognized smart prefix always sorts first
    };

    std::vector<MatchResult> m_matches;
    std::size_t m_selectedIndex = 0;
    std::size_t m_scrollOffset = 0;

    // launcher.* config, resolved once in Configure() - see
    // default.conf's LAUNCHER section for what each one does.
    bool m_internetSearchEnabled = true;
    bool m_searchWhenNoResults = true;
    std::string m_defaultSearchEngine = "duckduckgo";
    std::string m_fallbackSearchEngine = "google";
    std::string m_customSearchUrl;
    bool m_showHiddenApps = false;
    bool m_strictFiltering = true;

};

}
