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

    // Extended grapheme cluster tests (ZWJ family, flags, skin tone, VS16 heart, combining mark).
    edit.Reset();
    edit.multiline = true;
    text.clear();
    const std::string family = "\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x91\xA7\xE2\x80\x8D\xF0\x9F\x91\xA6"; // 👨‍👩‍👧‍👦
    const std::string ua = "\xF0\x9F\x87\xBA\xF0\x9F\x87\xA6"; // 🇺🇦
    const std::string us = "\xF0\x9F\x87\xBA\xF0\x9F\x87\xB8"; // 🇺🇸
    const std::string thumb = "\xF0\x9F\x91\x8D\xF0\x9F\x8F\xBD"; // 👍🏽
    const std::string heart = "\xE2\x9D\xA4\xEF\xB8\x8F"; // ❤️
    const std::string eacute = "e\xCC\x81"; // e + combining acute

    edit.Insert(text, "a" + family + ua + us + thumb + heart + eacute + "z");
    require(edit.caret == text.size());
    press(XK_BackSpace); require(text == "a" + family + ua + us + thumb + heart + eacute);
    press(XK_BackSpace); require(text == "a" + family + ua + us + thumb + heart);
    press(XK_BackSpace); require(text == "a" + family + ua + us + thumb);
    press(XK_BackSpace); require(text == "a" + family + ua + us);
    press(XK_BackSpace); require(text == "a" + family + ua);
    press(XK_BackSpace); require(text == "a" + family);
    press(XK_BackSpace); require(text == "a");

    edit.Reset();
    text.clear();
    edit.Insert(text, family + ua + thumb);
    press(XK_Home);
    require(edit.caret == 0);
    press(XK_Right);
    require(edit.caret == family.size());
    press(XK_Right);
    require(edit.caret == family.size() + ua.size());
    press(XK_Right);
    require(edit.caret == text.size());
    press(XK_Left);
    require(edit.caret == family.size() + ua.size());
    press(XK_Delete);
    require(text == family + ua);
    press(XK_Home);
    press(XK_Delete);
    require(text == ua);

    // Hangul jamo, Indic conjuncts, CRLF and multiline Pango caret boundaries.
    const std::string hangul = "한";
    const std::string conjunct = "क्ष";
    edit.Reset();
    text.clear();
    edit.Insert(text, hangul + "\n" + conjunct);
    press(XK_BackSpace);
    require(text == hangul + "\n");
    press(XK_BackSpace);
    require(text == hangul);
    press(XK_BackSpace);
    require(text.empty());
    require(PrevGraphemeBoundary("a\r\nb", 3) == 1);
    require(NextGraphemeBoundary("a\r\nb", 1) == 3);

    std::cout << "Unicode selection, grapheme clusters, history, word movement, multiline and secret fields passed\n";
}
