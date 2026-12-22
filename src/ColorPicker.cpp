#include <X11/Xutil.h>
#include <cstdlib>
#include "NativeDialogs.h"
#include "UiWindow.h"
#include <X11/keysym.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <charconv>

namespace Kohiko
{
namespace
{
unsigned RGB(double h, double s, double v)
{
    auto channel = [&](int n)
    {
        double k = std::fmod(n + h * 6, 6.);
        return unsigned(std::round(255 * v * (1 - s * std::clamp(std::min(k, 4 - k), 0., 1.))));
    };
    return channel(5) << 16 | channel(3) << 8 | channel(1);
}
std::string Hex(unsigned c)
{
    char buf[12];
    std::snprintf(buf, sizeof(buf), "0x%06x", c);
    return buf;
}
struct Picker final : Widget
{
    Rect plane{18, 43, 242, 174}, strip{272, 43, 22, 174};
    int drag = 0;
    double hue = 0, sat = 0, val = 0;
    unsigned original = 0, color = 0;
    TextField* fields[4]{};
    Button* apply = nullptr;
    Display* display = nullptr;
    Pixmap planeImage = None, hueImage = None;
    double paintedHue = -1.0;

    ~Picker() override
    {
        if (planeImage) XFreePixmap(display, planeImage);
        if (hueImage) XFreePixmap(display, hueImage);
    }
    template<class Pixel>
    Pixmap Paint(UiWindow& window, Rect area, Pixel pixel)
    {
        display = window.GetDisplay();
        const int screen = DefaultScreen(display);
        const int depth = DefaultDepth(display, screen);
        auto* visual = DefaultVisual(display, screen);
        auto* image = XCreateImage(display, visual, depth, ZPixmap, 0, nullptr,
                                  area.width, area.height, 32, 0);
        if (!image) return None;
        image->data = static_cast<char*>(std::calloc(image->bytes_per_line, image->height));
        if (!image->data)
        {
            XDestroyImage(image);
            return None;
        }
        auto channel = [](unsigned value, unsigned long mask)
        {
            if (!mask) return 0ul;
            const auto unit = mask & -mask;
            return (((mask / unit) * value + 127) / 255) * unit;
        };
        for (int y = 0; y < area.height; ++y)
            for (int x = 0; x < area.width; ++x)
            {
                const auto rgb = pixel(double(x) / std::max(1, area.width - 1),
                                       double(y) / std::max(1, area.height - 1));
                XPutPixel(image, x, y, channel(rgb >> 16, visual->red_mask)
                    | channel((rgb >> 8) & 255, visual->green_mask) | channel(rgb & 255, visual->blue_mask));
            }
        auto output = XCreatePixmap(display, window.GetWindow(), area.width, area.height, depth);
        auto gc = XCreateGC(display, output, 0, nullptr);
        XPutImage(display, output, gc, image, 0, 0, 0, 0, area.width, area.height);
        XFreeGC(display, gc);
        XDestroyImage(image);
        return output;
    }

