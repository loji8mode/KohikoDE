#pragma once

#include "Types.h"
#include <X11/Xlib.h>
#include <algorithm>
#include <initializer_list>
#include <string_view>

namespace Kohiko
{
inline void UiRound(Display* d, Drawable target, GC gc, Rect r, unsigned color, int radius = 7)
{
    if (r.width <= 0 || r.height <= 0) return;
    radius = std::min({radius, r.width / 2, r.height / 2});
    XSetForeground(d, gc, color);
    if (!radius)
    {
        XFillRectangle(d, target, gc, r.x, r.y, r.width, r.height);
        return;
    }
    const int diameter = radius * 2;
    XFillRectangle(d, target, gc, r.x + radius, r.y, r.width - diameter, r.height);
    XFillRectangle(d, target, gc, r.x, r.y + radius, r.width, r.height - diameter);
    for (int i = 0; i < 4; ++i)
    {
        int x = i == 0 || i == 3 ? r.Right() - diameter : r.x;
        int y = i >= 2 ? r.Bottom() - diameter : r.y;
        XFillArc(d, target, gc, x, y, diameter, diameter, i * 90 * 64, 90 * 64);
    }
}

// Small original outline glyphs for native controls and missing device icons.
inline void UiSymbol(Display* d, Drawable target, GC gc, Rect r, std::string_view name, unsigned color)
{
    const int size = std::min(r.width, r.height);
    if (size < 9) return;
    const int x = r.x + (r.width - size) / 2;
    const int y = r.y + (r.height - size) / 2;
    auto scale = [size](int p) { return p * size / 24; };
    auto path = [&](std::initializer_list<Point> list)
    {
        XPoint points[24];
        std::size_t count = 0;
        for (auto point : list)
            points[count++] = {short(x + scale(point.x)), short(y + scale(point.y))};
        XDrawLines(d, target, gc, points, static_cast<int>(count), CoordModeOrigin);
    };
    auto arc = [&](int left, int top, int width, int height, int start, int angle)
    {
        XDrawArc(d, target, gc, x + scale(left), y + scale(top), scale(width), scale(height),
                 start * 64, angle * 64);
    };
    auto dot = [&](int left, int top)
    {
        XFillArc(d, target, gc, x + scale(left), y + scale(top), 2, 2, 0, 360 * 64);
    };
    auto has = [name](std::string_view token) { return name.find(token) != std::string_view::npos; };
    XSetForeground(d, gc, color);
    XSetLineAttributes(d, gc, size >= 24 ? 2 : 1, LineSolid, CapRound, JoinRound);
    if (has("folder"))
        path({{3,19},{3,6},{10,6},{12,8},{21,8},{21,19},{3,19}});
    else if (name == "drive-harddisk")
    {
        path({{3,5},{21,5},{21,19},{3,19},{3,5}});
        path({{3,13},{21,13}}); dot(17,16);
    }
    else if (has("headphone") || has("headset"))
    {
        arc(3,3,18,18,0,180);
        path({{3,12},{3,19},{8,19},{8,12},{3,12}});
        path({{21,12},{21,19},{16,19},{16,12},{21,12}});
    }
    else if (has("microphone"))
    {
        arc(8,2,8,12,0,360); arc(5,5,14,13,180,180);
        path({{12,18},{12,22},{8,22},{16,22}});
    }
    else if (has("volume") || name == "audio-card")
    {
        path({{3,9},{7,9},{12,5},{12,19},{7,15},{3,15},{3,9}});
        if (has("muted"))
        {
            path({{16,9},{22,15}}); path({{22,9},{16,15}});
        }
        else arc(10,4,11,16,-58,116);
    }
    else if (has("wireless") || name == "wifi")
    {
        if (!has("weak") && !has("ok")) arc(2,5,20,21,43,94);
        if (!has("weak")) arc(5,9,14,15,43,94);
        arc(9,13,6,7,43,94); dot(11,18);
    }
    else if (has("wired") || has("ethernet"))
    {
        path({{3,20},{3,10},{7,10},{7,5},{17,5},{17,10},{21,10},{21,20},{3,20}});
        for (int p : {8,12,16}) path({{p,13},{p,16}});
    }
    else if (has("vpn") || has("lock"))
    {
        arc(7,3,10,11,0,180);
        path({{5,10},{19,10},{19,20},{5,20},{5,10}}); dot(11,14);
    }
    else if (has("bluetooth"))
        path({{5,6},{18,17},{12,22},{12,2},{18,7},{5,18}});
    else if (has("keyboard"))
    {
        path({{2,6},{22,6},{22,18},{2,18},{2,6}});
        for (int p : {6,10,14,18}) dot(p,10);
        path({{7,15},{17,15}});
    }
    else if (has("mouse"))
    {
        arc(6,2,12,20,0,360); path({{12,3},{12,10}});
    }
    else if (name == "edit-find")
    {
        arc(3,3,12,12,0,360); path({{14,14},{21,21}});
    }
    else if (name == "view-refresh")
    {
        arc(4,4,16,16,25,280); path({{20,4},{20,11},{14,10}});
    }
    else if (name == "go-next")
        path({{9,5},{16,12},{9,19}});
    else if (name == "go-previous")
        path({{15,5},{8,12},{15,19}});
    else if (name == "list-add")
    {
        path({{12,4},{12,20}}); path({{4,12},{20,12}});
    }
    else if (name == "window-close")
    {
        path({{6,6},{18,18}}); path({{18,6},{6,18}});
    }
    else if (name == "edit-delete")
    {
        path({{4,6},{20,6}}); path({{8,6},{9,3},{15,3},{16,6}});
        path({{6,7},{8,21},{16,21},{18,7}}); path({{10,10},{10,17}}); path({{14,10},{14,17}});
    }
    else if (name == "emblem-ok")
        path({{4,12},{9,17},{20,6}});
    else if (name == "user-home")
    {
        path({{2,11},{12,3},{22,11}}); path({{6,9},{6,21},{10,21},{10,15},{14,15},{14,21},{18,21},{18,9}});
    }
    else if (name == "display")
    {
        path({{3,4},{21,4},{21,16},{3,16},{3,4}}); path({{12,16},{12,21}}); path({{7,21},{17,21}});
    }
    else if (name == "settings")
    {
        for (auto [px,py] : {Point{8,5}, Point{16,12}, Point{10,19}})
        {
            arc(px-2,py-2,4,4,0,360);
            path({{3,py},{px-2,py}}); path({{px+2,py},{21,py}});
        }
    }
    else if (name == "preferences-desktop-theme")
        path({{12,2},{15,9},{22,12},{15,15},{12,22},{9,15},{2,12},{9,9},{12,2}});
    else if (name.starts_with("dialog-"))
    {
        arc(3,3,18,18,0,360); dot(11,7); path({{12,11},{12,17}});
    }
    else if (has("text-") || has("file") || has("pdf"))
    {
        path({{6,3},{14,3},{19,8},{19,21},{6,21},{6,3}}); path({{14,3},{14,8},{19,8}});
        path({{9,12},{16,12}}); path({{9,16},{16,16}});
    }
    else
    {
        path({{3,5},{21,5},{21,19},{3,19},{3,5}}); path({{3,9},{21,9}});
        path({{8,13},{16,13}}); path({{8,16},{13,16}});
    }
    XSetLineAttributes(d, gc, 0, LineSolid, CapButt, JoinMiter);
}
}
