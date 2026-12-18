#include "Launcher.h"

#include "AppIndex.h"
#include "Config.h"

#include "LauncherScoring.h"
#include "Utils.h"
#include "XConnection.h"

#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <cairo-xlib.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstring>

#include "AppRatings.h"

#include <filesystem>
#include <fstream>

namespace Kohiko
{

namespace
{

int GetPopularityScore(
    const IndexedApp& app)
{
    for (const auto& entry : GlobalPopularity)
    {
        bool desktopMatch =
            !entry.desktopId.empty() &&
            app.desktopId == entry.desktopId;

        bool execMatch =
            !entry.execContains.empty() &&
            app.exec.find(entry.execContains) != std::string::npos;

        if (desktopMatch || execMatch)
            return entry.popularity;
    }

    for (const auto& entry : PenaltyPrograms)
    {
        bool desktopMatch =
            !entry.desktopId.empty() &&
            app.desktopId == entry.desktopId;

        bool execMatch =
            !entry.execContains.empty() &&
            app.exec.find(entry.execContains) != std::string::npos;

        if (desktopMatch || execMatch)
            return entry.popularity;
    }

    return 0;
}

// Bullet 12, "Recently launched bonus" - a simple tiered boost on top
// of HistoryStore's own continuous favoriteScore, so something
// launched a few minutes ago visibly jumps to the top even before
// its favoriteScore has had a chance to accumulate from repeat use.
int RecencyBonus(
    long long lastLaunchEpoch)
{
    if (lastLaunchEpoch <= 0)
        return 0;

    long long now = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()
    ).count();

    long long secondsAgo = now - lastLaunchEpoch;

    if (secondsAgo < 3600) return 150;         // last hour
    if (secondsAgo < 86400) return 80;         // last day
    if (secondsAgo < 7 * 86400) return 30;     // last week

    return 0;
}

// --- CONFIGURABLE INTERNET SEARCH -------------------------------
//
// Every engine Kohiko knows a URL template for out of the box, plus
// "custom" (handled separately in BuildSearchUrl - it reads
// `launcher.custom_search_url` instead of one of these). Which engine
// actually gets used - default/fallback, or a smart prefix like
// "yt " - is entirely config-driven; nothing here is hardcoded as
// *the* search engine, just as one of several options.

struct SearchEngine
{
    const char* id;
    const char* displayName;
    const char* urlTemplate; // "{q}" is replaced with the URL-encoded query
};

constexpr std::array<SearchEngine, 7> kSearchEngines =
{{
    {"google",     "Google",       "https://www.google.com/search?q={q}"},
    {"duckduckgo", "DuckDuckGo",   "https://duckduckgo.com/?q={q}"},
    {"brave",      "Brave Search", "https://search.brave.com/search?q={q}"},
    {"wikipedia",  "Wikipedia",    "https://en.wikipedia.org/w/index.php?search={q}"},
    {"archwiki",   "Arch Wiki",    "https://wiki.archlinux.org/index.php?search={q}"},
    {"github",     "GitHub",       "https://github.com/search?q={q}"},
    {"youtube",    "YouTube",      "https://www.youtube.com/results?search_query={q}"},
}};

// SMART SEARCH: a recognized leading word always routes to that exact
// engine, regardless of `launcher.default_search_engine` - typing
// "yt cats" means YouTube, not whatever the default happens to be.
struct SmartPrefix
{
    const char* prefix;
    const char* engineId;
};

constexpr std::array<SmartPrefix, 4> kSmartPrefixes =
{{
    {"yt", "youtube"},
    {"wiki", "wikipedia"},
    {"arch", "archwiki"},
    {"gh", "github"},
}};

std::string UrlEncode(
    const std::string& text)
{
    static constexpr char kHex[] = "0123456789ABCDEF";

    std::string encoded;
    encoded.reserve(text.size() * 3);

    for (unsigned char c : text)
    {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~')
            encoded += static_cast<char>(c);
        else
        {
            encoded += '%';
            encoded += kHex[c >> 4];
            encoded += kHex[c & 0x0F];
        }
    }

    return encoded;
}

const SearchEngine* FindEngine(
    const std::string& id)
{
    std::string lower = Utils::Lower(id);

    for (const auto& engine : kSearchEngines)
    {
        if (lower == engine.id)
            return &engine;
    }

    return nullptr;
}

// Builds the full URL for `engineId` searching `query`, honouring
// `customUrl` (`launcher.custom_search_url`) when engineId is
// "custom". Returns "" for an unrecognized engine id (e.g. a typo in
// default_search_engine=) rather than guessing - BuildInternetMatches()
// just skips adding a row for it in that case.
std::string BuildSearchUrl(
    const std::string& engineId,
    const std::string& query,
    const std::string& customUrl)
{
    std::string encoded = UrlEncode(query);

    if (Utils::Lower(engineId) == "custom")
    {
        if (customUrl.empty())
            return "";

        std::size_t placeholder = customUrl.find("{query}");

        if (placeholder == std::string::npos)
            return customUrl + encoded; // no placeholder given - just append, e.g. a URL already ending in "?q="

        std::string url = customUrl;
        url.replace(placeholder, std::string("{query}").size(), encoded);
        return url;
    }

    const SearchEngine* engine = FindEngine(engineId);

    if (!engine)
        return "";

    std::string url = engine->urlTemplate;
    std::size_t placeholder = url.find("{q}");

    if (placeholder != std::string::npos)
        url.replace(placeholder, 3, encoded);

    return url;
}

std::string DisplayNameForEngine(
    const std::string& engineId)
{
    if (Utils::Lower(engineId) == "custom")
        return "the web";

    const SearchEngine* engine = FindEngine(engineId);
    return engine ? engine->displayName : engineId;
}

// $HOME file index - unchanged in spirit from the previous
// implementation (a flat recursive walk, matched by name only), just
// extracted into its own function so it can run on the background
// thread instead of blocking Configure()/ReloadDesktopEntries().
std::vector<FileEntry> ScanHomeFiles(const std::atomic<bool>& stopping)
{
    namespace fs = std::filesystem;

    std::vector<FileEntry> files;

    const char* home = std::getenv("HOME");

    if (!home)
        return files;

    try
    {
        for (const auto& entry : fs::recursive_directory_iterator(home, fs::directory_options::skip_permission_denied))
        {
            if (stopping) break;
            if (!entry.is_regular_file() && !entry.is_directory())
                continue;

            FileEntry file;
            file.path = entry.path().string();
            file.name = entry.path().filename().string();
            file.isDirectory = entry.is_directory();
            file.nameLower = Scoring::Fold(file.name);
            file.nameWords = Scoring::SplitWords(file.nameLower);

            files.push_back(std::move(file));
        }
    }
    catch (...)
    {
        // A permission-denied subtree, a symlink loop, ... - keep
        // whatever was collected before the exception rather than
        // discarding the whole scan.
    }

    return files;
}

}

