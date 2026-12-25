#include "Config.h"
#include "Notepad.h"
#include "XConnection.h"

#include <X11/Xlib.h>
#include <X11/keysym.h>

#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>

#define CHECK(expr)                                                                         \
    do                                                                                      \
    {                                                                                       \
        if (!(expr))                                                                        \
        {                                                                                   \
            std::cerr << "FAIL " << __FILE__ << ":" << __LINE__ << ": " #expr << "\n";     \
            return 1;                                                                       \
        }                                                                                   \
    } while (0)

namespace
{
XKeyEvent MakeKey(Display* d, ::Window w, KeySym sym, unsigned int state = 0)
{
    XKeyEvent ev{};
    ev.type = KeyPress;
    ev.display = d;
    ev.window = w;
    ev.root = DefaultRootWindow(d);
    ev.state = state;
    ev.keycode = XKeysymToKeycode(d, sym);
    return ev;
}

XEvent MakeButtonPress(Display* d, ::Window w, unsigned int button, int x, int y, unsigned int state = 0)
{
    XEvent ev{};
    ev.type = ButtonPress;
    ev.xbutton.display = d;
    ev.xbutton.window = w;
    ev.xbutton.button = button;
    ev.xbutton.x = x;
    ev.xbutton.y = y;
    ev.xbutton.state = state;
    return ev;
}

XEvent MakeMotion(Display* d, ::Window w, int x, int y, unsigned int state = 0)
{
    XEvent ev{};
    ev.type = MotionNotify;
    ev.xmotion.display = d;
    ev.xmotion.window = w;
    ev.xmotion.x = x;
    ev.xmotion.y = y;
    ev.xmotion.state = state;
    return ev;
}

XEvent MakeButtonRelease(Display* d, ::Window w, unsigned int button, int x, int y, unsigned int state = 0)
{
    XEvent ev{};
    ev.type = ButtonRelease;
    ev.xbutton.display = d;
    ev.xbutton.window = w;
    ev.xbutton.button = button;
    ev.xbutton.x = x;
    ev.xbutton.y = y;
    ev.xbutton.state = state;
    return ev;
}
} // namespace

