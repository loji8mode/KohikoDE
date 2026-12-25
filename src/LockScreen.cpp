#include <X11/Xutil.h>
#include "UiTheme.h"
#include "LockScreen.h"
#include "LockLayout.h"
#include "UiDrawing.h"

#include "Authenticator.h"
#include "Config.h"
#include "Monitor.h"
#include "MonitorManager.h"
#include "Utils.h"
#include "WallpaperManager.h"
#include "XConnection.h"

#include <Imlib2.h>
#include <X11/keysym.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <pwd.h>
#include <string_view>
#include <unistd.h>

namespace Kohiko
{

namespace
{

// strftime() against the current local time - used for both
// lockscreen.clock_format and lockscreen.date_format, which really
// are just two independent strftime patterns rather than needing
// separate clock/calendar logic of their own. Returns "" if the
// formatted result wouldn't fit the buffer (an unreasonably long
// pattern) rather than a truncated, possibly-misleading string.
std::string FormatNow(
    const std::string& pattern)
{
    if (pattern.empty())
        return "";

    std::time_t now = std::time(nullptr);
    std::tm local{};
    localtime_r(&now, &local);

    char buffer[128];
    std::size_t written = std::strftime(buffer, sizeof(buffer), pattern.c_str(), &local);

    return written > 0 ? std::string(buffer, written) : "";
}


std::string TimeFont(const std::string& base, int size, int weight)
{
    auto* pattern = FcNameParse(reinterpret_cast<const FcChar8*>(base.c_str()));
    if (!pattern) return base;
    FcPatternDel(pattern, FC_SIZE);
    FcPatternDel(pattern, FC_PIXEL_SIZE);
    FcPatternDel(pattern, FC_WEIGHT);
    FcPatternAddDouble(pattern, FC_PIXEL_SIZE, size);
    FcPatternAddInteger(pattern, FC_WEIGHT, weight);
    auto* name = FcNameUnparse(pattern);
    std::string result = name ? reinterpret_cast<const char*>(name) : base;
    if (name) FcStrFree(name);
    FcPatternDestroy(pattern);
    return result;
}

}

LockScreen::LockScreen(
    XConnection& connection)
    :
    m_connection(connection)
{
}

LockScreen::~LockScreen()
{
    Display* display = m_connection.GetDisplay();

    if (!display)
        return;

    if (m_xic)
        XDestroyIC(m_xic);

    if (m_xim)
        XCloseIM(m_xim);

    if (m_xftDraw)
        XftDrawDestroy(m_xftDraw);

    m_font.Unload();
    m_clockFont.Unload();
    m_dateFont.Unload();
    m_smallClockFont.Unload();
    m_smallDateFont.Unload();

    for (Pixmap pixmap : m_backgroundPixmaps)
        if (pixmap)
            XFreePixmap(display, pixmap);

    if (m_logoPixmap)
        XFreePixmap(display, m_logoPixmap);

    if (m_logoMask)
        XFreePixmap(display, m_logoMask);

    if (m_gc)
        XFreeGC(display, m_gc);

    if (m_window)
        XDestroyWindow(display, m_window);
}

void LockScreen::SetLockStateChangedCallback(
    LockStateChangedCallback callback)
{
    m_lockStateChanged = std::move(callback);
}

void LockScreen::Configure(
    const Config& config)
{
    m_backgroundPixel = std::strtoul(config.GetString("lockscreen.background_color", "0x1e1e2e").c_str(), nullptr, 0);
    m_foregroundPixel = std::strtoul(config.GetString("lockscreen.foreground", "0xcdd6f4").c_str(), nullptr, 0);
    m_fieldPixel       = std::strtoul(config.GetString("lockscreen.field_color", "0x313244").c_str(), nullptr, 0);
    m_errorPixel       = std::strtoul(config.GetString("lockscreen.error_color", "0xf38ba8").c_str(), nullptr, 0);

    m_accentPixel = UiTheme::From(config).accent;
    m_backgroundImagePath = config.GetString("lockscreen.background_image", "");
    m_backgroundMode = ImageRenderer::ParseMode(
        config.GetString("lockscreen.background_mode", "fill"), ImageScaleMode::Fill);
    m_useDesktopWallpaper = config.GetBool("lockscreen.use_desktop_wallpaper", false);
    m_logoPath            = config.GetString("lockscreen.logo", "");

    m_showClock    = config.GetBool("lockscreen.show_clock", true);
    m_showDate     = config.GetBool("lockscreen.show_date", true);
    m_showHostname = config.GetBool("lockscreen.show_hostname", false);
    m_showUsername = config.GetBool("lockscreen.show_username", true);
    m_clockFormat  = config.GetString("lockscreen.clock_format", "%H:%M");
    m_dateFormat   = config.GetString("lockscreen.date_format", "%A, %B %d");

    // Resolved once here rather than per-Redraw() - the local
    // hostname doesn't change while Kohiko is running.
    char hostnameBuffer[256];

    if (gethostname(hostnameBuffer, sizeof(hostnameBuffer)) == 0)
    {
        hostnameBuffer[sizeof(hostnameBuffer) - 1] = '\0';
        m_hostname = hostnameBuffer;
    }
    else
    {
        m_hostname.clear();
    }

    std::string fontPattern = config.GetString(
        "lockscreen.font",
        NativeFont(config));

    Display* display = m_connection.GetDisplay();
    int screen = m_connection.Screen();

    if (m_window == 0)
    {
        int width  = DisplayWidth(display, screen);
        int height = DisplayHeight(display, screen);

        XSetWindowAttributes attrs{};
        attrs.override_redirect = True; // this is *our* window - never redirect it back to ourselves as a MapRequest
        attrs.background_pixel = m_backgroundPixel;
        attrs.event_mask = ExposureMask | KeyPressMask | ButtonPressMask | VisibilityChangeMask;

        m_window = XCreateWindow(
            display,
            m_connection.Root(),
            0, 0,
            static_cast<unsigned int>(width),
            static_cast<unsigned int>(height),
            0,
            DefaultDepth(display, screen),
            InputOutput,
            DefaultVisual(display, screen),
            CWOverrideRedirect | CWBackPixel | CWEventMask,
            &attrs
        );

        m_gc = XCreateGC(display, m_window, 0, nullptr);

        m_xftDraw = XftDrawCreate(
            display,
            m_window,
            DefaultVisual(display, screen),
            DefaultColormap(display, screen));

        // Same reasoning as Notepad's own XIM/XIC setup: without this,
        // a password containing anything outside plain ASCII wouldn't
        // compose correctly (dead keys, IME sequences, ...).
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
        XSetWindowBackground(display, m_window, m_backgroundPixel);
    }

    if (fontPattern.empty()) fontPattern = NativeFont(config);
    m_font.Load(display, screen, fontPattern);
    const int clockSize = std::clamp(config.GetInt("lockscreen.clock_size", 52), 24, 96);
    const int dateSize = std::clamp(config.GetInt("lockscreen.date_size", 17), 10, 36);
    m_clockFont.Load(display, screen, TimeFont(fontPattern, clockSize, FC_WEIGHT_BOLD));
    m_dateFont.Load(display, screen, TimeFont(fontPattern, dateSize, FC_WEIGHT_MEDIUM));
    m_smallClockFont.Load(display, screen, TimeFont(fontPattern, clockSize * 3 / 4, FC_WEIGHT_BOLD));
    m_smallDateFont.Load(display, screen, TimeFont(fontPattern, dateSize * 4 / 5, FC_WEIGHT_MEDIUM));

    if (m_logoPixmap)
    {
        XFreePixmap(display, m_logoPixmap);
        m_logoPixmap = 0;
    }

    if (m_logoMask)
    {
        XFreePixmap(display, m_logoMask);
        m_logoMask = 0;
    }

    if (!m_logoPath.empty())
    {
        imlib_context_set_display(display);
        imlib_context_set_visual(DefaultVisual(display, screen));
        imlib_context_set_colormap(DefaultColormap(display, screen));
        imlib_context_set_drawable(m_window);

        Imlib_Image image = imlib_load_image(m_logoPath.c_str());

        if (image)
        {
            imlib_context_set_image(image);

            imlib_render_pixmaps_for_whole_image_at_size(
                &m_logoPixmap, &m_logoMask,
                m_logoSize, m_logoSize);

            imlib_free_image();
        }
    }
}

void LockScreen::RenderBackgroundPixmaps(
    const MonitorManager& monitors,
    const WallpaperManager& wallpapers)
{
    Display* display = m_connection.GetDisplay();

    m_monitorGeometries.clear();

    for (Pixmap pixmap : m_backgroundPixmaps)
        if (pixmap)
            XFreePixmap(display, pixmap);

    m_backgroundPixmaps.clear();
    m_clockSamples.assign(monitors.All().size(), {});

    for (const auto& monitor : monitors.All())
    {
        const Rect& geometry = monitor->Geometry();
        m_monitorGeometries.push_back(geometry);

        std::string path = m_backgroundImagePath;
        ImageScaleMode mode = m_backgroundMode;

        if (path.empty() && m_useDesktopWallpaper)
        {
            WallpaperManager::Resolved resolved = wallpapers.ResolveFor(*monitor);
            path = resolved.path;
            mode = resolved.mode;
        }

        // A 0 pixmap here is a normal, valid outcome, not a failure -
        // Redraw() already falls back to lockscreen.background_color
        // for it (see its own check), same as when ImageRenderer
        // itself couldn't load `path` at all.
        m_backgroundPixmaps.push_back(
            path.empty()
                ? 0
                : ImageRenderer::Render(
                    m_connection, m_window, path,
                    geometry.width, geometry.height, mode, m_backgroundPixel));
    }
}

LockScreen::LockResult LockScreen::Lock(
    const MonitorManager& monitors,
    const WallpaperManager& wallpapers)
{
    if (m_locked)
        return LockResult::Locked;

#ifdef KOHIKO_TEST_LOCK_FIXTURE_BUILD
    if (const char* fail = std::getenv("KOHIKO_TEST_LOCK_FAIL"); fail && std::string_view(fail) == "1")
        return LockResult::Failed;
#endif

    if (m_window == 0)
        return LockResult::Failed;

    Display* display = m_connection.GetDisplay();
    if (!display)
        return LockResult::Failed;

    // Raise and map the opaque cover FIRST so neither the desktop nor any
    // previously painted root contents can flash during PAM probing or
    // synchronous background decoding.
    ResizeCover();
    m_connection.SetLockCover(m_window);
    m_connection.MapWindow(m_window);
    XClearWindow(display, m_window);
    XFlush(display);

    // Acquire active keyboard and pointer grabs immediately. A startup lock
    // fails closed if either grab cannot be established.
    bool kbdGrabbed = false;
    for (int attempt = 0; attempt < 50; ++attempt)
    {
        if (XGrabKeyboard(display, m_window, False, GrabModeAsync, GrabModeAsync, CurrentTime) == GrabSuccess)
        {
            kbdGrabbed = true;
            break;
        }
        usleep(20000);
    }

    bool ptrGrabbed = false;
    for (int attempt = 0; attempt < 50; ++attempt)
    {
        if (XGrabPointer(
                display, m_window, False,
                ButtonPressMask | ButtonReleaseMask,
                GrabModeAsync, GrabModeAsync,
                m_window, None, CurrentTime) == GrabSuccess)
        {
            ptrGrabbed = true;
            break;
        }
        usleep(20000);
    }

    if (!kbdGrabbed || !ptrGrabbed)
    {
        if (kbdGrabbed) XUngrabKeyboard(display, CurrentTime);
        if (ptrGrabbed) XUngrabPointer(display, CurrentTime);
        m_connection.UnmapWindow(m_window);
        m_connection.SetLockCover(None);
        XFlush(display);
        return LockResult::Failed;
    }

    m_connection.SetInputFocus(m_window);
    XFlush(display);

    struct passwd* pw = getpwuid(getuid());
    m_username = pw ? pw->pw_name : std::string();

    // Check passwordless accounts while the opaque cover and grabs are held;
    // Authenticator skips PAM_FAIL_DELAY for empty probes so this is fast.
    if (Authenticator::Authenticate(m_username, ""))
    {
        XUngrabKeyboard(display, CurrentTime);
        XUngrabPointer(display, CurrentTime);
        m_connection.UnmapWindow(m_window);
        m_connection.SetLockCover(None);
        XFlush(display);
        return LockResult::Passwordless;
    }

    RenderBackgroundPixmaps(monitors, wallpapers);

    Utils::SecureErase(m_typed);
    m_showError = false;
    m_locked = true;

    Redraw();

    if (m_lockStateChanged)
        m_lockStateChanged(true);

    return LockResult::Locked;
}

void LockScreen::EnsureTop()
{
    if (!m_locked || m_window == 0)
        return;
    m_connection.Raise(m_window);
    XFlush(m_connection.GetDisplay());
}

void LockScreen::Unlock()
{
    if (!m_locked)
        return;

    Display* display = m_connection.GetDisplay();

    XUngrabKeyboard(display, CurrentTime);
    XUngrabPointer(display, CurrentTime);

    m_connection.UnmapWindow(m_window);
    m_connection.SetLockCover(None);

    // Wiped, not just cleared - see Utils::SecureErase's own comment
    // for exactly what that does and doesn't guarantee. This is the
    // "password memory is wiped immediately after authentication"
    // requirement; the failed-attempt and Escape paths in
    // HandleKeyPress() below do the same.
    Utils::SecureErase(m_typed);
    m_showError = false;
    m_locked = false;

    if (m_lockStateChanged)
        m_lockStateChanged(false);
}

bool LockScreen::IsLocked() const
{
    return m_locked;
}

::Window LockScreen::WindowId() const
{
    return m_window;
}

void LockScreen::HandleExpose()
{
    Redraw();
}

void LockScreen::Reposition(
    const MonitorManager& monitors,
    const WallpaperManager& wallpapers)
{
    if (!m_locked || m_window == 0)
        return;

    ResizeCover();
    RenderBackgroundPixmaps(monitors, wallpapers);
    Redraw();
}

void LockScreen::ResizeCover()
{
    if (!m_window)
        return;
    XWindowAttributes root{};
    if (m_connection.GetWindowAttributes(m_connection.Root(), root))
        m_connection.MoveResizeWindow(m_window, {0, 0, root.width, root.height});
}

void LockScreen::HandleKeyPress(
    const XKeyEvent& event)
{
    if (!m_locked)
        return;

    char buffer[32];
    KeySym keysym = NoSymbol;
    XKeyEvent mutableEvent = event; // Xutf8LookupString wants a non-const pointer
    Status status;
    int len;

    if (m_xic)
        len = Xutf8LookupString(m_xic, &mutableEvent, buffer, sizeof(buffer) - 1, &keysym, &status);
    else
        len = XLookupString(&mutableEvent, buffer, sizeof(buffer) - 1, &keysym, nullptr);

    if (len < 0 || len >= int(sizeof(buffer))) len = 0;

    switch (keysym)
    {
        case XK_Escape:
            Utils::SecureErase(m_typed);
            m_showError = false;
            break;

        case XK_BackSpace:

            if (!m_typed.empty())
            {
                std::size_t prev = Utils::Utf8PrevBoundary(m_typed, m_typed.size());
                m_typed.erase(prev);
            }

            break;

        case XK_Return:
        case XK_KP_Enter:

            if (Authenticator::Authenticate(m_username, m_typed))
            {
                Unlock();
                return;
            }

            Utils::SecureErase(m_typed);
            m_showError = true;
            m_errorUntil = std::chrono::steady_clock::now() + std::chrono::milliseconds(1800);
            break;

        default:

            buffer[len] = '\0';

            // Filters out control characters (Tab, arrow keys mapping
            // to escape sequences under plain XLookupString without an
            // XIC, ...) - a real typed character never starts below
            // 0x20 in UTF-8.
            if (len > 0 && static_cast<unsigned char>(buffer[0]) >= 0x20)
                m_typed.append(buffer, static_cast<std::size_t>(len));

            break;
    }

    Redraw();
}

void LockScreen::Tick()
{
    bool needsRedraw = false;

    if (m_showError && std::chrono::steady_clock::now() >= m_errorUntil)
    {
        m_showError = false;
        needsRedraw = true;
    }

    // Same reasoning as Bar::Redraw() being called every Tick() to
    // keep its own clock current - Tick() runs roughly once a second
    // while idle (see EventLoop's select() timeout), which is exactly
    // the resolution lockscreen.clock_format needs.
    if (m_locked && (m_showClock || m_showDate))
        needsRedraw = true;

    if (needsRedraw)
        Redraw();
}

ClockContrast LockScreen::ContrastFor(std::size_t monitor, bool date, const Rect& region)
{
    const auto solid = ClockContrast::Luminance((m_backgroundPixel >> 16 & 255) / 255.0,
                          (m_backgroundPixel >> 8 & 255) / 255.0, (m_backgroundPixel & 255) / 255.0);
    const auto fallback = ClockContrast::Choose(std::span(&solid, 1));
    if (monitor >= m_clockSamples.size() || monitor >= m_backgroundPixmaps.size() ||
        !m_backgroundPixmaps[monitor] || region.width < 1 || region.height < 1) return fallback;
    auto& cached = m_clockSamples[monitor][date ? 1 : 0];
    if (cached.region == region) return cached.contrast;
    cached = {region, fallback};
    auto* image = XGetImage(m_connection.GetDisplay(), m_backgroundPixmaps[monitor], region.x, region.y,
                            region.width, region.height, AllPlanes, ZPixmap);
    if (!image) return fallback;
    auto component = [](unsigned long pixel, unsigned long mask) {
        return mask ? double(pixel & mask) / mask : 0.0;
    };
    const auto* visual = DefaultVisual(m_connection.GetDisplay(), m_connection.Screen());
    std::vector<double> values;
    int step = std::max(1, region.width / 80);
    for (int y = 0; y < region.height; y += 2)
        for (int x = 0; x < region.width; x += step)
        {
            const auto rgb = XGetPixel(image, x, y);
            values.push_back(ClockContrast::Luminance(component(rgb, visual->red_mask),
                component(rgb, visual->green_mask), component(rgb, visual->blue_mask)));
        }
    XDestroyImage(image);
    cached.contrast = ClockContrast::Choose(values);
    return cached.contrast;
}

void LockScreen::Redraw()
{
    if (!m_locked || m_window == 0 || !m_xftDraw)
        return;

    Display* display = m_connection.GetDisplay();
    Visual* visual = DefaultVisual(display, m_connection.Screen());
    Colormap colormap = DefaultColormap(display, m_connection.Screen());

    UiPaintFrame paint(display, m_window, visual, DisplayWidth(display, m_connection.Screen()),
                       DisplayHeight(display, m_connection.Screen()));
    const std::string clock = m_showClock ? FormatNow(m_clockFormat) : "";
    const std::string date = m_showDate ? FormatNow(m_dateFormat) : "";
    TextColor foreground(display, visual, colormap, m_foregroundPixel);
    TextColor error(display, visual, colormap, m_errorPixel);

    for (std::size_t i = 0; i < m_monitorGeometries.size(); ++i)
    {
        const Rect& geo = m_monitorGeometries[i];

        if (i < m_backgroundPixmaps.size() && m_backgroundPixmaps[i] != 0)
        {
            XCopyArea(
                display, m_backgroundPixmaps[i], m_window, m_gc,
                0, 0,
                static_cast<unsigned int>(geo.width), static_cast<unsigned int>(geo.height),
                geo.x, geo.y);
        }
        else
        {
            XSetForeground(display, m_gc, m_backgroundPixel);
            XFillRectangle(
                display, m_window, m_gc,
                geo.x, geo.y,
                static_cast<unsigned int>(geo.width), static_cast<unsigned int>(geo.height));
        }

        const bool compact = geo.width < 600 || geo.height < 440;
        const Font& preferredClock = compact ? m_smallClockFont : m_clockFont;
        const Font& preferredDate = compact ? m_smallDateFont : m_dateFont;
        const Font& clockFont = preferredClock.IsLoaded() ? preferredClock : m_font;
        const Font& dateFont = preferredDate.IsLoaded() ? preferredDate : m_font;
        const int centerX = geo.CenterX();
        const auto layout = LockLayout::Centered(geo, m_logoPixmap ? m_logoSize : 0,
            clock.empty() ? 0 : clockFont.Height(), date.empty() ? 0 : dateFont.Height(), m_font.Height());

        XRectangle clip{short(geo.x), short(geo.y), static_cast<unsigned short>(geo.width),
                        static_cast<unsigned short>(geo.height)};
        XftDrawSetClipRectangles(m_xftDraw, 0, 0, &clip, 1);
        auto drawTime = [&](const std::string& text, const Font& font, const Rect& bounds, bool isDate)
        {
            const int width = font.TextWidth(text);
            if (width <= 0) return;
            // Keep the sample stable across small changes in digit widths.
            const int sampleWidth = std::min({geo.width, 768, ((width + 31) / 32) * 32});
            const int top = std::clamp(bounds.y - geo.y, 0, geo.height);
            const int bottom = std::clamp(top + font.Height(), top, geo.height);
            const auto colors = ContrastFor(i, isDate,
                {(geo.width - sampleWidth) / 2, top, sampleWidth, bottom - top});
            const int x = centerX - width / 2;
            const int y = bounds.y + font.Ascent();
            if (colors.shadow)
            {
                TextColor shadow(display, visual, colormap, colors.ink ^ 0xffffffu);
                font.DrawString(m_xftDraw, x + 1, y + 1, text, shadow.Get());
            }
            TextColor ink(display, visual, colormap, colors.ink);
            font.DrawString(m_xftDraw, x, y, text, ink.Get());
        };
        if (!clock.empty()) drawTime(clock, clockFont, layout.clock, false);
        if (!date.empty()) drawTime(date, dateFont, layout.date, true);

        if (m_logoPixmap)
        {
            const int logoX = layout.logo.x, logoY = layout.logo.y;

            if (m_logoMask)
            {
                XSetClipMask(display, m_gc, m_logoMask);
                XSetClipOrigin(display, m_gc, logoX, logoY);
            }

            XCopyArea(
                display, m_logoPixmap, m_window, m_gc,
                0, 0,
                static_cast<unsigned int>(m_logoSize), static_cast<unsigned int>(m_logoSize),
                logoX, logoY);

            if (m_logoMask)
                XSetClipMask(display, m_gc, None);
        }

        const Rect& field = layout.field;
        UiRound(display, m_window, m_gc, field, m_showError ? m_errorPixel : m_accentPixel, 13);
        UiRound(display, m_window, m_gc, field.Shrunk(2), m_fieldPixel, 11);

        const auto characters =
            std::count_if(m_typed.begin(), m_typed.end(), [](unsigned char c) { return (c & 0xc0) != 0x80; });
        const std::string dots(std::min<size_t>(characters, 24), '*');
        const std::string label = dots.empty() ? "Password" : dots;
        const Rect ink = m_font.InkBounds(label);
        const int fieldX = field.CenterX() - ink.CenterX();
        const int fieldBaseline = field.CenterY() - ink.CenterY();
        XRectangle fieldClip{short(field.x + 12), short(field.y + 2), static_cast<unsigned short>(std::max(0, field.width - 24)),
                             static_cast<unsigned short>(std::max(0, field.height - 4))};
        XftDrawSetClipRectangles(m_xftDraw, 0, 0, &fieldClip, 1);
        if (dots.empty())
        {
            TextColor muted(display, visual, colormap, UiTheme::Mix(m_foregroundPixel, m_fieldPixel, 27));
            m_font.DrawString(m_xftDraw, fieldX, fieldBaseline, label, muted.Get());
        }
        else m_font.DrawString(m_xftDraw, fieldX, fieldBaseline, label, foreground.Get());
        XftDrawSetClipRectangles(m_xftDraw, 0, 0, &clip, 1);

        std::string caption;

        if (m_showError)
        {
            caption = "Wrong password";
        }
        else
        {
            // Username and hostname are independent toggles - either,
            // both ("user@host"), or neither ("Locked", the same
            // fallback as before either existed) all fall out of this
            // one bit of string-building rather than needing four
            // separate cases spelled out.
            std::string identity;

            if (m_showUsername && !m_username.empty())
                identity = m_username;

            if (m_showHostname && !m_hostname.empty())
                identity = identity.empty() ? m_hostname : identity + "@" + m_hostname;

            caption = identity.empty() ? "Locked" : identity;
        }

        int captionWidth = m_font.TextWidth(caption);

        m_font.DrawString(
            m_xftDraw,
            centerX - captionWidth / 2,
            layout.caption.y + m_font.Ascent(),
            caption,
            m_showError ? error.Get() : foreground.Get());
        XftDrawSetClip(m_xftDraw, nullptr);
    }

    XFlush(display);
}

}