Launcher::Launcher(
    XConnection& connection)
    :
    m_connection(connection)
{
}

Launcher::~Launcher()
{
    // Stop filesystem work before destroying its notification descriptor.
    m_stopping = true;
    if (m_buildThread.joinable())
        m_buildThread.join();

    Display* display = m_connection.GetDisplay();

    if (!display)
        return;

    if (m_xic)
        XDestroyIC(m_xic);

    if (m_xim)
        XCloseIM(m_xim);

    if (m_xftDraw)
        XftDrawDestroy(m_xftDraw);

    if (m_frame) XFreePixmap(display, m_frame);
    m_font.Unload();

    if (m_gc)
        XFreeGC(display, m_gc);

    if (m_window)
        XDestroyWindow(display, m_window);
}

Rect Launcher::ComputeGeometry(
    const Rect& monitorGeometry) const
{
    int width = std::min(std::max(1, monitorGeometry.width - 12), std::max(500, IconSize() * 24));
    int available = std::max(1, monitorGeometry.height - 16);
    int rows = std::clamp((available - Header() - 8) / RowHeight(), 1, 8);
    int height = std::min(available, Header() + rows * RowHeight() + 8);
    return {monitorGeometry.x + (monitorGeometry.width - width) / 2,
            monitorGeometry.y + (monitorGeometry.height - height) / 2, width, height};
}

void Launcher::Reposition(
    const Rect& monitorGeometry)
{
    m_geometry = ComputeGeometry(monitorGeometry);

    if (m_window != 0)
    {
        m_connection.MoveResizeWindow(m_window, m_geometry);
        if (m_open && (m_frameWidth != m_geometry.width || m_frameHeight != m_geometry.height))
        {
            KeepVisible();
            Redraw();
        }
    }
}