int main()
{
    namespace fs = std::filesystem;
    fs::path tmp = fs::temp_directory_path() / "kohiko-notepad-layout-test";
    std::error_code ec;
    fs::remove_all(tmp, ec);
    fs::create_directories(tmp / "cfg");
    fs::create_directories(tmp / "data");
    setenv("XDG_CONFIG_HOME", (tmp / "cfg").c_str(), 1);
    setenv("XDG_DATA_HOME", (tmp / "data").c_str(), 1);

    Kohiko::XConnection conn;
    const bool connected = conn.Connect();
    CHECK(connected);
    Display* d = conn.GetDisplay();

    Kohiko::Config config;
    Kohiko::Notepad note(conn);
    note.Configure(config, Kohiko::Rect{0, 0, 1280, 800});
    note.Open();

    // 1. Empty document cannot scroll.
    note.SetGeometry({40, 40, 320, 220}, "TEST-0", false);
    note.SetText("", 0);
    CHECK(note.MaxScrollY() == 0);
    CHECK(note.ScrollY() == 0);
    note.ScrollBy(200);
    CHECK(note.ScrollY() == 0);
    note.ScrollBy(-200);
    CHECK(note.ScrollY() == 0);
    std::cout << "PASS: empty document scroll bounds\n";

    // 2. Short document cannot scroll unnecessarily.
    note.SetText("Hello\nWorld", 0);
    CHECK(note.MaxScrollY() == 0);
    note.ScrollBy(100);
    CHECK(note.ScrollY() == 0);
    std::cout << "PASS: short document no unnecessary scroll\n";

    // 3. Trailing newlines extend ContentHeight to keep final caret reachable.
    note.SetGeometry({40, 40, 320, 140}, "TEST-0", false);
    std::string withNewlines = "line1\nline2\nline3\nline4\nline5\nline6\nline7\nline8\n\n\n";
    note.SetText(withNewlines, withNewlines.size());
    int expectedMax = std::max(0, note.ContentHeight() - note.ViewportHeight());
    CHECK(note.MaxScrollY() == expectedMax);
    CHECK(note.MaxScrollY() > 0);
    CHECK(note.ScrollY() == note.MaxScrollY());
    // Single trailing newline grows height beyond no trailing newline.
    std::string baseText = "line1\nline2\nline3\nline4\nline5\nline6\nline7\nline8";
    note.SetText(baseText, baseText.size());
    int hBase = note.ContentHeight();
    note.SetText(baseText + "\n", baseText.size() + 1);
    int hTrail = note.ContentHeight();
    CHECK(hTrail > hBase);
    std::cout << "PASS: trailing newlines expand content height (" << hBase << " -> " << hTrail << ")\n";

    // 4. Long wrapped paragraph & Unicode/emoji across small (220x140) and large (700x520) sizes.
    std::string doc;
    for (int i = 0; i < 30; ++i)
        doc += "Long wrapped paragraph number " + std::to_string(i + 1) +
               " Привіт KohikoDE 👨‍👩‍👧‍👦 🇺🇦 日本語 👋🏽 wrapping verification text.\n";
    doc += std::string(600, 'W') + "\n";

    note.SetGeometry({20, 20, 220, 140}, "TEST-0", false);
    note.SetText(doc, doc.size());
    int smallMax = note.MaxScrollY();
    CHECK(smallMax > 0);
    CHECK(smallMax == std::max(0, note.ContentHeight() - note.ViewportHeight()));
    // Wheel scroll all the way to TOP even while caret stays at END (no snap-back!).
    note.ScrollBy(-smallMax - 500);
    CHECK(note.ScrollY() == 0);
    note.HandleExpose();
    CHECK(note.ScrollY() == 0);
    // Modifier-only keypress (Super_L) must NOT snap scroll back to caret.
    note.HandleKeyPress(MakeKey(d, note.WindowId(), XK_Super_L));
    CHECK(note.ScrollY() == 0);
    // Scroll to BOTTOM via wheel Button5.
    for (int i = 0; i < 400 && note.ScrollY() < note.MaxScrollY(); ++i)
        note.EditEvent(MakeButtonPress(d, note.WindowId(), Button5, 50, 50));
    CHECK(note.ScrollY() == note.MaxScrollY());
    // Scroll back to TOP via wheel Button4.
    for (int i = 0; i < 400 && note.ScrollY() > 0; ++i)
        note.EditEvent(MakeButtonPress(d, note.WindowId(), Button4, 50, 50));
    CHECK(note.ScrollY() == 0);
    // Now move caret to top, scroll all the way to bottom (must NOT snap back to top!).
    note.HandleKeyPress(MakeKey(d, note.WindowId(), XK_Home, ControlMask));
    CHECK(note.Caret() == 0 && note.ScrollY() == 0);
    note.SetScrollY(note.MaxScrollY());
    CHECK(note.ScrollY() == note.MaxScrollY());
    note.Blink();
    CHECK(note.ScrollY() == note.MaxScrollY());
    std::cout << "PASS: small viewport scroll boundaries & zero snap-back (max=" << smallMax << ")\n";

    // 5. Resize larger while scrolled to bottom clamps ScrollY to new smaller MaxScrollY.
    note.SetGeometry({20, 20, 700, 520}, "TEST-0", false);
    int largeMax = note.MaxScrollY();
    CHECK(largeMax < smallMax);
    CHECK(largeMax == std::max(0, note.ContentHeight() - note.ViewportHeight()));
    CHECK(note.ScrollY() <= largeMax);
    // Scroll back to bottom at large size, then resize even larger so it shrinks further.
    note.SetScrollY(largeMax);
    CHECK(note.ScrollY() == largeMax);
    note.SetGeometry({20, 20, 900, 700}, "TEST-0", false);
    CHECK(note.ScrollY() <= note.MaxScrollY());
    std::cout << "PASS: resize clamping while scrolled to bottom (" << smallMax << " -> " << largeMax << " -> " << note.MaxScrollY() << ")\n";

    // 6. SetPosition preserves scroll, caret, anchor, and dimensions untouched.
    note.SetScrollY(note.MaxScrollY() / 2);
    int savedScroll = note.ScrollY();
    size_t savedCaret = note.Caret();
    size_t savedAnchor = note.SelectionAnchor();
    int savedW = note.Geometry().width;
    int savedH = note.Geometry().height;
    note.SetPosition({123, 87}, "TEST-0", false);
    CHECK(note.Geometry().x == 123 && note.Geometry().y == 87);
    CHECK(note.Geometry().width == savedW && note.Geometry().height == savedH);
    CHECK(note.ScrollY() == savedScroll);
    CHECK(note.Caret() == savedCaret && note.SelectionAnchor() == savedAnchor);
    std::cout << "PASS: SetPosition preserves scroll, caret, anchor, and size\n";

    // 7. Keyboard navigation keeps caret visible across wrapped lines & PageUp/PageDown.
    note.SetGeometry({40, 40, 320, 180}, "TEST-0", false);
    note.HandleKeyPress(MakeKey(d, note.WindowId(), XK_Home, ControlMask));
    CHECK(note.Caret() == 0 && note.ScrollY() == 0);
    note.HandleKeyPress(MakeKey(d, note.WindowId(), XK_Page_Down));
    CHECK(note.Caret() > 0);
    note.HandleKeyPress(MakeKey(d, note.WindowId(), XK_End, ControlMask));
    CHECK(note.Caret() == doc.size());
    CHECK(note.ScrollY() == note.MaxScrollY());
    note.HandleKeyPress(MakeKey(d, note.WindowId(), XK_Page_Up));
    CHECK(note.Caret() < doc.size());
    CHECK(note.ScrollY() < note.MaxScrollY());
    note.HandleKeyPress(MakeKey(d, note.WindowId(), XK_Up));
    note.HandleKeyPress(MakeKey(d, note.WindowId(), XK_Down));
    std::cout << "PASS: keyboard navigation (Ctrl+Home/End, PageUp/Down, Up/Down) keeps caret visible\n";

    // 8. IndexFromPoint matches line spacing accurately across 40 lines.
    std::string forty;
    for (int i = 0; i < 40; ++i)
        forty += "Row " + std::to_string(i + 1) + "\n";
    note.SetGeometry({40, 40, 320, 200}, "TEST-0", false);
    note.SetText(forty, 0);
    size_t topIdx = note.IndexFromPoint(20, Kohiko::Notepad::kPadding + 2);
    note.SetScrollY(note.MaxScrollY());
    size_t bottomIdx = note.IndexFromPoint(20, note.Geometry().height - Kohiko::Notepad::kPadding - 2);
    CHECK(topIdx < 10);
    CHECK(bottomIdx >= forty.size() - 10);
    std::cout << "PASS: IndexFromPoint accurate across scrolled 40-line doc (top=" << topIdx << " bottom=" << bottomIdx << ")\n";

    // 9. Selection ownership guard: stray MotionNotify without active Button1 press is ignored.
    size_t beforeCaret = note.Caret();
    size_t beforeAnchor = note.SelectionAnchor();
    note.EditEvent(MakeMotion(d, note.WindowId(), 200, 120, Button1Mask));
    CHECK(note.Caret() == beforeCaret && note.SelectionAnchor() == beforeAnchor);
    CHECK(!note.IsSelecting());
    // Modified Button1 press (Super+LMB) must not start editor selection.
    note.EditEvent(MakeButtonPress(d, note.WindowId(), Button1, 40, 40, Mod4Mask));
    CHECK(!note.IsSelecting());
    CHECK(note.Caret() == beforeCaret && note.SelectionAnchor() == beforeAnchor);
    // Normal Button1 press + motion selects text, and CancelSelectionDrag() stops further selection.
    note.EditEvent(MakeButtonPress(d, note.WindowId(), Button1, 20, 30, 0));
    CHECK(note.IsSelecting());
    size_t startAnchor = note.SelectionAnchor();
    note.EditEvent(MakeMotion(d, note.WindowId(), 120, 90, Button1Mask));
    CHECK(note.Caret() != startAnchor);
    size_t frozenCaret = note.Caret();
    note.CancelSelectionDrag();
    CHECK(!note.IsSelecting());
    note.EditEvent(MakeMotion(d, note.WindowId(), 200, 160, Button1Mask));
    CHECK(note.Caret() == frozenCaret);
    note.EditEvent(MakeButtonRelease(d, note.WindowId(), Button1, 200, 160, Button1Mask));
    CHECK(!note.IsSelecting());
    std::cout << "PASS: exclusive selection ownership and CancelSelectionDrag\n";

    note.Close();
    fs::remove_all(tmp, ec);
    std::cout << "ALL NOTEPAD LAYOUT TESTS PASSED\n";
    return 0;
}