    void Sync(int source = -1)
    {
        for (int i = 0; i < 4; i++)
        {
            if (i == source) continue;
            fields[i]->text = i ? std::to_string((color >> (24 - i * 8)) & 255) : "#" + Hex(color).substr(2);
            fields[i]->editor.Reset(fields[i]->text.size());
        }
        apply->enabled = true;
    }
    void Set(unsigned c, int source = -1)
    {
        color = c;
        double r = (c >> 16) / 255., g = ((c >> 8) & 255) / 255., b = (c & 255) / 255.;
        val = std::max({r, g, b});
        double d = val - std::min({r, g, b});
        sat = val ? d / val : 0;
        if (d > 0)
        {
            double h = val == r ? (g - b) / d : val == g ? 2 + (b - r) / d : 4 + (r - g) / d;
            hue = (h < 0 ? h + 6 : h) / 6;
        }
        Sync(source);
    }
    void Change(int index, std::string value)
    {
        apply->enabled = false;
        if (!index)
        {
            if (value.starts_with("#"))
                value.erase(0, 1);
            else if (value.starts_with("0x"))
                value.erase(0, 2);
            if (value.size() != 6) return;
        }
        unsigned n;
        auto end = value.data() + value.size();
        auto result = std::from_chars(value.data(), end, n, index ? 10 : 16);
        if (result.ec != std::errc{} || result.ptr != end || (index && n > 255)) return;
        if (index)
        {
            int shift = 24 - index * 8;
            n = (color & ~(255u << shift)) | (n << shift);
        }
        Set(n, index);
    }
    bool WantsInput() const override { return true; }
    bool WantsScroll() const override { return true; }
    void OnPress(Point p) override
    {
        drag = plane.Contains(p) ? 1 : strip.Contains(p) ? 2 : 0;
        OnMotion(p, true);
    }
    void OnMotion(Point p, bool down) override
    {
        if (!drag || !down) return;
        auto y = std::clamp((p.y - plane.y) / double(plane.height - 1), 0., 1.);
        if (drag == 2)
            hue = y;
        else
        {
            sat = std::clamp((p.x - plane.x) / double(plane.width - 1), 0., 1.);
            val = 1 - y;
        }
        color = RGB(hue, sat, val);
        Sync();
    }
    void Draw(UiWindow& w) override
    {
        auto& t = w.Theme();
        w.DrawStyled({18, 7, 220, 24}, "Color", t.foreground, UiWindow::TextStyle::Heading);
        w.DrawText(263, 26, "Hue", t.muted);
        if (hue != paintedHue)
        {
            if (planeImage) XFreePixmap(display, planeImage);
            planeImage = Paint(w, plane, [&](double x, double y) { return RGB(hue, x, 1 - y); });
            paintedHue = hue;
        }
        if (!hueImage) hueImage = Paint(w, strip, [](double, double y) { return RGB(y, 1, 1); });
        if (planeImage) w.CopyImage(planeImage, plane);
        if (hueImage) w.CopyImage(hueImage, strip);
        Rect marker{plane.x + int(sat * (plane.width - 1)) - 4, plane.y + int((1 - val) * (plane.height - 1)) - 4,
                    9, 9};
        w.DrawBorder(marker, 0xffffff, 2, 5);
        w.DrawBorder(marker.Shrunk(2), 0x101010, 1, 4);
        w.DrawBorder({strip.x - 2, strip.y + int(hue * (strip.height - 1)) - 2, strip.width + 4, 6}, 0xffffff, 2);
        w.FillRoundedRect({314, 43, 96, 34}, color, 7);
        w.FillRoundedRect({314, 100, 96, 28}, original, 6);
        w.DrawText(314, 26, "Preview", t.muted);
        w.DrawText(314, 93, "Original", t.muted);
        w.DrawText(314, 147, "HEX", t.foreground);
        for (int i = 1; i < 4; i++)
            w.DrawText(18 + (i - 1) * 134, 264, std::string(1, " RGB"[i]), t.foreground);
        if (!apply->enabled) w.DrawText(18, 298, "Use six HEX digits or RGB 0–255", t.danger);
        w.FillRect({0, 307, w.Width(), 57}, t.surface);
        DrawChildren(w);
    }
};
}
std::optional<std::string> PickColor(Display* display, ::Window parent, EditClipboard& clipboard, unsigned rgb)
{
    UiWindow window;
    if (!window.Create("Choose Color", "kohiko-color", 432, 364, parent, display)) return {};
    auto root = std::make_unique<Picker>();
    Picker* picker = root.get();
    for (int i = 0; i < 4; i++)
    {
        auto f = std::make_unique<TextField>();
        f->bounds = i ? Rect{36 + (i - 1) * 134, 242, 104, 32} : Rect{310, 153, 106, 32};
        f->onChange = [picker, i](const std::string& value) { picker->Change(i, value); };
        picker->fields[i] = static_cast<TextField*>(picker->AddChild(std::move(f)));
    }
    std::optional<std::string> choice;
    auto accept = [&]
    {
        if (picker->apply->enabled)
        {
            choice = Hex(picker->color);
            window.Quit();
        }
    };
    auto cancel = std::make_unique<Button>();
    cancel->bounds = {184, 314, 106, 32};
    cancel->label = "Cancel";
    cancel->onClick = [&] { window.Quit(); };
    picker->AddChild(std::move(cancel));
    auto apply = std::make_unique<Button>();
    apply->bounds = {304, 314, 106, 32};
    apply->primary = true;
    apply->label = "Apply";
    apply->onClick = accept;
    picker->apply = static_cast<Button*>(picker->AddChild(std::move(apply)));
    picker->original = rgb;
    picker->Set(rgb);
    window.SetRoot(std::move(root));
    window.SetEventHandler(
        [&](XEvent& e)
        {
            if (e.type != KeyPress) return;
            auto key = XLookupKeysym(&e.xkey, 0);
            if (key == XK_Escape) window.Quit();
            if (key == XK_Return && !window.KeyboardFocus()) accept();
        });
    window.RunModal(parent, clipboard);
    return choice;
}
}