void Launcher::Configure(
    const Config& config,
    const Rect& monitorGeometry)
{
    Display* display = m_connection.GetDisplay();
    int screen = m_connection.Screen();
    m_font.Load(display, screen, config.GetString("general.font", "monospace:pixelsize=14"));
    m_geometry = ComputeGeometry(monitorGeometry);

    // Reuses the bar's palette plus the same accent already used for a
    // focused window's border, so the launcher looks like part of
    // Kohiko rather than a bolted-on extra widget - no new config keys
    // needed for it to fit in.
    m_backgroundPixel  = std::strtoul(config.GetString("bar.background", "0x1e1e2e").c_str(), nullptr, 0);
    m_foregroundPixel  = std::strtoul(config.GetString("bar.foreground", "0xcdd6f4").c_str(), nullptr, 0);
    m_borderPixel      = std::strtoul(config.GetString("general.border_color_active", "0x89b4fa").c_str(), nullptr, 0);

    // --- SEARCH ENGINE / DESKTOP FILE QUALITY / CONFIGURABLE
    // INTERNET SEARCH config - see default.conf's LAUNCHER section. ---
    m_showHiddenApps        = config.GetBool("launcher.show_hidden", false);
    m_strictFiltering       = config.GetBool("launcher.strict_filtering", true);
    m_internetSearchEnabled = config.GetBool("launcher.internet_search", true);
    m_searchWhenNoResults   = config.GetBool("launcher.search_when_no_results", true);
    m_defaultSearchEngine   = config.GetString("launcher.default_search_engine", "duckduckgo");
    m_fallbackSearchEngine  = config.GetString("launcher.fallback_search_engine", "google");
    m_customSearchUrl       = config.GetString("launcher.custom_search_url", "");

    if (m_window == 0)
    {
        XSetWindowAttributes attrs{};
        attrs.override_redirect = True; // this is *our* window - never redirect it back to ourselves as a MapRequest
        attrs.background_pixel = m_backgroundPixel;
        attrs.border_pixel = m_borderPixel;
        attrs.event_mask = ExposureMask | KeyPressMask | ButtonPressMask | StructureNotifyMask;

        m_window = XCreateWindow(
            display,
            m_connection.Root(),
            m_geometry.x, m_geometry.y,
            static_cast<unsigned int>(m_geometry.width),
            static_cast<unsigned int>(m_geometry.height),
            2,
            DefaultDepth(display, screen),
            InputOutput,
            DefaultVisual(display, screen),
            CWOverrideRedirect | CWBackPixel | CWBorderPixel | CWEventMask,
            &attrs
        );

        m_gc = XCreateGC(display, m_window, 0, nullptr);

        XSetGraphicsExposures(display, m_gc, False);
        XStoreName(display, m_window, "Kohiko Launcher");

        // Xutf8LookupString (used in HandleKeyPress below) needs an
        // actual input method + input context - without this m_xic
        // stays null and every keypress would either crash or have to
        // be special-cased, and dead-key/compose sequences for
        // non-ASCII input wouldn't work at all.
        m_xim = XOpenIM(display, nullptr, nullptr, nullptr);

        if (m_xim)
        {
            m_xic = XCreateIC(
                m_xim,
                XNInputStyle, XIMPreeditNothing | XIMStatusNothing,
                XNClientWindow, m_window,
                XNFocusWindow, m_window,
                nullptr);
        }

    }
    else
    {
        XMoveResizeWindow(
            display,
            m_window,
            m_geometry.x, m_geometry.y,
            static_cast<unsigned int>(m_geometry.width),
            static_cast<unsigned int>(m_geometry.height));

        XSetWindowBackground(display, m_window, m_backgroundPixel);
        XSetWindowBorder(display, m_window, m_borderPixel);
    }

    if (!m_indexRequested)
    {
        m_indexRequested = true;
        StartIndexRebuild();
    }
    else
    {
        m_icons.Invalidate();
        StartIndexRebuild(false);
        Redraw();
    }
}

void Launcher::Open()
{
    if (m_window == 0)
        return;

    m_query.clear();
    m_selectedIndex = 0;
    m_scrollOffset = 0;

    UpdateMatches();
    m_cursor = 0;
    m_caretOn = true;
    m_open = true;

    Redraw(false);
    m_connection.MapWindow(m_window);
    m_connection.Raise(m_window);
    Present();
}

void Launcher::Close()
{
    if (m_window == 0 || !m_open)
        return;

    m_open = false;
    m_connection.UnmapWindow(m_window);
}

bool Launcher::IsOpen() const
{
    return m_open;
}

::Window Launcher::WindowId() const
{
    return m_window;
}

const std::string& Launcher::Query() const
{
    return m_query;
}

std::string Launcher::SelectedCommand()
{
    if (m_matches.empty())
        return m_appsReady ? m_query : "";

    if (m_selectedIndex >= m_matches.size())
        return "";

    const MatchResult& match = m_matches[m_selectedIndex];

    if (match.type == MatchType::File)
        return "";

    if (match.type == MatchType::Application)
        m_history.RecordLaunch(match.desktopId);

    return match.command;
}

