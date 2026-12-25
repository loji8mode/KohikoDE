#!/usr/bin/env python3
"""Generate KohikoDE's built-in Plymouth/Cairo boot splash theme assets and
the minimal static custom theme template directly from the approved visual spec
(kohikode-boot-splash-prototype.html).

Requires python-cairo and PyGObject Pango/PangoCairo (build-time tool only;
the generated PNGs and theme.json have zero runtime font/web dependencies).
"""

import json
import math
from pathlib import Path

import cairo
import gi

gi.require_version("Pango", "1.0")
gi.require_version("PangoCairo", "1.0")
from gi.repository import Pango, PangoCairo  # noqa: E402

REPO_ROOT = Path(__file__).resolve().parent.parent
DEFAULT_THEME_DIR = REPO_ROOT / "assets/boot-splash/themes/kohiko"
EXAMPLE_THEME_DIR = REPO_ROOT / "docs/examples/minimal-boot-splash-theme"

# Approved prototype palette (viewBox 640x360)
BG_START = (0x10 / 255.0, 0x10 / 255.0, 0x19 / 255.0)  # #101019
BG_END = (0x18 / 255.0, 0x16 / 255.0, 0x25 / 255.0)    # #181625
GLOW_BLUE = (0x30 / 255.0, 0x34 / 255.0, 0x54 / 255.0)  # #303454
GLOW_PURPLE = (0x30 / 255.0, 0x23 / 255.0, 0x3F / 255.0)  # #30233F
TEXT_MAIN = "#F0EFF8"
TEXT_ACCENT = "#91B3F5"
TILE_RGB = (0x91 / 255.0, 0xB3 / 255.0, 0xF5 / 255.0)   # #91B3F5

FONT_FAMILY = "Noto Sans, DejaVu Sans, sans-serif"


def rounded_rect(ctx, x, y, w, h, r):
    r = min(r, w * 0.5, h * 0.5)
    ctx.new_sub_path()
    ctx.arc(x + w - r, y + r, r, -math.pi / 2, 0)
    ctx.arc(x + w - r, y + h - r, r, 0, math.pi / 2)
    ctx.arc(x + r, y + h - r, r, math.pi / 2, math.pi)
    ctx.arc(x + r, y + r, r, math.pi, 3 * math.pi / 2)
    ctx.close_path()


def make_background(path: Path, width=640, height=360, c1=BG_START, c2=BG_END):
    surf = cairo.ImageSurface(cairo.FORMAT_ARGB32, width, height)
    ctx = cairo.Context(surf)
    grad = cairo.LinearGradient(0, 0, width, height)
    grad.add_color_stop_rgb(0.0, *c1)
    grad.add_color_stop_rgb(1.0, *c2)
    ctx.set_source(grad)
    ctx.paint()
    surf.write_to_png(str(path))


def make_glow(path: Path, width: int, height: int, rgb, max_alpha: float):
    surf = cairo.ImageSurface(cairo.FORMAT_ARGB32, width, height)
    ctx = cairo.Context(surf)
    ctx.set_operator(cairo.OPERATOR_CLEAR)
    ctx.paint()
    ctx.set_operator(cairo.OPERATOR_OVER)
    ctx.save()
    ctx.translate(width * 0.5, height * 0.5)
    ctx.scale(width * 0.5, height * 0.5)
    pat = cairo.RadialGradient(0.0, 0.0, 0.0, 0.0, 0.0, 1.0)
    pat.add_color_stop_rgba(0.0, rgb[0], rgb[1], rgb[2], max_alpha)
    pat.add_color_stop_rgba(0.6, rgb[0], rgb[1], rgb[2], max_alpha * 0.28)
    pat.add_color_stop_rgba(1.0, rgb[0], rgb[1], rgb[2], 0.0)
    ctx.set_source(pat)
    ctx.arc(0.0, 0.0, 1.0, 0.0, 2.0 * math.pi)
    ctx.fill()
    ctx.restore()
    surf.write_to_png(str(path))


def make_wordmark(path: Path, main_text="Kohiko", accent_text="DE", font_px=86, letter_spacing_pt=-2.6):
    # Measure via PangoCairo markup with tight geometric tracking.
    spacing_pango = int(letter_spacing_pt * Pango.SCALE)
    markup = (
        f'<span letter_spacing="{spacing_pango}" font_weight="600" foreground="{TEXT_MAIN}">{main_text}</span>'
        f'<span letter_spacing="{spacing_pango}" font_weight="700" foreground="{TEXT_ACCENT}">{accent_text}</span>'
    )
    scratch = cairo.ImageSurface(cairo.FORMAT_ARGB32, 1, 1)
    sctx = cairo.Context(scratch)
    layout = PangoCairo.create_layout(sctx)
    desc = Pango.FontDescription.from_string(f"{FONT_FAMILY} {font_px}px")
    layout.set_font_description(desc)
    layout.set_markup(markup, -1)
    ink, logical = layout.get_pixel_extents()

    pad_x = 12
    pad_y = 8
    w = max(1, ink.width + pad_x * 2)
    h = max(1, ink.height + pad_y * 2)

    surf = cairo.ImageSurface(cairo.FORMAT_ARGB32, w, h)
    ctx = cairo.Context(surf)
    ctx.set_operator(cairo.OPERATOR_CLEAR)
    ctx.paint()
    ctx.set_operator(cairo.OPERATOR_OVER)

    layout = PangoCairo.create_layout(ctx)
    layout.set_font_description(desc)
    layout.set_markup(markup, -1)
    ctx.move_to(pad_x - ink.x, pad_y - ink.y)
    PangoCairo.show_layout(ctx, layout)
    surf.write_to_png(str(path))
    return w, h


