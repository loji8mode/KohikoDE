// Regression test for WallpaperManager's parsing/resolution logic -
// no X11 needed (Monitor/Workspace are both deliberately X11-free -
// see their own header comments) - plus a real-inotify regression
// suite for RefreshWatches()/Poll() (see "-- Idle-CPU regression --"
// below), which needs no X11 either since RefreshWatches() takes a
// plain path list rather than a MonitorManager specifically so this
// is possible - exercises the same real Linux inotify
// AppDirWatcher's own test does, against throwaway temp directories.
//
// The very last section, "-- Skipping a genuinely redundant
// re-render --", is the one part of this file that needs a real X11
// connection (ApplyToRoot() itself does real rendering) - same
// "gracefully skip without a real, even if headless/Xvfb, $DISPLAY"
// deal as test_monitormanager/test_svgrenderer/test_bar, but *only*
// for that one section, since everything above it doesn't need one
// and this file is (unlike those three) wired into the main `test`
// Makefile target unconditionally.
//
// Build & run: see the "test-wallpapermanager" target in the Makefile.

#include "WallpaperManager.h"

#include "Config.h"
#include "Monitor.h"
#include "MonitorManager.h"
#include "Workspace.h"
#include "WorkspaceManager.h"
#include "XConnection.h"

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>

#include <sys/select.h>

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

using namespace Kohiko;

namespace
{

int g_pass = 0;

void Check(bool condition, const char* what)
{
    if (condition)
    {
        ++g_pass;
        std::printf("  PASS: %s\n", what);
    }
    else
    {
        std::printf("  FAIL: %s\n", what);
        std::exit(1);
    }
}

Config LoadConfigFromText(const std::filesystem::path& path, const std::string& text)
{
    std::ofstream file(path, std::ios::trunc);
    file << text;
    file.close();

    Config config;
    config.Load(path.string());
    return config;
}

// Waits up to `timeoutMs` for `fd` to become readable - same helper
// (and same reasoning: local-filesystem inotify events are
// effectively immediate, but this avoids flakiness under load) as
// tests/test_appdirwatcher.cpp's own WaitReadable().
bool WaitReadable(int fd, int timeoutMs)
{
    fd_set readSet;
    FD_ZERO(&readSet);
    FD_SET(fd, &readSet);

    timeval timeout{};
    timeout.tv_sec = timeoutMs / 1000;
    timeout.tv_usec = (timeoutMs % 1000) * 1000;

    return select(fd + 1, &readSet, nullptr, nullptr, &timeout) > 0;
}

// A Monitor showing `workspaceId` on a workspace object owned by the
// caller (kept alive via the returned unique_ptr) - Monitor only ever
// stores a raw Workspace* (MonitorManager/WorkspaceManager own the
// real objects in production - see Monitor.h's own comment), so the
// test has to keep the Workspace itself alive exactly the same way.
std::unique_ptr<Workspace> MakeMonitor(Monitor& monitor, const std::string& name, int workspaceId)
{
    monitor.SetName(name);
    auto workspace = std::make_unique<Workspace>(workspaceId);
    monitor.SetWorkspace(workspace.get());
    return workspace;
}

}

