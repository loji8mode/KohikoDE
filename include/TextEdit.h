#pragma once
#include "Font.h"
#include <X11/Xlib.h>
#include <string>
#include <vector>

namespace Kohiko
{
// Extended grapheme cluster boundary helpers (handles combining marks,
// variation selectors, skin-tone modifiers, ZWJ emoji sequences,
// keycaps, emoji tag sequences, and regional-indicator flag pairs).
size_t PrevGraphemeBoundary(const std::string& text, size_t pos);
size_t NextGraphemeBoundary(const std::string& text, size_t pos);
size_t ClampGraphemeBoundary(const std::string& text, size_t pos);

// One selection owner per top-level window. Paste is delivered asynchronously.
class EditClipboard
{
  public:
    void Copy(Display*, ::Window, const std::string&);
    void Request(Display*, ::Window);
    bool Handle(const XEvent&, ::Window, std::string& paste);
    void Cancel() { pending = false; }

  private:
    std::string data;
    bool pending = false;
};

struct EditKey
{
    KeySym sym;
    std::string text;
    static EditKey Lookup(XIC ic, XKeyEvent event);
};

class TextEdit
{
  public:
    size_t caret = 0, anchor = 0;
    int scroll = 0;
    bool multiline = false;
    void Reset(size_t offset = 0);
    bool Key(std::string& value, const EditKey& key, const XKeyEvent& event, EditClipboard& clipboard,
             bool secret = false);
    bool Insert(std::string& value, const std::string& text, bool secret = false);
    void PointAt(const std::string& value, Font& font, int x, bool extend);
    struct Layout
    {
        int x, cursor, left, right;
    };
    Layout Measure(const std::string& value, Font& font, int start, int width);

  private:
    struct Snapshot
    {
        std::string value;
        size_t caret, anchor;
    };
    std::vector<Snapshot> undo, redo;
};
}