def make_tile(path: Path, w: int, h: int, r: float, rgb=TILE_RGB):
    surf = cairo.ImageSurface(cairo.FORMAT_ARGB32, w, h)
    ctx = cairo.Context(surf)
    ctx.set_operator(cairo.OPERATOR_CLEAR)
    ctx.paint()
    ctx.set_operator(cairo.OPERATOR_OVER)
    rounded_rect(ctx, 0, 0, w, h, r)
    ctx.set_source_rgb(*rgb)
    ctx.fill()
    surf.write_to_png(str(path))


def render_preview(path: Path, theme_dir: Path, width=960, height=540, elapsed_sec=0.0):
    bg = cairo.ImageSurface.create_from_png(str(theme_dir / "background.png"))
    wm = cairo.ImageSurface.create_from_png(str(theme_dir / "wordmark.png"))
    glows_dir = theme_dir / "glows"
    anim_dir = theme_dir / "animation"

    surf = cairo.ImageSurface(cairo.FORMAT_ARGB32, width, height)
    ctx = cairo.Context(surf)
    ctx.set_source_rgb(*BG_START)
    ctx.paint()

    sx = width / bg.get_width()
    sy = height / bg.get_height()
    scale = max(sx, sy)
    ctx.save()
    ctx.translate((width - bg.get_width() * scale) * 0.5, (height - bg.get_height() * scale) * 0.5)
    ctx.scale(scale, scale)
    ctx.set_source_surface(bg, 0, 0)
    ctx.paint()
    ctx.restore()

    unit = min(width / 640.0, height / 360.0)
    t = (elapsed_sec / 9.0) * math.tau
    p = (elapsed_sec / 2.8) * math.tau

    glow_specs = [
        ("glow-blue.png", 660.0, 520.0, 220.0, 100.0, 0.0),
        ("glow-purple.png", 640.0, 500.0, -240.0, -110.0, 0.0),
    ]
    for fname, gw, gh, amp_x, amp_y, phase in glow_specs:
        gp = glows_dir / fname
        if gp.exists():
            gsurf = cairo.ImageSurface.create_from_png(str(gp))
            cx = width * 0.5 + amp_x * math.cos(t + phase) * (width / 640.0)
            cy = height * 0.5 + amp_y * math.sin(t + phase) * (height / 360.0)
            draw_w = gw * (width / 640.0)
            draw_h = gh * (height / 360.0)
            ctx.save()
            ctx.translate(cx - draw_w * 0.5, cy - draw_h * 0.5)
            ctx.scale(draw_w / gsurf.get_width(), draw_h / gsurf.get_height())
            ctx.set_source_surface(gsurf, 0, 0)
            ctx.paint()
            ctx.restore()

    # Wordmark centered slightly above midpoint, matching prototype y=180 baseline
    wm_scale = 0.5 * unit
    wm_w = wm.get_width() * wm_scale
    wm_h = wm.get_height() * wm_scale
    ctx.save()
    ctx.translate(width * 0.5 - wm_w * 0.5, height * 0.5 - wm_h * 0.85)
    ctx.scale(wm_scale, wm_scale)
    ctx.set_source_surface(wm, 0, 0)
    ctx.paint()
    ctx.restore()

    # BSP 3-tile animation below wordmark (offsets from viewBox center 320, 180)
    tile_specs = [
        ("tile-0.png", -14.0, 22.0, 15.0, 27.0),
        ("tile-1.png", 4.0, 22.0, 12.0, 12.0),
        ("tile-2.png", 4.0, 37.0, 12.0, 12.0),
    ]
    for i, (fname, ox, oy, tw, th) in enumerate(tile_specs):
        tp = anim_dir / fname
        if tp.exists():
            tsurf = cairo.ImageSurface.create_from_png(str(tp))
            opacity = 0.18 + 0.82 * ((0.5 + 0.5 * math.cos(p - i * 1.5)) ** 1.5)
            dx = width * 0.5 + ox * unit
            dy = height * 0.5 + oy * unit
            ctx.save()
            ctx.translate(dx, dy)
            ctx.scale((tw * unit) / tsurf.get_width(), (th * unit) / tsurf.get_height())
            ctx.set_source_surface(tsurf, 0, 0)
            ctx.paint_with_alpha(opacity)
            ctx.restore()

    surf.write_to_png(str(path))