bool Launcher::SelectedIsFile() const
{
    if (m_matches.empty() || m_selectedIndex >= m_matches.size())
        return false;

    return m_matches[m_selectedIndex].type == MatchType::File;
}

std::string Launcher::SelectedPath()
{
    if (m_matches.empty() || m_selectedIndex >= m_matches.size())
        return "";

    const MatchResult& match = m_matches[m_selectedIndex];

    if (match.type != MatchType::File)
        return "";

    return match.path;
}

LaunchRequest Launcher::TakeLaunchRequest()
{
    LaunchRequest request;

    if (SelectedIsFile())
    {
        request.kind = LaunchRequest::Kind::OpenFolder;
        request.path = SelectedPath();
        return request;
    }

    std::string command = SelectedCommand();

    if (!command.empty())
    {
        if (!m_matches.empty())
            request.kind = m_matches[m_selectedIndex].type == MatchType::Application
                ? LaunchRequest::Kind::Application : LaunchRequest::Kind::Uri;
        else if (command.find("://") != std::string::npos)
            request.kind = LaunchRequest::Kind::Uri;
        else
            request.kind = LaunchRequest::Kind::Command;
        request.command = std::move(command);
    }

    return request;
}

LauncherResult Launcher::HandleKeyPress(
    const XKeyEvent& event)
{
    char buffer[32];
    KeySym keysym = NoSymbol;

    XKeyEvent mutableEvent = event; // Xutf8LookupString wants a non-const pointer
    Status status;

    int len;

    if (m_xic)
    {
        len = Xutf8LookupString(
            m_xic,
            &mutableEvent,
            buffer,
            sizeof(buffer) - 1,
            &keysym,
            &status);
    }
    else
    {
        // No input method could be opened (e.g. none configured on
        // this system) - fall back to plain, non-UTF-8 lookup rather
        // than passing a null XIC to Xutf8LookupString.
        len = XLookupString(
            &mutableEvent,
            buffer,
            sizeof(buffer) - 1,
            &keysym,
            nullptr);
    }

    if (len < 0 || len >= static_cast<int>(sizeof(buffer))) return LauncherResult::Editing;
    m_caretOn = true;

    switch (keysym)
    {
        case XK_Up:
        case XK_Down:
        case XK_Page_Up:
        case XK_Page_Down:
        {
            if (m_matches.empty()) return LauncherResult::Editing;
            int step = keysym == XK_Page_Up || keysym == XK_Page_Down ? VisibleRows() : 1;
            if (keysym == XK_Up || keysym == XK_Page_Up) step = -step;
            std::size_t next = std::clamp(int(m_selectedIndex) + step, 0, int(m_matches.size()) - 1);
            if (next != m_selectedIndex)
            {
                m_selectedIndex = next;
                KeepVisible();
                Redraw();
            }
            return LauncherResult::Editing;
        }

        case XK_Escape:
            return LauncherResult::Cancelled;

        case XK_Return:
        case XK_KP_Enter:
            return LauncherResult::Confirmed;

        case XK_BackSpace:
            if (m_cursor > 0)
            {
                // Erase the whole UTF-8 codepoint before the cursor,
                // not just its last byte - otherwise a single
                // backspace on a multi-byte character (e.g. Cyrillic,
                // accented Latin) leaves the string as invalid UTF-8
                // and takes 2-4 presses to actually remove.
                std::size_t start = Utils::Utf8PrevBoundary(m_query, m_cursor);
                m_query.erase(start, m_cursor - start);
                m_cursor = start;
            }
            UpdateMatches();
            Redraw();
            return LauncherResult::Editing;

        case XK_Delete:
            if (m_cursor < m_query.size())
            {
                std::size_t end = Utils::Utf8NextBoundary(m_query, m_cursor);
                m_query.erase(m_cursor, end - m_cursor);
            }
            UpdateMatches();
            Redraw();
            return LauncherResult::Editing;

        case XK_Left:
            if (m_cursor > 0)
                m_cursor = Utils::Utf8PrevBoundary(m_query, m_cursor);
            Redraw();
            return LauncherResult::Editing;

        case XK_Right:
            if (m_cursor < m_query.size())
                m_cursor = Utils::Utf8NextBoundary(m_query, m_cursor);
            Redraw();
            return LauncherResult::Editing;

        case XK_Home:
            m_cursor = 0;
            Redraw();
            return LauncherResult::Editing;

        case XK_End:
            m_cursor = m_query.size();
            Redraw();
            return LauncherResult::Editing;

        case XK_u:

            // Ctrl+U: clear the line - a small, well-known readline-ism
            // that's handy given there's no undo otherwise. Only fires
            // with Control actually held, so plain "u" still types.
            if (event.state & ControlMask)
            {
                m_query.clear();
                m_cursor = 0;
                UpdateMatches();
                Redraw();
                return LauncherResult::Editing;
            }
            break;

        default:
            break;
    }

    auto before = m_cursor;
    // Anything else that produced printable text - Xutf8LookupString
    // already resolves Shift/level via the active keyboard mapping.
    for (int i = 0; i < len; ++i)
    {
        unsigned char c = static_cast<unsigned char>(buffer[i]);

        if (c < 0x20 || c == 0x7f) // control character, e.g. an unhandled Ctrl+combo - not text
            continue;

        m_query.insert(m_query.begin() + static_cast<long>(m_cursor), static_cast<char>(c));
        ++m_cursor;
    }
    if (m_cursor == before) return LauncherResult::Editing;
    UpdateMatches();
    Redraw();
    return LauncherResult::Editing;
}