int main()
{
    std::filesystem::path tempDir =
        std::filesystem::temp_directory_path() / "kohiko-test-wallpapermanager";
    std::filesystem::remove_all(tempDir);
    std::filesystem::create_directories(tempDir);

    std::filesystem::path configPath = tempDir / "kohiko.conf";

    std::printf("-- Nothing configured at all - resolves to empty (background color only) --\n");
    {
        Config config = LoadConfigFromText(configPath, "# empty\n");
        WallpaperManager wallpapers;
        wallpapers.Configure(config);

        Monitor monitor(1);
        auto ws = MakeMonitor(monitor, "eDP-1", 1);

        auto resolved = wallpapers.ResolveFor(monitor);
        Check(resolved.path.empty(), "no wallpaper.default, no rules -> empty path");
        Check(wallpapers.BackgroundColor() == 0x000000, "default background color is black");
    }

    std::printf("\n-- wallpaper.default applies when nothing more specific matches --\n");
    {
        Config config = LoadConfigFromText(configPath,
            "wallpaper.default=/wallpapers/nebula.png\n"
            "wallpaper.mode=fit\n");
        WallpaperManager wallpapers;
        wallpapers.Configure(config);

        Monitor monitor(1);
        auto ws = MakeMonitor(monitor, "eDP-1", 1);

        auto resolved = wallpapers.ResolveFor(monitor);
        Check(resolved.path == "/wallpapers/nebula.png", "resolves to wallpaper.default's path");
        Check(resolved.mode == ImageScaleMode::Fit, "resolves to wallpaper.mode's mode");
    }

    std::printf("\n-- A monitor-specific rule overrides wallpaper.default --\n");
    {
        Config config = LoadConfigFromText(configPath,
            "wallpaper.default=/wallpapers/nebula.png\n"
            "wallpaper.monitor=eDP-1,path=/wallpapers/skyline.png,mode=center\n");
        WallpaperManager wallpapers;
        wallpapers.Configure(config);

        Monitor matching(1);
        auto ws1 = MakeMonitor(matching, "eDP-1", 1);
        auto matchResolved = wallpapers.ResolveFor(matching);
        Check(matchResolved.path == "/wallpapers/skyline.png", "the matching monitor gets its own rule's path");
        Check(matchResolved.mode == ImageScaleMode::Center, "...and its own rule's mode");

        Monitor other(2);
        auto ws2 = MakeMonitor(other, "HDMI-1", 1);
        auto otherResolved = wallpapers.ResolveFor(other);
        Check(otherResolved.path == "/wallpapers/nebula.png",
              "a different monitor with no rule of its own falls back to wallpaper.default");
    }

    std::printf("\n-- A workspace-specific rule overrides a monitor-specific rule --\n");
    {
        Config config = LoadConfigFromText(configPath,
            "wallpaper.default=/wallpapers/nebula.png\n"
            "wallpaper.monitor=eDP-1,path=/wallpapers/skyline.png\n"
            "wallpaper.workspace=3,path=/wallpapers/violet-peak.png,mode=stretch\n");
        WallpaperManager wallpapers;
        wallpapers.Configure(config);

        Monitor monitor(1);
        auto wsOther = MakeMonitor(monitor, "eDP-1", 1); // workspace 1 - no workspace rule for this one
        auto resolvedWs1 = wallpapers.ResolveFor(monitor);
        Check(resolvedWs1.path == "/wallpapers/skyline.png",
              "on workspace 1 (no workspace rule), the monitor rule still applies");

        monitor.SetWorkspace(nullptr);
        Workspace ws3(3);
        monitor.SetWorkspace(&ws3);
        auto resolvedWs3 = wallpapers.ResolveFor(monitor);
        Check(resolvedWs3.path == "/wallpapers/violet-peak.png",
              "switched to workspace 3 - the workspace rule now wins over the monitor rule");
        Check(resolvedWs3.mode == ImageScaleMode::Stretch, "...with its own mode");
    }

    std::printf("\n-- Every scale mode keyword parses correctly --\n");
    {
        Config config = LoadConfigFromText(configPath,
            "wallpaper.monitor=A,path=/x.png,mode=fill\n"
            "wallpaper.monitor=B,path=/x.png,mode=fit\n"
            "wallpaper.monitor=C,path=/x.png,mode=center\n"
            "wallpaper.monitor=D,path=/x.png,mode=stretch\n");
        WallpaperManager wallpapers;
        wallpapers.Configure(config);

        Monitor a(1); auto wsa = MakeMonitor(a, "A", 1);
        Monitor b(2); auto wsb = MakeMonitor(b, "B", 1);
        Monitor c(3); auto wsc = MakeMonitor(c, "C", 1);
        Monitor d(4); auto wsd = MakeMonitor(d, "D", 1);

        Check(wallpapers.ResolveFor(a).mode == ImageScaleMode::Fill, "mode=fill parses correctly");
        Check(wallpapers.ResolveFor(b).mode == ImageScaleMode::Fit, "mode=fit parses correctly");
        Check(wallpapers.ResolveFor(c).mode == ImageScaleMode::Center, "mode=center parses correctly");
        Check(wallpapers.ResolveFor(d).mode == ImageScaleMode::Stretch, "mode=stretch parses correctly");
    }

    std::printf("\n-- A rule with no mode= falls back to wallpaper.mode --\n");
    {
        Config config = LoadConfigFromText(configPath,
            "wallpaper.mode=center\n"
            "wallpaper.monitor=eDP-1,path=/x.png\n");
        WallpaperManager wallpapers;
        wallpapers.Configure(config);

        Monitor monitor(1);
        auto ws = MakeMonitor(monitor, "eDP-1", 1);
        Check(wallpapers.ResolveFor(monitor).mode == ImageScaleMode::Center,
              "no mode= on the rule itself -> falls back to the global wallpaper.mode");
    }

    std::printf("\n-- A malformed rule (no path=) is silently skipped, not fatal --\n");
    {
        Config config = LoadConfigFromText(configPath,
            "wallpaper.default=/wallpapers/nebula.png\n"
            "wallpaper.monitor=eDP-1,mode=fill\n"); // no path= at all
        WallpaperManager wallpapers;
        wallpapers.Configure(config);

        Monitor monitor(1);
        auto ws = MakeMonitor(monitor, "eDP-1", 1);
        Check(wallpapers.ResolveFor(monitor).path == "/wallpapers/nebula.png",
              "a rule missing path= is ignored entirely - falls through to wallpaper.default");
    }

    std::printf("\n-- A non-numeric wallpaper.workspace= id is silently skipped --\n");
    {
        Config config = LoadConfigFromText(configPath,
            "wallpaper.default=/wallpapers/nebula.png\n"
            "wallpaper.workspace=notanumber,path=/x.png\n");
        WallpaperManager wallpapers;
        wallpapers.Configure(config);

        Monitor monitor(1);
        auto ws = MakeMonitor(monitor, "eDP-1", 1);
        Check(wallpapers.ResolveFor(monitor).path == "/wallpapers/nebula.png",
              "a malformed workspace id doesn't crash and doesn't match anything");
    }

    std::printf("\n-- A later rule for the same monitor overrides an earlier one --\n");
    {
        Config config = LoadConfigFromText(configPath,
            "wallpaper.monitor=eDP-1,path=/first.png\n"
            "wallpaper.monitor=eDP-1,path=/second.png\n");
        WallpaperManager wallpapers;
        wallpapers.Configure(config);

        Monitor monitor(1);
        auto ws = MakeMonitor(monitor, "eDP-1", 1);
        Check(wallpapers.ResolveFor(monitor).path == "/second.png",
              "the later line for the same output name wins");
    }

    std::printf("\n-- wallpaper.background_color parses as a hex color --\n");
    {
        Config config = LoadConfigFromText(configPath, "wallpaper.background_color=0x1e1e2e\n");
        WallpaperManager wallpapers;
        wallpapers.Configure(config);
        Check(wallpapers.BackgroundColor() == 0x1e1e2eUL, "background_color parses correctly");
    }

    std::printf("\n-- Idle-CPU regression (0.20.5): RefreshWatches()/Poll() around inotify_rm_watch()'s own IN_IGNORED --\n");
    std::printf("   (see CHANGELOG.md's 0.20.5 entry for the full root-cause writeup)\n");
    {
        std::filesystem::path dirA = tempDir / "wallpapers-a";
        std::filesystem::path dirB = tempDir / "wallpapers-b";
        std::filesystem::create_directories(dirA);
        std::filesystem::create_directories(dirB);

        std::filesystem::path fileA = dirA / "violet-peak.png";
        std::filesystem::path fileB = dirB / "nebula.png";

        { std::ofstream(fileA) << "not a real png - content doesn't matter for watch bookkeeping"; }
        { std::ofstream(fileB) << "not a real png - content doesn't matter for watch bookkeeping"; }

        WallpaperManager wallpapers;

        std::printf("\n  -- Installing the initial watch --\n");
        wallpapers.RefreshWatches({ fileA.string() });
        Check(wallpapers.Available(), "inotify initialized by the first RefreshWatches() call");
        Check(wallpapers.Fd() >= 0, "Fd() returns a valid descriptor");
        Check(!WaitReadable(wallpapers.Fd(), 200), "installing the watch itself generates no event");
        Check(!wallpapers.Poll(), "...and Poll() confirms nothing is pending");

        std::printf("\n  -- THE ACTUAL FIX: repeatedly re-processing the *same* resolved path --\n");
        std::printf("     (exactly what ApplyToRoot() -> RefreshWatches() did on every single\n");
        std::printf("     Poll()-triggered re-render before this fix, even with zero real\n");
        std::printf("     filesystem activity - this is the idle-desktop 94%%-CPU loop itself)\n");
        {
            bool anyStrayEvent = false;

            for (int i = 0; i < 50; ++i)
            {
                // Nothing about the resolved wallpaper changed - same
                // single path, same directory - so this must be a
                // total no-op against an already-correct watch set.
                // Before the fix, RefreshWatches() unconditionally
                // tore down and rebuilt the watch every single time
                // this was called, and each teardown
                // (inotify_rm_watch()) generated a fresh, readable
                // IN_IGNORED event on this exact fd - which is
                // precisely the "unrelated/empty event" this
                // regression test is about: it carries no actual
                // wallpaper-file change, yet the pre-fix Poll() (which
                // didn't look at the event mask at all) would have
                // reported it as one anyway, and the watch descriptor
                // returned by inotify_add_watch() would keep
                // incrementing every iteration - exactly the "watch ID
                // increments every cycle" from the live strace.
                wallpapers.RefreshWatches({ fileA.string() });

                if (WaitReadable(wallpapers.Fd(), 20))
                    anyStrayEvent = true;
            }

            Check(!anyStrayEvent,
                "50 repeated RefreshWatches() calls with an unchanged path never make the fd readable "
                "- i.e. the watch is never torn down/recreated when nothing actually changed");
            Check(!wallpapers.Poll(),
                "...and Poll() confirms there is still nothing queued after all 50 calls");
        }

        std::printf("\n  -- A *real* directory-set change still legitimately swaps the watch --\n");
        {
            // This is the one case that's still SUPPOSED to touch the
            // underlying inotify watch: the resolved wallpaper moved
            // to a different directory entirely (e.g. wallpaper.default
            // edited to point elsewhere, or a workspace switched onto
            // a monitor with a different wallpaper.workspace= rule).
            wallpapers.RefreshWatches({ fileB.string() });

            Check(WaitReadable(wallpapers.Fd(), 200),
                "swapping to a genuinely different directory *does* generate one IN_IGNORED (dirA's removal) - as expected");

            std::printf("\n  -- ...but Poll() correctly does not mistake that removal for a content change --\n");
            Check(!wallpapers.Poll(),
                "Poll() reads the IN_IGNORED from the real watch swap above and correctly reports no change "
                "(IN_IGNORED carries no file-content information)");

            std::printf("\n  -- ...and the swap itself doesn't cascade into repeated re-processing --\n");
            int cascadeIterations = 0;

            // The exact shape of WindowManager::HandleWallpaperFileChanged():
            // "if Poll() says something changed, call ApplyToRoot()
            // again (which calls RefreshWatches() again)". Capped well
            // above any legitimate iteration count as a safety valve -
            // against the pre-fix code this loop does not terminate on
            // its own at all.
            while (wallpapers.Poll() && cascadeIterations <= 200)
            {
                ++cascadeIterations;
                wallpapers.RefreshWatches({ fileB.string() });
            }

            Check(cascadeIterations == 0,
                "the one real watch swap above triggers zero follow-up RefreshWatches() calls "
                "- no infinite/runaway watch-recreation loop");
        }

        std::printf("\n  -- Live-reload still works: an actual wallpaper file replace is still caught --\n");
        {
            Check(!WaitReadable(wallpapers.Fd(), 200), "quiescent again after the checks above");

            // The realistic "save" pattern this class's own comments
            // describe: write a new file, rename() it over the
            // original - replaces the inode entirely rather than
            // editing it in place.
            std::filesystem::path replacement = dirB / "nebula.png.tmp";
            { std::ofstream(replacement) << "a new wallpaper's worth of bytes"; }
            std::filesystem::rename(replacement, fileB);

            Check(WaitReadable(wallpapers.Fd(), 2000),
                "the fd becomes readable after a real wallpaper file replace");
            Check(wallpapers.Poll(),
                "...and Poll() reports it as a real change (this is live-reload actually firing)");

            // ApplyToRoot() would now re-render and call this again -
            // confirms doing so doesn't itself manufacture more events
            // (same idempotency as above, now exercised right after a
            // genuine reload rather than from a freshly-installed watch).
            wallpapers.RefreshWatches({ fileB.string() });
            Check(!WaitReadable(wallpapers.Fd(), 200),
                "...and re-running RefreshWatches() right after a real reload is still a clean no-op");
        }

        std::printf("\n  -- Editing the watched file in place (no rename) is still caught too --\n");
        {
            { std::ofstream file(fileB, std::ios::app); file << "\nmore bytes appended in place"; }

            Check(WaitReadable(wallpapers.Fd(), 2000),
                "the fd becomes readable after an in-place edit");
            Check(wallpapers.Poll(), "...and Poll() reports it as a real change");
        }
    }

    std::printf("\n-- Skipping a genuinely redundant re-render (0.20.6) --\n");
    {
        const char* displayEnv = std::getenv("DISPLAY");

        if (!displayEnv || displayEnv[0] == '\0')
        {
            std::printf("  (skip: no $DISPLAY set - needs a real, even if headless/Xvfb, X server)\n");
        }
        else
        {
            XConnection connection;

            if (!connection.Connect())
            {
                std::printf("  (skip: could not open display \"%s\")\n", displayEnv);
            }
            else
            {
                Display* display = connection.GetDisplay();

                auto writeSolidPng = [](const std::filesystem::path& path, uint8_t r, uint8_t g, uint8_t b)
                {
                    // Minimal valid uncompressed 1x1 RGB PNG (CRC32 + Adler32).
                    auto crc32 = [](const std::vector<uint8_t>& buf, size_t start, size_t len) -> uint32_t
                    {
                        uint32_t c = 0xffffffffu;
                        for (size_t i = 0; i < len; ++i)
                        {
                            c ^= buf[start + i];
                            for (int k = 0; k < 8; ++k)
                                c = (c & 1) ? (0xedb88320u ^ (c >> 1)) : (c >> 1);
                        }
                        return c ^ 0xffffffffu;
                    };
                    auto adler32 = [](const std::vector<uint8_t>& d) -> uint32_t
                    {
                        uint32_t a = 1, bsum = 0;
                        for (uint8_t x : d) { a = (a + x) % 65521u; bsum = (bsum + a) % 65521u; }
                        return (bsum << 16) | a;
                    };
                    auto put32 = [](std::vector<uint8_t>& out, uint32_t v)
                    {
                        out.push_back((v >> 24) & 0xff);
                        out.push_back((v >> 16) & 0xff);
                        out.push_back((v >> 8) & 0xff);
                        out.push_back(v & 0xff);
                    };
                    auto chunk = [&](std::vector<uint8_t>& out, const char* type, const std::vector<uint8_t>& data)
                    {
                        put32(out, static_cast<uint32_t>(data.size()));
                        size_t start = out.size();
                        out.insert(out.end(), type, type + 4);
                        out.insert(out.end(), data.begin(), data.end());
                        put32(out, crc32(out, start, 4 + data.size()));
                    };
                    std::vector<uint8_t> png = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
                    std::vector<uint8_t> ihdr = {0,0,0,1, 0,0,0,1, 8, 2, 0, 0, 0};
                    chunk(png, "IHDR", ihdr);
                    std::vector<uint8_t> raw = {0, r, g, b}; // filter 0 + RGB
                    std::vector<uint8_t> zlib = {0x78, 0x01, 0x01, 0x04, 0x00, 0xfb, 0xff};
                    zlib.insert(zlib.end(), raw.begin(), raw.end());
                    put32(zlib, adler32(raw));
                    chunk(png, "IDAT", zlib);
                    chunk(png, "IEND", {});
                    std::ofstream out(path, std::ios::binary | std::ios::trunc);
                    out.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
                };

                auto rootPixel = [&]() -> unsigned long
                {
                    XImage* img = XGetImage(display, connection.Root(), 8, 8, 1, 1, AllPlanes, ZPixmap);
                    if (!img) return 0;
                    unsigned long px = XGetPixel(img, 0, 0) & 0xffffffUL;
                    XDestroyImage(img);
                    return px;
                };

                std::filesystem::path fileC = tempDir / "wallpapers-c" / "second-wallpaper.png";
                std::filesystem::create_directories(fileC.parent_path());
                writeSolidPng(fileC, 0x22, 0xaa, 0x44);

                std::filesystem::path fileD = tempDir / "wallpapers-d" / "first-wallpaper.png";
                std::filesystem::create_directories(fileD.parent_path());
                writeSolidPng(fileD, 0x22, 0x55, 0xcc);

                std::filesystem::path configPathA = tempDir / "kohiko-a.conf";
                { std::ofstream out(configPathA); out << "wallpaper.default=" << fileD.string() << "\n"; }

                std::filesystem::path configPathC = tempDir / "kohiko-c.conf";
                { std::ofstream out(configPathC); out << "wallpaper.default=" << fileC.string() << "\n"; }

                Config configA;
                configA.Load(configPathA.string());

                Config configC;
                configC.Load(configPathC.string());

                WorkspaceManager workspaces(10);
                MonitorManager monitors(connection, workspaces);
                monitors.Initialize(configA);

                Check(!monitors.All().empty(), "at least one monitor is available to render onto (Xvfb's own fallback)");

                WallpaperManager wallpapers2;
                wallpapers2.Configure(configA);

                auto requestsFor = [&](bool forceRerender, bool refreshRoot = false) -> unsigned long
                {
                    unsigned long before = XNextRequest(display);
                    wallpapers2.ApplyToRoot(connection, monitors, forceRerender, refreshRoot);
                    XSync(display, False);
                    return XNextRequest(display) - before;
                };

                unsigned long firstRenderRequests = requestsFor(false);
                std::printf("    (first-ever ApplyToRoot(): %lu X11 requests - always a full render)\n",
                            firstRenderRequests);
                Check(firstRenderRequests > 0, "the first-ever ApplyToRoot() call actually issues X11 requests");
                Check(rootPixel() == 0x2255ccUL, "first valid PNG rendered to root window");

                unsigned long repeatRequests = requestsFor(false);
                std::printf("    (immediate repeat, nothing changed: %lu X11 requests)\n", repeatRequests);
                Check(repeatRequests < firstRenderRequests,
                    "calling ApplyToRoot() again with nothing changed issues far fewer requests than the first render");

                wallpapers2.Configure(configC);
                unsigned long realChangeRequests = requestsFor(false);
                std::printf("    (real change - wallpaper.default now points elsewhere: %lu X11 requests)\n",
                            realChangeRequests);
                Check(realChangeRequests >= firstRenderRequests / 2,
                    "a genuine wallpaper change is back to full-render magnitude, not the cheap skip path");
                Check(realChangeRequests > repeatRequests,
                    "...clearly more than the cheap no-op repeat cost, confirming the skip didn't quietly \"win\" here");
                Check(rootPixel() == 0x22aa44UL, "second valid PNG rendered to root window");

                unsigned long quietAgainRequests = requestsFor(false);
                std::printf("    (nothing changed again: %lu X11 requests)\n", quietAgainRequests);
                Check(quietAgainRequests < firstRenderRequests / 2,
                    "the skip path re-engages on the very next call after a real change, not just once");

                unsigned long forcedRequests = requestsFor(true);
                std::printf("    (forceRerender=true, config unchanged: %lu X11 requests)\n", forcedRequests);
                Check(forcedRequests >= firstRenderRequests / 2,
                    "forceRerender=true always does a full render, even with an otherwise-unchanged resolved state - "
                    "this is what keeps live-reload (Poll() detecting an in-place file edit) working");

                unsigned long afterForcedRequests = requestsFor(false);
                std::printf("    (immediately after that, forceRerender=false again, nothing changed: %lu X11 requests)\n",
                            afterForcedRequests);
                Check(afterForcedRequests < firstRenderRequests / 2,
                    "...and the very next ordinary call goes right back to the cheap skip path");

                std::printf("\n-- Wallpaper disappearance regressions (1.1.0) --\n");
                // 1. Corrupt/unreadable file must preserve the last good root pixmap AND leave cache invalid.
                { std::ofstream(fileC, std::ios::trunc) << "corrupt png payload"; }
                wallpapers2.ApplyToRoot(connection, monitors, true);
                XSync(display, False);
                Check(rootPixel() == 0x22aa44UL,
                    "corrupt wallpaper file preserves last good root wallpaper instead of turning black");

                // Replacing with a valid blue PNG must recover even with forceRerender=false because cache was NOT poisoned.
                writeSolidPng(fileC, 0x33, 0x66, 0xdd);
                wallpapers2.ApplyToRoot(connection, monitors, false);
                XSync(display, False);
                Check(rootPixel() == 0x3366ddUL,
                    "cache was not marked valid after failed render; next non-forced ApplyToRoot recovers cleanly");

                // 2. External root clear + _XROOTPMAP_ID replacement triggers cheap event-driven recovery.
                Atom xrootAtom = XInternAtom(display, "_XROOTPMAP_ID", False);
                Pixmap fakeExternal = 0xdeadbeefUL;
                XSetWindowBackground(display, connection.Root(), BlackPixel(display, connection.Screen()));
                XChangeProperty(display, connection.Root(), xrootAtom, XA_PIXMAP, 32, PropModeReplace,
                                reinterpret_cast<const unsigned char*>(&fakeExternal), 1);
                XClearWindow(display, connection.Root());
                XSync(display, False);
                Check(rootPixel() == 0x000000UL, "sanity: external root clear turned desktop black");

                XPropertyEvent propEv{};
                propEv.type = PropertyNotify;
                propEv.display = display;
                propEv.window = connection.Root();
                propEv.atom = xrootAtom;
                propEv.state = PropertyNewValue;
                Check(wallpapers2.HandleRootPropertyNotify(connection, monitors, propEv),
                    "HandleRootPropertyNotify intercepts external _XROOTPMAP_ID replacement");
                XSync(display, False);
                Check(rootPixel() == 0x3366ddUL,
                    "external root background replacement restores current wallpaper without restart");

                // 3. Invalidated server pixmap + refreshRoot=true (DPMS/XRandR/unlock) recomposes and restores.
                auto prevHandler = XSetErrorHandler([](Display*, XErrorEvent*) { return 0; });
                Pixmap oldPixmap = wallpapers2.CurrentRootPixmap();
                XFreePixmap(display, oldPixmap);
                XSetWindowBackground(display, connection.Root(), BlackPixel(display, connection.Screen()));
                XClearWindow(display, connection.Root());
                XSync(display, False);
                Check(rootPixel() == 0x000000UL, "sanity: root is black after server pixmap invalidation");

                wallpapers2.ApplyToRoot(connection, monitors, false, true);
                XSync(display, False);
                XSetErrorHandler(prevHandler);
                Check(rootPixel() == 0x3366ddUL,
                    "refreshRoot=true detects invalidated pixmap via XGetGeometry and recomposes wallpaper");

                // 4. Subsequent normal call still skips cleanly (0.20.6 optimization preserved).
                unsigned long postRecoveryRepeat = requestsFor(false);
                Check(postRecoveryRepeat < firstRenderRequests / 2,
                    "skip path remains active after recovery");

                // 5. Burst guard caps repeated external _XROOTPMAP_ID churn within 2s.
                int handled = 0;
                for (int i = 0; i < 6; ++i)
                {
                    XChangeProperty(display, connection.Root(), xrootAtom, XA_PIXMAP, 32, PropModeReplace,
                                    reinterpret_cast<const unsigned char*>(&fakeExternal), 1);
                    if (wallpapers2.HandleRootPropertyNotify(connection, monitors, propEv))
                        ++handled;
                }
                XSync(display, False);
                Check(handled == 6, "HandleRootPropertyNotify consumes external churn events");
                Check(rootPixel() == 0x3366ddUL, "wallpaper remains intact under burst guard");
            }
        }
    }

    std::printf("\nALL %d CHECKS PASSED.\n", g_pass);
    std::filesystem::remove_all(tempDir);
    return 0;
}
