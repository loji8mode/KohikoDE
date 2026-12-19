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
        w.DrawText(18, 26, "Saturation / Value", t.foreground);
        w.DrawText(265, 26, "Hue", t.muted);
        for (int y = 0; y < plane.height; y += 3)
        {
            double f = y / double(plane.height - 1);
            for (int x = 0; x < plane.width; x += 3)
                w.FillRect({plane.x + x, plane.y + y, 3, 3}, RGB(hue, x / double(plane.width - 1), 1 - f));
            w.FillRect({strip.x, strip.y + y, strip.width, 3}, RGB(f, 1, 1));
        }
        Rect marker{plane.x + int(sat * (plane.width - 1)) - 4, plane.y + int((1 - val) * (plane.height - 1)) - 4,
                    9, 9};
        w.DrawBorder(marker, 0xffffff, 2);
        w.DrawBorder(marker.Shrunk(2), 0x101010);
        w.DrawBorder({strip.x - 2, strip.y + int(hue * (strip.height - 1)) - 2, strip.width + 4, 6}, 0xffffff, 2);
        w.FillRect({314, 43, 48, 54}, original);
        w.FillRect({362, 43, 48, 54}, color);
        w.DrawText(314, 26, "Preview", t.muted);
        w.DrawText(314, 129, "HEX", t.foreground);
        for (int i = 1; i < 4; i++)
            w.DrawText(18 + (i - 1) * 134, 264, std::string(1, " RGB"[i]), t.foreground);
        if (!apply->enabled) w.DrawText(18, 298, "Use six HEX digits or RGB 0–255", t.danger);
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
        f->bounds = i ? Rect{36 + (i - 1) * 134, 242, 104, 32} : Rect{310, 138, 106, 32};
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