int Launcher::IconSize() const { return std::clamp(m_font.Height() + 6, 24, 56); }
int Launcher::RowHeight() const { return IconSize() + 12; }
int Launcher::Header() const { return RowHeight() + 24; }

int Launcher::VisibleRows() const
{
    return std::clamp((m_geometry.height - Header() - 8) / RowHeight(), 1, 64);
}

void Launcher::KeepVisible()
{
    auto rows = std::size_t(VisibleRows());
    m_scrollOffset = std::min(m_scrollOffset, m_matches.size() > rows ? m_matches.size() - rows : 0);
    if (m_selectedIndex < m_scrollOffset) m_scrollOffset = m_selectedIndex;
    if (m_selectedIndex >= m_scrollOffset + rows) m_scrollOffset = m_selectedIndex + 1 - rows;
}

void Launcher::Resize(int width, int height)
{
    if (width == m_geometry.width && height == m_geometry.height) return;
    m_geometry.width = width;
    m_geometry.height = height;
    KeepVisible();
    Redraw();
}

void Launcher::OnReady()
{
    bool repaint = m_icons.Collect();
    bool changed;
    {
        std::lock_guard lock(m_indexMutex);
        changed = m_indexChanged;
        m_indexChanged = false;
    }
    if (!m_open) return;
    if (changed)
    {
        // Preserve an intentional selection during a live metadata refresh.
        MatchResult previous{};
        if (m_selectedIndex < m_matches.size()) previous = m_matches[m_selectedIndex];
        auto offset = m_scrollOffset;
        UpdateMatches();
        if (!previous.label.empty() && previous.type != MatchType::Internet)
        {
            for (size_t i = 0; i < m_matches.size(); ++i)
            {
                auto& item = m_matches[i];
                if (item.type == previous.type && item.command == previous.command && item.path == previous.path)
                {
                    m_selectedIndex = i;
                    m_scrollOffset = offset;
                    KeepVisible();
                    break;
                }
            }
        }
    }
    if (changed || repaint) Redraw();
}

void Launcher::HandleExpose()
{
    if (m_open) Present();
}

void Launcher::HandleButtonPress(const XButtonEvent& event)
{
    if (!m_open || m_matches.empty()) return;
    auto rows = std::size_t(VisibleRows());
    if (event.button == Button4 && m_scrollOffset) --m_scrollOffset;
    else if (event.button == Button5 && m_scrollOffset + rows < m_matches.size()) ++m_scrollOffset;
    else if (event.button == Button1 && event.y >= Header())
    {
        auto row = std::size_t((event.y - Header()) / RowHeight());
        if (row >= rows || row + m_scrollOffset >= m_matches.size()) return;
        m_selectedIndex = m_scrollOffset + row;
    }
    else return;
    m_selectedIndex = std::clamp(m_selectedIndex, m_scrollOffset, m_scrollOffset + rows - 1);
    Redraw();
}

void Launcher::Present()
{
    if (!m_frame) return;
    auto display = m_connection.GetDisplay();
    XCopyArea(display, m_frame, m_window, m_gc, 0, 0, m_frameWidth, m_frameHeight, 0, 0);
    if (m_caretOn && m_caretX)
    {
        XSetForeground(display, m_gc, m_borderPixel);
        XFillRectangle(display, m_window, m_gc, m_caretX, 16, 2, Header() - 40);
    }
    XFlush(display);
}

