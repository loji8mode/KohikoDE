#include "UiDrawing.h"
#include <X11/Xutil.h>

#include <iostream>

int main()
{
    using namespace Kohiko;
    auto* display = XOpenDisplay(nullptr);
    if (!display) { std::cerr << "No test display\n"; return 1; }
    const int screen = DefaultScreen(display);
    auto pixmap = XCreatePixmap(display, RootWindow(display, screen), 96, 72, DefaultDepth(display, screen));
    auto gc = XCreateGC(display, pixmap, 0, nullptr);
    bool ok = true;
    constexpr unsigned background = 0x182234;
    constexpr unsigned foreground = 0xe9a66e;
    {
        UiPaintFrame paint(display, pixmap, DefaultVisual(display, screen), 96, 72);
        UiRound(display, pixmap, gc, {0, 0, 96, 72}, background, 0);
        UiRound(display, pixmap, gc, {2, 2, 33, 29}, foreground, 11);
        Rect clip{56, 2, 16, 35};
        UiPaintFrame::Clip(pixmap, &clip);
        UiRound(display, pixmap, gc, {48, 2, 36, 30}, foreground, 9);
        UiPaintFrame::Clip(pixmap, nullptr);
        UiSymbol(display, pixmap, gc, {11, 39, 28, 28}, "audio-headphones", foreground);
        UiSymbol(display, pixmap, gc, {55, 41, 23, 23}, "audio-headset", 0x6eb6ee);
    }
    auto* image = XGetImage(display, pixmap, 0, 0, 96, 72, AllPlanes, ZPixmap);
    if (!image) return 1;
    auto pixel = [&](int x, int y) { return XGetPixel(image, x, y) & 0xffffff; };
    auto intermediate = [&](Rect rect, unsigned fg) {
        int count = 0;
        for (int y = rect.y; y < rect.Bottom(); ++y)
            for (int x = rect.x; x < rect.Right(); ++x)
                if (pixel(x, y) != background && pixel(x, y) != fg) ++count;
        return count;
    };
    ok &= pixel(2, 2) == background && pixel(11, 12) == foreground;
    ok &= intermediate({2, 2, 11, 11}, foreground) >= 6;
    ok &= pixel(55, 15) == background && pixel(56, 15) == foreground && pixel(72, 15) == background;
    ok &= intermediate({11, 39, 28, 28}, foreground) >= 20;
    ok &= intermediate({55, 41, 23, 23}, 0x6eb6ee) >= 20;
    auto* first = UiIconSurface("headphones", 18, foreground);
    ok &= first && first == UiIconSurface("headphones", 18, foreground);
    ok &= first != UiIconSurface("headphones", 36, foreground);
    ok &= first != UiIconSurface("headphones", 18, 0x6eb6ee);
    XDestroyImage(image);
    XFreeGC(display, gc);
    XFreePixmap(display, pixmap);
    XCloseDisplay(display);
    if (ok) std::cout << "PASS: rounded and SVG coverage, Cairo clips, size and color cache keys\n";
    return ok ? 0 : 1;
}
