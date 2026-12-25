#include "BootSplashPreview.h"

#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <cairo/cairo-xlib.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <poll.h>
#include <string>

namespace Kohiko
{
namespace
{
constexpr double kPi = 3.14159265358979323846;
constexpr double kTau = 2.0 * kPi;

cairo_surface_t* LoadPngSafe(const std::filesystem::path& path)
{
    if (path.empty()) return nullptr;
    cairo_surface_t* s = cairo_image_surface_create_from_png(path.c_str());
    if (!s || cairo_surface_status(s) != CAIRO_STATUS_SUCCESS)
    {
        if (s) cairo_surface_destroy(s);
        return nullptr;
    }
    return s;
}

bool ParseHex(const std::string& hex, double& r, double& g, double& b)
{
    if (hex.size() != 7 || hex[0] != '#') return false;
    auto nib = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    int r1 = nib(hex[1]), r2 = nib(hex[2]), g1 = nib(hex[3]), g2 = nib(hex[4]), b1 = nib(hex[5]), b2 = nib(hex[6]);
    if (r1 < 0 || r2 < 0 || g1 < 0 || g2 < 0 || b1 < 0 || b2 < 0) return false;
    r = (r1 * 16 + r2) / 255.0;
    g = (g1 * 16 + g2) / 255.0;
    b = (b1 * 16 + b2) / 255.0;
    return true;
}

void DrawScaledSurface(cairo_t* cr, cairo_surface_t* surf, const Rect& bounds, const std::string& mode)
{
    if (!surf) return;
    double iw = cairo_image_surface_get_width(surf);
    double ih = cairo_image_surface_get_height(surf);
    if (iw <= 0 || ih <= 0) return;

    cairo_save(cr);
    cairo_rectangle(cr, bounds.x, bounds.y, bounds.width, bounds.height);
    cairo_clip(cr);

    double sx = bounds.width / iw;
    double sy = bounds.height / ih;
    double dx = bounds.x, dy = bounds.y;
    if (mode == "stretch")
    {
        // independent sx, sy
    }
    else if (mode == "center")
    {
        sx = sy = 1.0;
        dx = bounds.x + (bounds.width - iw) * 0.5;
        dy = bounds.y + (bounds.height - ih) * 0.5;
    }
    else if (mode == "contain")
    {
        double s = std::min(sx, sy);
        sx = sy = s;
        dx = bounds.x + (bounds.width - iw * s) * 0.5;
        dy = bounds.y + (bounds.height - ih * s) * 0.5;
    }
    else
    {
        double s = std::max(sx, sy);
        sx = sy = s;
        dx = bounds.x + (bounds.width - iw * s) * 0.5;
        dy = bounds.y + (bounds.height - ih * s) * 0.5;
    }
    cairo_translate(cr, dx, dy);
    cairo_scale(cr, sx, sy);
    cairo_set_source_surface(cr, surf, 0.0, 0.0);
    cairo_paint(cr);
    cairo_restore(cr);
}

} // namespace

BootSplashPreviewAssets::~BootSplashPreviewAssets()
{
    if (background) cairo_surface_destroy(background);
    if (wordmark) cairo_surface_destroy(wordmark);
    if (previewFallback) cairo_surface_destroy(previewFallback);
    for (auto* s : glows) if (s) cairo_surface_destroy(s);
    for (auto* s : tiles) if (s) cairo_surface_destroy(s);
    for (auto* s : frames) if (s) cairo_surface_destroy(s);
}

std::shared_ptr<BootSplashPreviewAssets> LoadBootSplashPreviewAssets(const BootSplashTheme& theme)
{
    auto assets = std::make_shared<BootSplashPreviewAssets>();
    assets->theme = theme;
    if (!theme.bgImage.empty())
        assets->background = LoadPngSafe(theme.rootDir / theme.bgImage);
    if (!theme.wordmarkImage.empty())
        assets->wordmark = LoadPngSafe(theme.rootDir / theme.wordmarkImage);
    if (!theme.previewImage.empty())
        assets->previewFallback = LoadPngSafe(theme.rootDir / theme.previewImage);
    for (const auto& g : theme.glows)
        assets->glows.push_back(LoadPngSafe(theme.rootDir / g.image));
    for (const auto& t : theme.tiles)
        assets->tiles.push_back(LoadPngSafe(theme.rootDir / t.image));
    for (const auto& f : theme.frames)
        assets->frames.push_back(LoadPngSafe(theme.rootDir / f));
    return assets;
}

void RenderBootSplashFrame(
    cairo_t* cr,
    const Rect& bounds,
    const BootSplashPreviewAssets& assets,
    double elapsedSeconds,
    bool staticOnly)
{
    if (!cr || bounds.width <= 0 || bounds.height <= 0) return;
    const auto& theme = assets.theme;

    cairo_save(cr);
    cairo_rectangle(cr, bounds.x, bounds.y, bounds.width, bounds.height);
    cairo_clip(cr);

    double bgR = 0.0627, bgG = 0.0627, bgB = 0.0980;
    ParseHex(theme.bgColor, bgR, bgG, bgB);
    cairo_set_source_rgb(cr, bgR, bgG, bgB);
    cairo_paint(cr);

    if (staticOnly && assets.previewFallback)
    {
        DrawScaledSurface(cr, assets.previewFallback, bounds, theme.bgScale);
        cairo_restore(cr);
        return;
    }

    if (assets.background)
        DrawScaledSurface(cr, assets.background, bounds, theme.bgScale);

    const double sx = bounds.width / 640.0;
    const double sy = bounds.height / 360.0;
    const double unit = std::min(sx, sy);
    const double cx = bounds.x + bounds.width * 0.5;
    const double cy = bounds.y + bounds.height * 0.5;

    // Ambient background glows (~15 FPS quantized phase when animating)
    if (theme.bgMode == "ambient" && !assets.glows.empty())
    {
        const double bgQuant = staticOnly ? 0.0 :
            std::floor(elapsedSeconds * theme.bgFps) / std::max(1, theme.bgFps);
        const double gt = (bgQuant / (theme.bgPeriodMs * 0.001)) * kTau;
        for (std::size_t i = 0; i < theme.glows.size() && i < assets.glows.size(); ++i)
        {
            cairo_surface_t* gs = assets.glows[i];
            if (!gs) continue;
            const auto& g = theme.glows[i];
            double gw = cairo_image_surface_get_width(gs);
            double gh = cairo_image_surface_get_height(gs);
            if (gw <= 0 || gh <= 0) continue;
            double drawW = g.width * sx;
            double drawH = g.height * sy;
            double gx = cx + g.orbitX * sx * std::cos(gt + g.phase) - drawW * 0.5;
            double gy = cy + g.orbitY * sy * std::sin(gt + g.phase) - drawH * 0.5;
            cairo_save(cr);
            cairo_translate(cr, gx, gy);
            cairo_scale(cr, drawW / gw, drawH / gh);
            cairo_set_source_surface(cr, gs, 0.0, 0.0);
            cairo_paint(cr);
            cairo_restore(cr);
        }
    }

    // Stationary wordmark
    if (assets.wordmark)
    {
        double iw = cairo_image_surface_get_width(assets.wordmark);
        double ih = cairo_image_surface_get_height(assets.wordmark);
        if (iw > 0 && ih > 0)
        {
            double s = theme.wordmarkScale * unit;
            double dw = iw * s;
            double dh = ih * s;
            cairo_save(cr);
            cairo_translate(cr, cx + theme.wordmarkOffsetX * unit - dw * 0.5,
                            cy + theme.wordmarkOffsetY * unit - dh * 0.5);
            cairo_scale(cr, s, s);
            cairo_set_source_surface(cr, assets.wordmark, 0.0, 0.0);
            cairo_paint(cr);
            cairo_restore(cr);
        }
    }

    // Loading animation (~30 FPS quantized phase)
    const double animQuant = staticOnly ? 0.0 :
        std::floor(elapsedSeconds * theme.animFps) / std::max(1, theme.animFps);
    const double pt = (animQuant / (theme.animPeriodMs * 0.001)) * kTau;

    if (theme.animMode == "bsp_tiles" && !assets.tiles.empty())
    {
        for (std::size_t i = 0; i < theme.tiles.size() && i < assets.tiles.size(); ++i)
        {
            cairo_surface_t* ts = assets.tiles[i];
            if (!ts) continue;
            const auto& t = theme.tiles[i];
            double iw = cairo_image_surface_get_width(ts);
            double ih = cairo_image_surface_get_height(ts);
            if (iw <= 0 || ih <= 0) continue;
            double wave = 0.5 + 0.5 * std::cos(pt - double(i) * theme.phaseStep);
            double op = theme.minOpacity + (theme.maxOpacity - theme.minOpacity) * std::pow(wave, theme.power);
            cairo_save(cr);
            cairo_translate(cr, cx + t.x * unit, cy + t.y * unit);
            cairo_scale(cr, (t.width * unit) / iw, (t.height * unit) / ih);
            cairo_set_source_surface(cr, ts, 0.0, 0.0);
            cairo_paint_with_alpha(cr, std::clamp(op, 0.0, 1.0));
            cairo_restore(cr);
        }
    }
    else if (theme.animMode == "frames" && !assets.frames.empty())
    {
        double frac = std::fmod(animQuant / (theme.animPeriodMs * 0.001), 1.0);
        if (frac < 0.0) frac += 1.0;
        std::size_t idx = std::min(assets.frames.size() - 1,
                                   static_cast<std::size_t>(frac * assets.frames.size()));
        cairo_surface_t* fs = assets.frames[idx];
        if (fs)
        {
            double iw = cairo_image_surface_get_width(fs);
            double ih = cairo_image_surface_get_height(fs);
            if (iw > 0 && ih > 0)
            {
                double dw = theme.framesWidth * unit;
                double dh = theme.framesHeight * unit;
                cairo_save(cr);
                cairo_translate(cr, cx + theme.framesOffsetX * unit - dw * 0.5,
                                cy + theme.framesOffsetY * unit - dh * 0.5);
                cairo_scale(cr, dw / iw, dh / ih);
                cairo_set_source_surface(cr, fs, 0.0, 0.0);
                cairo_paint(cr);
                cairo_restore(cr);
            }
        }
    }

    cairo_restore(cr);
}

void ShowBootSplashPreview(Display* display, ::Window parent, const BootSplashTheme& theme)
{
    if (!display) return;
    auto assets = LoadBootSplashPreviewAssets(theme);
    int screen = DefaultScreen(display);
    ::Window root = RootWindow(display, screen);
    int width = 960;
    int height = 540;
    int sw = DisplayWidth(display, screen);
    int sh = DisplayHeight(display, screen);
    if (width > sw - 40) width = std::max(320, sw - 40);
    if (height > sh - 60) height = std::max(180, sh - 60);

    XSetWindowAttributes attrs{};
    attrs.background_pixel = 0x101019;
    attrs.event_mask = ExposureMask | KeyPressMask | ButtonPressMask | StructureNotifyMask;
    ::Window win = XCreateWindow(
        display, root,
        (sw - width) / 2, (sh - height) / 2,
        static_cast<unsigned int>(width), static_cast<unsigned int>(height),
        0, DefaultDepth(display, screen), InputOutput, DefaultVisual(display, screen),
        CWBackPixel | CWEventMask, &attrs);
    if (!win) return;

    std::string title = "Boot Splash Preview — " + theme.name;
    XStoreName(display, win, title.c_str());
    XSetTransientForHint(display, win, parent);
    Atom wmDelete = XInternAtom(display, "WM_DELETE_WINDOW", False);
    XSetWMProtocols(display, win, &wmDelete, 1);

    Pixmap back = XCreatePixmap(display, win, width, height, DefaultDepth(display, screen));
    cairo_surface_t* xsurf = cairo_xlib_surface_create(display, back, DefaultVisual(display, screen), width, height);
    cairo_t* cr = cairo_create(xsurf);
    GC gc = XCreateGC(display, win, 0, nullptr);

    XMapRaised(display, win);
    XFlush(display);

    const bool animated = (theme.bgMode == "ambient" && !assets->glows.empty()) ||
                          (theme.animMode != "none" && (!assets->tiles.empty() || !assets->frames.empty()));
    const int targetFps = animated ? std::clamp(std::max(theme.bgFps, theme.animFps), 1, 30) : 0;
    const int frameMs = targetFps > 0 ? std::max(16, 1000 / targetFps) : 250;

    auto start = std::chrono::steady_clock::now();
    bool running = true;
    int xfd = ConnectionNumber(display);
    auto renderNow = [&](double elapsed) {
        RenderBootSplashFrame(cr, {0, 0, width, height}, *assets, elapsed, false);
        cairo_surface_flush(xsurf);
        XCopyArea(display, back, win, gc, 0, 0, width, height, 0, 0);
        XFlush(display);
    };

    renderNow(0.0);

    // Optional deterministic frame capture hook used exclusively by automated preview tests.
    if (const char* shotDir = std::getenv("KOHIKO_BOOTSPLASH_PREVIEW_SHOT_DIR"); shotDir && *shotDir)
    {
        std::filesystem::path dir(shotDir);
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        cairo_surface_t* f1 = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, width, height);
        cairo_t* c1 = cairo_create(f1);
        RenderBootSplashFrame(c1, {0, 0, width, height}, *assets, 0.0, false);
        cairo_surface_write_to_png(f1, (dir / "bootsplash-preview-frame1.png").c_str());
        cairo_destroy(c1);
        cairo_surface_destroy(f1);

        cairo_surface_t* f2 = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, width, height);
        cairo_t* c2 = cairo_create(f2);
        RenderBootSplashFrame(c2, {0, 0, width, height}, *assets, 1.4, false);
        cairo_surface_write_to_png(f2, (dir / "bootsplash-preview-frame2.png").c_str());
        cairo_destroy(c2);
        cairo_surface_destroy(f2);
    }

    while (running)
    {
        while (XPending(display) > 0)
        {
            XEvent ev{};
            XNextEvent(display, &ev);
            if (ev.type == ClientMessage && static_cast<Atom>(ev.xclient.data.l[0]) == wmDelete)
                running = false;
            else if (ev.type == KeyPress)
            {
                KeySym ks = XLookupKeysym(&ev.xkey, 0);
                if (ks == XK_Escape || ks == XK_Return || ks == XK_q)
                    running = false;
            }
            else if (ev.type == ButtonPress)
                running = false;
            else if (ev.type == Expose && ev.xexpose.count == 0)
            {
                double elapsed = std::chrono::duration<double>(
                    std::chrono::steady_clock::now() - start).count();
                renderNow(elapsed);
            }
            else if (ev.type == ConfigureNotify &&
                     (ev.xconfigure.width != width || ev.xconfigure.height != height) &&
                     ev.xconfigure.width > 0 && ev.xconfigure.height > 0)
            {
                width = ev.xconfigure.width;
                height = ev.xconfigure.height;
                cairo_destroy(cr);
                cairo_surface_destroy(xsurf);
                XFreePixmap(display, back);
                back = XCreatePixmap(display, win, width, height, DefaultDepth(display, screen));
                xsurf = cairo_xlib_surface_create(display, back, DefaultVisual(display, screen), width, height);
                cr = cairo_create(xsurf);
                double elapsed = std::chrono::duration<double>(
                    std::chrono::steady_clock::now() - start).count();
                renderNow(elapsed);
            }
        }
        if (!running) break;

        struct pollfd pfd{xfd, POLLIN, 0};
        ::poll(&pfd, 1, frameMs);
        if (animated && running)
        {
            double elapsed = std::chrono::duration<double>(
                std::chrono::steady_clock::now() - start).count();
            renderNow(elapsed);
        }
    }

    XFreeGC(display, gc);
    cairo_destroy(cr);
    cairo_surface_destroy(xsurf);
    XFreePixmap(display, back);
    XDestroyWindow(display, win);
    XFlush(display);
}

} // namespace Kohiko