def write_default_theme():
    (DEFAULT_THEME_DIR / "glows").mkdir(parents=True, exist_ok=True)
    (DEFAULT_THEME_DIR / "animation").mkdir(parents=True, exist_ok=True)

    make_background(DEFAULT_THEME_DIR / "background.png", 640, 360)
    make_glow(DEFAULT_THEME_DIR / "glows/glow-blue.png", 320, 256, GLOW_BLUE, 0.85)
    make_glow(DEFAULT_THEME_DIR / "glows/glow-purple.png", 320, 256, GLOW_PURPLE, 0.75)
    make_wordmark(DEFAULT_THEME_DIR / "wordmark.png", "Kohiko", "DE", font_px=86, letter_spacing_pt=-2.6)

    # 2x scale rounded BSP tiles (#91B3F5): tall left + 2 stacked right
    make_tile(DEFAULT_THEME_DIR / "animation/tile-0.png", 30, 54, 5.0)
    make_tile(DEFAULT_THEME_DIR / "animation/tile-1.png", 24, 24, 5.0)
    make_tile(DEFAULT_THEME_DIR / "animation/tile-2.png", 24, 24, 5.0)

    manifest = {
        "schema_version": 1,
        "id": "kohiko",
        "name": "KohikoDE Default",
        "author": "KohikoDE",
        "version": "1.1.0",
        "description": "Ambient dark indigo gradient with stationary KohikoDE wordmark and BSP three-tile loading animation.",
        "background": {
            "mode": "ambient",
            "image": "background.png",
            "color": "#101019",
            "scale": "cover",
            "fps": 15,
            "period_ms": 9000,
            "glows": [
                {
                    "image": "glows/glow-blue.png",
                    "width": 660,
                    "height": 520,
                    "orbit_x": 220,
                    "orbit_y": 100,
                    "phase": 0.0,
                },
                {
                    "image": "glows/glow-purple.png",
                    "width": 640,
                    "height": 500,
                    "orbit_x": -240,
                    "orbit_y": -110,
                    "phase": 0.0,
                },
            ],
        },
        "wordmark": {
            "image": "wordmark.png",
            "scale": 0.5,
            "offset_x": 0,
            "offset_y": -18,
        },
        "animation": {
            "mode": "bsp_tiles",
            "fps": 30,
            "period_ms": 2800,
            "min_opacity": 0.18,
            "max_opacity": 1.0,
            "phase_step": 1.5,
            "power": 1.5,
            "tiles": [
                {"image": "animation/tile-0.png", "x": -14, "y": 22, "width": 15, "height": 27},
                {"image": "animation/tile-1.png", "x": 4, "y": 22, "width": 12, "height": 12},
                {"image": "animation/tile-2.png", "x": 4, "y": 37, "width": 12, "height": 12},
            ],
        },
        "fallback": {
            "preview": "preview.png",
        },
    }
    (DEFAULT_THEME_DIR / "theme.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    render_preview(DEFAULT_THEME_DIR / "preview.png", DEFAULT_THEME_DIR, 960, 540, elapsed_sec=0.0)


def write_example_static_theme():
    EXAMPLE_THEME_DIR.mkdir(parents=True, exist_ok=True)
    make_background(
        EXAMPLE_THEME_DIR / "background.png",
        640,
        360,
        c1=(0x12 / 255.0, 0x13 / 255.0, 0x1D / 255.0),
        c2=(0x1C / 255.0, 0x20 / 255.0, 0x30 / 255.0),
    )
    make_wordmark(EXAMPLE_THEME_DIR / "wordmark.png", "My", "Linux", font_px=76, letter_spacing_pt=-1.5)
    manifest = {
        "schema_version": 1,
        "id": "minimal-static",
        "name": "Minimal Static Example",
        "author": "Example Author",
        "version": "1.0.0",
        "description": "Minimal static declarative custom boot splash theme template.",
        "background": {
            "mode": "static",
            "image": "background.png",
            "color": "#12131D",
            "scale": "cover",
        },
        "wordmark": {
            "image": "wordmark.png",
            "scale": 0.5,
            "offset_x": 0,
            "offset_y": 0,
        },
        "animation": {
            "mode": "none",
        },
        "fallback": {
            "preview": "preview.png",
        },
    }
    (EXAMPLE_THEME_DIR / "theme.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    render_preview(EXAMPLE_THEME_DIR / "preview.png", EXAMPLE_THEME_DIR, 960, 540, elapsed_sec=0.0)


if __name__ == "__main__":
    write_default_theme()
    write_example_static_theme()
    total_default = sum(p.stat().st_size for p in DEFAULT_THEME_DIR.rglob("*") if p.is_file())
    total_example = sum(p.stat().st_size for p in EXAMPLE_THEME_DIR.rglob("*") if p.is_file())
    print(f"Generated default theme ({total_default} bytes) at {DEFAULT_THEME_DIR}")
    print(f"Generated example theme ({total_example} bytes) at {EXAMPLE_THEME_DIR}")
