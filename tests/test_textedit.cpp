#include "TextEdit.h"
#include <X11/keysym.h>
#include <stdexcept>
#include <iostream>

using namespace Kohiko;

int main()
{
    TextEdit edit;
    EditClipboard clipboard;
    XKeyEvent e{};
    std::string text;
    auto require = [](bool ok)
    {
        if (!ok) throw std::runtime_error("Text editing regression");
    };
    auto press = [&](KeySym key, unsigned state = 0, bool secret = false)
    {
        e.state = state;
        edit.Key(text, {key, ""}, e, clipboard, secret);
    };
    edit.Insert(text, "Київ 🐈 test");
    press(XK_Left, ControlMask);
    press(XK_Left, ShiftMask);
    press(XK_Left, ShiftMask);
    edit.Insert(text, "місто ");
    require(text == "Київ місто test");
    press(XK_z, ControlMask);
    require(text == "Київ 🐈 test");
    press(XK_z, ControlMask | ShiftMask);
    require(text == "Київ місто test");
    press(XK_Home);
    press(XK_Delete, ControlMask);
    require(text == "місто test");
    press(XK_End);
    press(XK_BackSpace, ControlMask);
    require(text == "місто ");
    press(XK_a, ControlMask);
    edit.Insert(text, "a\nb");
    require(text == "ab");
    edit.multiline = true;
    press(XK_Return);
    edit.Insert(text, "тест");
    press(XK_Up);
    require(edit.caret == 2);
    press(XK_Down, ShiftMask);
    press(XK_Delete);
    require(text == "abст");
    edit.Reset();
    text.clear();
    edit.Insert(text, "пароль", true);
    press(XK_a, ControlMask, true);
    press(XK_c, ControlMask, true);
    press(XK_x, ControlMask, true);
    require(text == "пароль");
    press(XK_Delete, 0, true);
    press(XK_z, ControlMask, true);
    require(text.empty());
    require(!edit.Insert(text, "\xff"));
    std::cout << "Unicode selection, history, word movement, multiline and secret fields passed\n";
}
