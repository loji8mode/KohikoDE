#pragma once

#include "BootSplashTheme.h"
#include "Types.h"

#include <X11/Xlib.h>
#include <cairo/cairo.h>
#include <memory>
#include <string>

namespace Kohiko
{

struct BootSplashPreviewAssets
{
    BootSplashTheme theme;
    cairo_surface_t* background = nullptr;
    cairo_surface_t* wordmark = nullptr;
    cairo_surface_t* previewFallback = nullptr;
    std::vector<cairo_surface_t*> glows;
    std::vector<cairo_surface_t*> tiles;
    std::vector<cairo_surface_t*> frames;

    ~BootSplashPreviewAssets();
    BootSplashPreviewAssets() = default;
    BootSplashPreviewAssets(const BootSplashPreviewAssets&) = delete;
    BootSplashPreviewAssets& operator=(const BootSplashPreviewAssets&) = delete;
};

std::shared_ptr<BootSplashPreviewAssets> LoadBootSplashPreviewAssets(const BootSplashTheme& theme);

// Pure Cairo frame renderer shared by the inline Settings thumbnail and the
// standalone unprivileged animated preview popup. Never runs scripts.
void RenderBootSplashFrame(
    cairo_t* cr,
    const Rect& bounds,
    const BootSplashPreviewAssets& assets,
    double elapsedSeconds,
    bool staticOnly = false);

// Opens an unprivileged animated X11 preview window (Escape or click closes).
// When KOHIKO_BOOTSPLASH_PREVIEW_SHOT_DIR is set (tests only), writes two
// verification PNG frames before returning.
void ShowBootSplashPreview(
    Display* display,
    ::Window parent,
    const BootSplashTheme& theme);

} // namespace Kohiko
