#include "AppIdentity.h"
#include "IconSurfaceCache.h"

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <cairo.h>

#include <cassert>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;
using namespace Kohiko;

namespace
{
void WriteFile(const fs::path& p, const std::string& content, mode_t mode = 0644)
{
    fs::create_directories(p.parent_path());
    std::ofstream out(p, std::ios::binary);
    out << content;
    out.close();
    ::chmod(p.c_str(), mode);
}

// 1x1 valid PNG (opaque bright red)
void WriteSolidPng(const fs::path& p, int w, int h, double r, double g, double b, double a = 1.0)
{
    fs::create_directories(p.parent_path());
    auto* s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
    auto* cr = cairo_create(s);
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_set_source_rgba(cr, r, g, b, a);
    cairo_paint(cr);
    cairo_destroy(cr);
    cairo_surface_write_to_png(s, p.c_str());
    cairo_surface_destroy(s);
}

std::uint32_t PixelAt(cairo_surface_t* s, int x, int y)
{
    cairo_surface_flush(s);
    const auto* base = cairo_image_surface_get_data(s);
    const int stride = cairo_image_surface_get_stride(s);
    return reinterpret_cast<const std::uint32_t*>(base + y * stride)[x];
}

void TestCommandParsing()
{
    bool flatpak = false;
    assert(AppIdentity::ExtractExecutableToken("discord --start-minimized", &flatpak) == "discord");
    assert(!flatpak);
    assert(AppIdentity::ExtractExecutableToken("env FOO=1 BAR='a b' /usr/bin/Telegram -- %U", &flatpak) == "/usr/bin/Telegram");
    assert(!flatpak);
    assert(AppIdentity::ExtractExecutableToken("'/opt/My App/my-app' --flag", &flatpak) == "/opt/My App/my-app");
    assert(AppIdentity::ExtractExecutableToken("flatpak run --branch=stable org.telegram.desktop", &flatpak) == "org.telegram.desktop");
    assert(flatpak);
    // Reject compound shell commands so arbitrary pipelines are never misattributed.
    assert(AppIdentity::ExtractExecutableToken("foo | bar").empty());
    assert(AppIdentity::ExtractExecutableToken("foo; bar").empty());
    assert(AppIdentity::ExtractExecutableToken("$(whoami)").empty());
    assert(AppIdentity::ExtractExecutableToken("foo && bar").empty());
    std::cout << "PASS AppIdentity command parsing\n";
}

void TestSyntheticMatchingAndWrapperSafety(const fs::path& tmp)
{
    const fs::path binDir = tmp / "bin";
    const fs::path canary = tmp / "must-not-run";
    fs::create_directories(binDir);

    // Wrapper 1: absolute exec target with canary that MUST NEVER execute.
    WriteFile(binDir / "fake-browser",
              "#!/bin/bash\ntouch '" + canary.string() + "'\nexec /opt/fake-browser/browser-bin \"$@\"\n",
              0755);

    // Wrapper 2: symlink -> wrapper script with $(dirname -- "$0")/real-bin.
    WriteFile(binDir / "realPlayer",
              "#!/bin/sh\ntouch '" + canary.string() + "'\nexec \"$(dirname -- \"$0\")/real-player-bin\" --tray \"$@\"\n",
              0755);
    fs::create_symlink(binDir / "realPlayer", binDir / "player-mini");
    WriteFile(binDir / "real-player-bin", "#!/bin/sh\nexit 0\n", 0755);

    const char* rawOldPath = std::getenv("PATH");
    const std::string oldPath = rawOldPath ? rawOldPath : "";
    std::string newPath = binDir.string() + (oldPath.empty() ? "" : (":" + oldPath));
    ::setenv("PATH", newPath.c_str(), 1);

    IndexedApp telegram{};
    telegram.desktopId = "org.telegram.desktop";
    telegram.name = "Telegram";
    telegram.execBinary = "Telegram";
    telegram.icon = "org.telegram.desktop";
    telegram.iconPath = (tmp / "telegram.svg").string();

    IndexedApp browser{};
    browser.desktopId = "zen";
    browser.name = "Zen Browser";
    browser.execBinary = "browser-bin";
    browser.startupWMClass = "zen";
    browser.icon = "fake-browser";
    browser.iconPath = (tmp / "browser.png").string();

    IndexedApp player{};
    player.desktopId = "realplayer";
    player.name = "Real Player";
    player.execBinary = "real-player-bin";
    player.icon = "realplayer";
    player.iconPath = (tmp / "player.svg").string();

    IndexedApp dup1{};
    dup1.desktopId = "dup-one";
    dup1.name = "Dup One";
    dup1.execBinary = "dup1";
    dup1.icon = "shared-generic";
    dup1.iconPath = (tmp / "dup1.png").string();

    IndexedApp dup2{};
    dup2.desktopId = "dup-two";
    dup2.name = "Dup Two";
    dup2.execBinary = "dup2";
    dup2.icon = "shared-generic";
    dup2.iconPath = (tmp / "dup2.png").string();

    std::vector<IndexedApp> catalog{telegram, browser, player, dup1, dup2};

    // Desktop entry matching (with/without .desktop, case-insensitive).
    assert(AppIdentity::MatchDesktopEntry(catalog, "org.telegram.desktop.desktop").app->desktopId == "org.telegram.desktop");
    assert(AppIdentity::MatchDesktopEntry(catalog, "ORG.TELEGRAM.DESKTOP").app->desktopId == "org.telegram.desktop");

    // Case-insensitive execBinary match ("Telegram" vs "telegram").
    auto mTg = AppIdentity::MatchCommand(catalog, "Telegram");
    assert(mTg.app && mTg.app->desktopId == "org.telegram.desktop");

    // Wrapper script exec target resolution (absolute path).
    auto mBr = AppIdentity::MatchCommand(catalog, "fake-browser");
    assert(mBr.app && mBr.app->desktopId == "zen");

    // Symlink -> wrapper script $(dirname -- "$0")/target resolution.
    auto mPl = AppIdentity::MatchCommand(catalog, "player-mini");
    assert(mPl.app && mPl.app->desktopId == "realplayer");

    // Ensure wrappers were NEVER executed!
    assert(!fs::exists(canary));

    // Flatpak command matching.
    auto mFp = AppIdentity::MatchCommand(catalog, "flatpak run org.telegram.desktop");
    assert(mFp.app && mFp.app->desktopId == "org.telegram.desktop");

    // Ambiguous icon name matching rejected when multiple apps share Icon=.
    assert(!AppIdentity::MatchCommand(catalog, "shared-generic"));

    // Notification app matching.
    auto mNotif1 = AppIdentity::MatchNotificationApp(catalog, "desktop:org.telegram.desktop", "Telegram");
    assert(mNotif1.app && mNotif1.app->desktopId == "org.telegram.desktop");
    auto mNotif2 = AppIdentity::MatchNotificationApp(catalog, "name:Zen Browser", "Zen Browser");
    assert(mNotif2.app && mNotif2.app->desktopId == "zen");
    assert(!AppIdentity::MatchNotificationApp(catalog, "name:Unknown Nonexistent App", "Unknown Nonexistent App"));

    // Window rule matching.
    auto mRule = AppIdentity::MatchWindowRuleIdentity(catalog, "", "zen");
    assert(mRule.app && mRule.app->desktopId == "zen");

    if (!oldPath.empty()) ::setenv("PATH", oldPath.c_str(), 1);
    std::cout << "PASS AppIdentity matching, wrappers (never executed), ambiguity rejection\n";
}

void TestRealHostAppsReadOnly()
{
    // Read-only check against real host desktop entries when installed.
    std::vector<std::string> targets = {"zen-browser", "discord", "Telegram", "hikoplayer-mini"};
    int resolved = 0;
    for (const auto& cmd : targets)
    {
        auto cands = AppIdentity::ResolveExecutableCandidates(cmd);
        assert(!cands.empty());
        if (cmd == "zen-browser" && fs::exists("/usr/bin/zen-browser"))
        {
            bool foundZenBin = false;
            for (const auto& c : cands) if (c == "zen-bin") foundZenBin = true;
            assert(foundZenBin);
            ++resolved;
        }
        if (cmd == "hikoplayer-mini" && fs::exists(fs::path(std::getenv("HOME") ? std::getenv("HOME") : "") / ".local/bin/hikoplayer-mini"))
        {
            bool foundHp = false;
            for (const auto& c : cands) if (c == "hikoplayer") foundHp = true;
            assert(foundHp);
            ++resolved;
        }
    }
    std::cout << "PASS AppIdentity real host candidate inspection (" << resolved << " wrapped host tools verified)\n";
}

void TestIconSurfaceCacheAndFormats(const fs::path& tmp)
{
    const fs::path iconDir = tmp / "icons/hicolor/scalable/apps";
    const fs::path pngWide = iconDir / "wide-test.png";
    const fs::path svgIcon = iconDir / "sym-test-symbolic.svg";
    const fs::path svgColor = iconDir / "color-test.svg";
    const fs::path xpmIcon = iconDir / "xpm-test.xpm";
    const fs::path badFile = iconDir / "corrupt-test.png";

    // Non-square 40x20 PNG to verify aspect-ratio preservation (top/bottom margins stay alpha=0).
    WriteSolidPng(pngWide, 40, 20, 0.0, 0.5, 1.0, 1.0);
    WriteFile(svgIcon,
              "<svg xmlns='http://www.w3.org/2000/svg' width='24' height='24' viewBox='0 0 24 24'>"
              "<rect x='4' y='4' width='16' height='16' fill='#000000'/></svg>");
    WriteFile(svgColor,
              "<svg xmlns='http://www.w3.org/2000/svg' width='24' height='24' viewBox='0 0 24 24'>"
              "<rect x='2' y='2' width='20' height='20' fill='#22aa44'/></svg>");
    WriteFile(xpmIcon,
              "/* XPM */\n"
              "static char * test_xpm[] = {\n"
              "\"4 2 2 1\",\n"
              "\". c None\",\n"
              "\"# c #ff00ff\",\n"
              "\"####\",\n"
              "\"#..#\"};\n");
    WriteFile(badFile, "not a valid png file");

    assert(IsSymbolicIconName("sym-test-symbolic"));
    assert(IsSymbolicIconName("/tmp/sym-test-symbolic.svg"));
    assert(!IsSymbolicIconName("color-test"));
    assert(!IsSymbolicIconName("/usr/share/icons/discord.png"));

    // Aspect ratio preserved for non-square PNG.
    auto sWide = DecodeIconFileToSurface(pngWide.string(), 32, false);
    assert(sWide);
    assert((PixelAt(sWide.get(), 16, 1) >> 24) == 0);   // transparent top margin
    assert((PixelAt(sWide.get(), 16, 16) >> 24) == 255); // opaque center

    // Symbolic icon tinted to requested RGB (0x336699) for light/dark themes.
    auto sSym = DecodeIconFileToSurface(svgIcon.string(), 32, true, 0x336699);
    assert(sSym);
    std::uint32_t symPx = PixelAt(sSym.get(), 16, 16);
    assert(((symPx >> 16) & 0xFF) == 0x33);
    assert(((symPx >> 8) & 0xFF) == 0x66);
    assert((symPx & 0xFF) == 0x99);

    // XPM decoded with alpha preservation.
    auto sXpm = DecodeIconFileToSurface(xpmIcon.string(), 32, false);
    assert(sXpm);
    assert((PixelAt(sXpm.get(), 16, 12) >> 24) > 200);

    // Corrupt file safely returns nullptr.
    assert(!DecodeIconFileToSurface(badFile.string(), 32, false));
    assert(!DecodeIconFileToSurface((tmp / "missing.svg").string(), 32, false));

    // Bounded LRU eviction (capacity = 3, load 6 items).
    IconSurfaceCache cache(3, "hicolor");
    assert(cache.Get(pngWide.string(), 24) != nullptr);
    assert(cache.Get(svgColor.string(), 24) != nullptr);
    assert(cache.Get(xpmIcon.string(), 24) != nullptr);
    assert(cache.Size() == 3);
    assert(cache.Get(svgIcon.string(), 24, 0xFF0000) != nullptr);
    assert(cache.Size() == 3);
    assert(cache.Get(badFile.string(), 24) == nullptr);
    assert(cache.Size() == 3);
    cache.Invalidate();
    assert(cache.Size() == 0);

    std::cout << "PASS IconSurfaceCache decoding, aspect ratio, symbolic tint, LRU, invalidation\n";
}

void TestNetWmIconPublishing()
{
    Display* dpy = XOpenDisplay(nullptr);
    if (!dpy)
    {
        std::cout << "SKIP _NET_WM_ICON test (no DISPLAY)\n";
        return;
    }
    int screen = DefaultScreen(dpy);
    Window win = XCreateSimpleWindow(dpy, RootWindow(dpy, screen), 0, 0, 64, 64, 0, 0, 0);
    bool ok = SetWindowIconFromName(dpy, win, "kohiko-settings", {16, 32});
    if (ok)
    {
        Atom prop = XInternAtom(dpy, "_NET_WM_ICON", False);
        Atom type = None;
        int format = 0;
        unsigned long nitems = 0, after = 0;
        unsigned char* data = nullptr;
        int rc = XGetWindowProperty(dpy, win, prop, 0, 8192, False, XA_CARDINAL,
                                    &type, &format, &nitems, &after, &data);
        assert(rc == Success && type == XA_CARDINAL && format == 32);
        // 16*16 + 2 + 32*32 + 2 = 1284 cardinals
        assert(nitems == 16 * 16 + 2 + 32 * 32 + 2);
        auto* arr = reinterpret_cast<unsigned long*>(data);
        assert(arr[0] == 16 && arr[1] == 16);
        bool nonZeroPixel = false;
        for (unsigned long i = 2; i < 2 + 16 * 16; ++i)
            if (arr[i] != 0) { nonZeroPixel = true; break; }
        assert(nonZeroPixel);
        XFree(data);
        std::cout << "PASS _NET_WM_ICON publishing (16x16 + 32x32 valid ARGB)\n";
    }
    else
    {
        std::cout << "SKIP _NET_WM_ICON check (kohiko-settings.svg not in cwd/system path)\n";
    }
    XDestroyWindow(dpy, win);
    XCloseDisplay(dpy);
}
} // namespace

int main()
{
    fs::path tmp = fs::temp_directory_path() / ("kohiko-app-id-test-" + std::to_string(::getpid()));
    fs::remove_all(tmp);
    fs::create_directories(tmp);
    try
    {
        TestCommandParsing();
        TestSyntheticMatchingAndWrapperSafety(tmp);
        TestRealHostAppsReadOnly();
        TestIconSurfaceCacheAndFormats(tmp);
        TestNetWmIconPublishing();
    }
    catch (...)
    {
        fs::remove_all(tmp);
        throw;
    }
    fs::remove_all(tmp);
    return 0;
}