void Launcher::Blink()
{
    if (!m_open || !m_frame || !m_caretX) return;
    m_caretOn = !m_caretOn;
    auto display = m_connection.GetDisplay();
    if (m_caretOn && m_caretX)
    {
        XSetForeground(display, m_gc, m_borderPixel);
        XFillRectangle(display, m_window, m_gc, m_caretX, 16, 2, Header() - 40);
    }
    else
        XCopyArea(display, m_frame, m_window, m_gc, m_caretX, 16, 2, Header() - 40, m_caretX, 16);
    XFlush(display);
}

void Launcher::Redraw(bool present)
{
    if (!m_open || !m_window) return;
    auto display = m_connection.GetDisplay();
    int screen = m_connection.Screen();
    auto visual = DefaultVisual(display, screen);
    auto map = DefaultColormap(display, screen);
    int width = m_geometry.width, height = m_geometry.height;
    if (width != m_frameWidth || height != m_frameHeight)
    {
        if (m_xftDraw) XftDrawDestroy(m_xftDraw);
        if (m_frame) XFreePixmap(display, m_frame);
        m_frame = XCreatePixmap(display, m_window, width, height, DefaultDepth(display, screen));
        m_xftDraw = XftDrawCreate(display, m_frame, visual, map);
        m_frameWidth = width;
        m_frameHeight = height;
    }
    auto fill = [&](int x, int y, int w, int h, unsigned long pixel) {
        if (w < 1 || h < 1) return;
        XSetForeground(display, m_gc, pixel);
        XFillRectangle(display, m_frame, m_gc, x, y, w, h);
    };
    auto blend = [&](unsigned long color, int weight) {
        unsigned long result = 0;
        for (int shift : {0, 8, 16})
            result |= ((((color >> shift) & 255) * weight +
                        ((m_backgroundPixel >> shift) & 255) * (100 - weight)) / 100) << shift;
        return result;
    };
    auto muted = blend(m_foregroundPixel, 72);
    auto highlight = blend(m_borderPixel, 21);
    fill(0, 0, width, height, m_backgroundPixel);
    m_caretX = 0;
    if (width < 144 || height < Header() + RowHeight() || !m_xftDraw)
    {
        if (present) Present();
        return;
    }
    TextColor fg(display, visual, map, m_foregroundPixel);
    TextColor secondary(display, visual, map, muted);
    TextColor accent(display, visual, map, m_borderPixel);
    auto text = [&](int x, int y, const std::string& label, const TextColor& color) {
        m_font.DrawString(m_xftDraw, x, y + m_font.Ascent() - m_font.Height() / 2, label, color.Get());
    };
    auto clip = [&](int left, int right, int y, int h) {
        XRectangle rect{short(left), short(y), static_cast<unsigned short>(std::max(1, right-left)),
                        static_cast<unsigned short>(h)};
        XftDrawSetClipRectangles(m_xftDraw, 0, 0, &rect, 1);
    };
    int center = Header()/2 - 4;
    int start = 20 + IconSize() + 12;
    std::string count = std::to_string(m_matches.size());
    int right = width - 20 - m_font.TextWidth(count);
    text(right, center, count, secondary);
    XSetForeground(display, m_gc, m_borderPixel);
    int cx = 20 + IconSize()/2;
    XSetLineAttributes(display, m_gc, 2, LineSolid, CapRound, JoinRound);
    XDrawArc(display, m_frame, m_gc, cx-9, center-9, 13, 13, 0, 360*64);
    XDrawLine(display, m_frame, m_gc, cx+3, center+3, cx+9, center+9);
    XSetLineAttributes(display, m_gc, 0, LineSolid, CapButt, JoinMiter);
    clip(start, right-12, 0, Header()-8);
    int advance = m_font.TextWidth(m_query.substr(0, m_cursor));
    m_caretX = std::min(start + advance, right - 14);
    if (m_query.empty()) text(start + 6, center, "Search apps and files", secondary);
    else text(m_caretX - advance, center, m_query, fg);
    XftDrawSetClip(m_xftDraw, nullptr);
    fill(16, Header()-8, width-32, 1, blend(m_foregroundPixel, 22));

    int rows = VisibleRows();
    auto end = std::min(m_matches.size(), m_scrollOffset + rows);
    std::vector<std::string> names;
    if (m_matches.empty())
        text(20, Header() + RowHeight()/2, m_appsReady ? "No matches" : "Loading applications…", secondary);
    for (auto i = m_scrollOffset; i < end; ++i)
    {
        int y = Header() + int(i - m_scrollOffset)*RowHeight();
        auto& match = m_matches[i];
        if (i == m_selectedIndex)
        {
            fill(10, y, width-20, RowHeight(), highlight);
            fill(10, y+5, 3, RowHeight()-10, m_borderPixel);
        }
        clip(start, width-24, y, RowHeight());
        text(start, y + RowHeight()/2, match.label, i == m_selectedIndex ? accent : fg);
        names.push_back(match.icon.empty() ? "application-x-executable" : match.icon);
    }
    XftDrawSetClip(m_xftDraw, nullptr);
    if (m_matches.size() > std::size_t(rows))
    {
        int track = RowHeight()*rows;
        int thumb = std::max(12, int(track*std::size_t(rows)/m_matches.size()));
        int top = (track-thumb)*m_scrollOffset/(m_matches.size()-rows);
        fill(width-6, Header()+top, 2, thumb, muted);
    }

    m_icons.Request(names, IconSize());
    auto surface = cairo_xlib_surface_create(display, m_frame, visual, width, height);
    auto cr = cairo_create(surface);
    for (std::size_t row = 0; row < names.size(); ++row)
    {
        int y = Header() + int(row)*RowHeight() + 6;
        auto& icons = m_icons.Visible();
        if (auto found = icons.find(names[row]); found != icons.end())
        {
            cairo_set_source_surface(cr, found->second.get(), 20, y);
            cairo_rectangle(cr, 20, y, IconSize(), IconSize());
            cairo_fill(cr);
        }
        else
        {
            // Always recognizable, including before asynchronous decoding,
            // for corrupt files and on systems without a fallback theme.
            cairo_set_source_rgb(cr, ((muted>>16)&255)/255., ((muted>>8)&255)/255., (muted&255)/255.);
            for (int x : {-8, 1})
                for (int dy : {-8, 1})
                    cairo_rectangle(cr, cx+x, y + IconSize()/2+dy, 7, 7);
            cairo_fill(cr);
        }
    }
    cairo_destroy(cr);
    cairo_surface_destroy(surface);
    if (present) Present();
}

void Launcher::UpdateMatches()
{
    m_matches.clear();
    m_selectedIndex = 0;
    m_scrollOffset = 0;

    std::string queryLower = Scoring::Fold(m_query);

    {
        std::lock_guard<std::mutex> lock(m_indexMutex);

        for (const auto& app : m_index)
        {
            Scoring::Bonuses bonuses;
            bonuses.popularityBonus = app.popularity;

            if (const HistoryRecord* history = m_history.Find(app.desktopId))
            {
                // Bullet 10, "Launch history bonus".
                bonuses.launchCountBonus = std::min(300, history->launchCount * 15);

                // HistoryStore's blended frecency signal, folded in as
                // its own small bonus (see HistoryStore::RecordLaunch).
                bonuses.favoriteBonus = static_cast<int>(std::min(150.0, history->favoriteScore * 10.0));

                bonuses.recencyBonus = RecencyBonus(history->lastLaunchEpoch);
            }

            int score = Scoring::ScoreApp(app, queryLower, bonuses);

            if (score == Scoring::kNoMatch)
                continue;

            MatchResult match;
            match.type = MatchType::Application;
            match.label = app.name;
            match.command = app.desktopId;
            match.desktopId = app.desktopId;
            match.icon = app.icon;
            match.score = score;
            m_matches.push_back(std::move(match));
        }

        // Preserves the previous behaviour exactly: files only ever
        // show up once something has actually been typed, never as
        // part of the empty-query "list everything" view.
        if (!m_query.empty())
        {
            for (const auto& file : m_files)
            {
                int score = Scoring::BestFieldMatch(queryLower, file.nameLower, file.nameWords);

                if (score == Scoring::kNoMatch)
                    continue;

                MatchResult match;
                match.type = MatchType::File;
                match.label = file.name;
                match.path = file.path;
                match.isDirectory = file.isDirectory;
                match.icon = file.isDirectory ? "folder" : "text-x-generic";
                match.score = score;
                m_matches.push_back(std::move(match));
            }
        }
    }

    // A pasted URI is an open request, including non-web schemes.
    // It must never reach the raw command or web-search fallback.
    const auto colon = m_query.find(':');
    if (colon != std::string::npos && colon > 0 &&
        std::isalpha(static_cast<unsigned char>(m_query[0])) &&
        m_query.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+.-") == colon)
    {
        MatchResult match;
        match.type = MatchType::Internet;
        match.label = m_query;
        match.icon = "web-browser";
        match.command = m_query;
        match.priority = true;
        match.score = 1000;
        m_matches.push_back(std::move(match));
    }
    else
        BuildInternetMatches(!m_matches.empty());

    std::sort(
        m_matches.begin(),
        m_matches.end(),
        [](const MatchResult& a, const MatchResult& b)
        {
            // A recognized smart-search prefix ("yt cats") is an
            // explicit, unambiguous request - it always wins, even
            // over an Application match.
            if (a.priority != b.priority)
                return a.priority;

            // Otherwise: Application, then File, then Internet - the
            // enum is declared in exactly that order for this reason.
            if (a.type != b.type)
                return static_cast<int>(a.type) < static_cast<int>(b.type);

            if (a.score != b.score) return a.score > b.score;
            if (a.label != b.label) return a.label < b.label;
            return a.desktopId < b.desktopId;
        });

    if (m_selectedIndex >= m_matches.size())
    {
        m_selectedIndex = 0;
        m_scrollOffset = 0;
    }
}

void Launcher::BuildInternetMatches(
    bool haveLocalResults)
{
    if (!m_internetSearchEnabled || m_query.empty())
        return;

    // SMART SEARCH: a recognized leading word ("yt cats", "wiki x11",
    // ...) always offers that engine, whether or not local results
    // exist - it's a deliberate request, not a fallback.
    std::size_t space = m_query.find(' ');

    if (space != std::string::npos && space > 0)
    {
        std::string prefix = Utils::Lower(m_query.substr(0, space));
        std::string rest = Utils::Trim(m_query.substr(space + 1));

        if (!rest.empty())
        {
            for (const auto& mapping : kSmartPrefixes)
            {
                if (prefix != mapping.prefix)
                    continue;

                AddInternetMatch(mapping.engineId, rest, /*priority=*/true);
                return; // unambiguous - no need to also offer a fallback suggestion below
            }
        }
    }

    // Otherwise: only offer to search the web when there's nothing
    // useful to show locally, and only if configured to do so.
    if (haveLocalResults || !m_searchWhenNoResults)
        return;

    AddInternetMatch(m_defaultSearchEngine, m_query, false);

    if (!m_fallbackSearchEngine.empty() && m_fallbackSearchEngine != m_defaultSearchEngine)
        AddInternetMatch(m_fallbackSearchEngine, m_query, false);
}

void Launcher::AddInternetMatch(
    const std::string& engineId,
    const std::string& queryText,
    bool priority)
{
    std::string url = BuildSearchUrl(engineId, queryText, m_customSearchUrl);

    if (url.empty())
        return; // unrecognized engine id and no usable custom URL - nothing sensible to offer

    MatchResult match;
    match.type = MatchType::Internet;
    match.icon = "web-browser";
    match.label = "Search " + DisplayNameForEngine(engineId) + " for \"" + queryText + "\"";

    match.command = url;

    match.priority = priority;
    match.score = priority ? 1000 : 0;

    m_matches.push_back(std::move(match));
}

void Launcher::StartIndexRebuild(bool includeFiles)
{
    {
        std::lock_guard lock(m_indexMutex);
        m_pendingHidden = m_showHiddenApps;
        m_pendingStrict = m_strictFiltering;
        m_pendingFiles |= includeFiles;
        m_pendingBuild = true;
        if (m_building) return;
        m_building = true;
    }
    if (m_buildThread.joinable()) m_buildThread.join();
    m_buildThread = std::thread([this]() {
        std::unique_lock lock(m_indexMutex);
        while (m_pendingBuild)
        {
            bool hidden = m_pendingHidden, strict = m_pendingStrict, files = m_pendingFiles;
            m_pendingBuild = m_pendingFiles = false;
            lock.unlock();
            RebuildIndexAndFiles(hidden, strict, files);
            lock.lock();
        }
        m_building = false;
    });
}

void Launcher::RebuildIndexAndFiles(bool includeHidden, bool strictFiltering, bool includeFiles)
{
    auto apps = AppIndex::Catalog(includeHidden, strictFiltering, false);
    Scoring::PrepareForSearch(apps);
    for (auto& app : apps) app.popularity = GetPopularityScore(app);
    {
        std::lock_guard lock(m_indexMutex);
        m_index.swap(apps);
        m_indexChanged = true;
        m_appsReady = true;
    }
    m_icons.Notify();
    if (!includeFiles || m_stopping) return;
    auto files = ScanHomeFiles(m_stopping);
    {
        std::lock_guard lock(m_indexMutex);
        m_files.swap(files);
        m_indexChanged = true;
    }
    m_icons.Notify();
}

void Launcher::ReloadDesktopEntries(bool includeFiles)
{
    if (includeFiles) m_icons.Invalidate();
    StartIndexRebuild(includeFiles);
}

}
