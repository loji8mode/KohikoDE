#include "TextEdit.h"
#include "Utils.h"
#include <X11/XKBlib.h>
#include <X11/Xatom.h>
#include <X11/keysym.h>
#include <algorithm>
#include <cctype>
#include <glib.h>
#include <pango/pango.h>

namespace Kohiko
{
namespace
{
// Pango provides the same Unicode cursor boundaries used by the rendered
// text. Include a line's terminator so CRLF remains one cluster.
size_t GraphemeBoundary(const std::string& text, size_t pos, bool forward)
{
    const size_t probe = forward ? pos : pos - 1;
    const size_t begin = probe ? text.rfind('\n', probe - 1) + 1 : 0;
    const auto newline = text.find('\n', probe);
    const size_t end = newline == std::string::npos ? text.size() : newline + 1;
    const char* line = text.data() + begin;
    const size_t length = end - begin;
    if (length > G_MAXINT || !g_utf8_validate(line, length, nullptr))
        return forward ? Utils::Utf8NextBoundary(text, pos) : Utils::Utf8PrevBoundary(text, pos);

    const int characters = static_cast<int>(g_utf8_strlen(line, length));
    std::vector<PangoLogAttr> attrs(static_cast<size_t>(characters) + 1);
    pango_get_log_attrs(line, static_cast<int>(length), -1, nullptr, attrs.data(), characters + 1);

    size_t previous = begin;
    const char* ch = line;
    for (const auto& attr : attrs)
    {
        const size_t offset = static_cast<size_t>(ch - text.data());
        if (attr.is_cursor_position)
        {
            if (offset >= pos)
            {
                if (!forward) return previous;
                if (offset > pos) return offset;
            }
            previous = offset;
        }
        if (offset == end) break;
        ch = g_utf8_next_char(ch);
    }
    return forward ? end : previous;
}
} // namespace

size_t NextGraphemeBoundary(const std::string& text, size_t pos)
{
    return pos >= text.size() ? text.size() : GraphemeBoundary(text, pos, true);
}

size_t PrevGraphemeBoundary(const std::string& text, size_t pos)
{
    return pos == 0 || text.empty() ? 0 : GraphemeBoundary(text, std::min(pos, text.size()), false);
}

size_t ClampGraphemeBoundary(const std::string& text, size_t pos)
{
    pos = std::min(pos, text.size());
    if (pos == 0 || pos == text.size()) return pos;
    pos = Utils::Utf8ClampToBoundary(text, pos);
    size_t prev = PrevGraphemeBoundary(text, pos);
    size_t next = NextGraphemeBoundary(text, prev);
    if (pos == next) return pos;
    return (pos - prev < next - pos) ? prev : next;
}

void EditClipboard::Copy(Display* d, ::Window w, const std::string& text)
{
    data = text;
    XSetSelectionOwner(d, XInternAtom(d, "CLIPBOARD", False), w, CurrentTime);
}
void EditClipboard::Request(Display* d, ::Window w)
{
    pending = true;
    XConvertSelection(d, XInternAtom(d, "CLIPBOARD", False), XInternAtom(d, "UTF8_STRING", False),
                      XInternAtom(d, "KOHIKO_EDIT", False), w, CurrentTime);
}

bool EditClipboard::Handle(const XEvent& e, ::Window w, std::string& paste)
{
    if (e.type != SelectionNotify && e.type != SelectionRequest && e.type != SelectionClear) return false;
    Display* d = e.xany.display;
    Atom clip = XInternAtom(d, "CLIPBOARD", False), utf = XInternAtom(d, "UTF8_STRING", False);
    if (e.type == SelectionClear && e.xselectionclear.window == w && e.xselectionclear.selection == clip)
    {
        data.clear();
        return true;
    }
    if (e.type == SelectionRequest && e.xselectionrequest.owner == w && e.xselectionrequest.selection == clip)
    {
        const auto& r = e.xselectionrequest;
        XEvent answer{};
        auto& a = answer.xselection;
        a.type = SelectionNotify;
        a.display = d;
        a.requestor = r.requestor;
        a.selection = clip;
        a.target = r.target;
        a.time = r.time;
        a.property = r.property ? r.property : r.target;
        Atom targets[] = {XInternAtom(d, "TARGETS", False), utf};
        if (a.target == targets[0])
            XChangeProperty(d, a.requestor, a.property, XA_ATOM, 32, PropModeReplace,
                            reinterpret_cast<unsigned char*>(targets), 2);
        else if (a.target == utf)
            XChangeProperty(d, a.requestor, a.property, utf, 8, PropModeReplace,
                            reinterpret_cast<const unsigned char*>(data.data()), data.size());
        else
            a.property = None;
        XSendEvent(d, a.requestor, False, 0, &answer);
        return true;
    }
    if (e.type != SelectionNotify || e.xselection.requestor != w || e.xselection.selection != clip) return false;
    Atom property = XInternAtom(d, "KOHIKO_EDIT", False), actual;
    int format = 0;
    unsigned long size = 0, rest = 0;
    unsigned char* raw = nullptr;
    if (pending && e.xselection.property == property && e.xselection.target == utf &&
        XGetWindowProperty(d, w, property, 0, 16384, True, utf, &actual, &format, &size, &rest, &raw) == Success &&
        actual == utf && format == 8 && !rest && size && raw)
        paste.assign(reinterpret_cast<char*>(raw), size);
    if (raw) XFree(raw);
    pending = false;
    return true;
}

EditKey EditKey::Lookup(XIC ic, XKeyEvent event)
{
    char buf[256];
    KeySym sym = NoSymbol;
    Status status = 0;
    int n = ic ? Xutf8LookupString(ic, &event, buf, sizeof(buf), &sym, &status)
               : XLookupString(&event, buf, sizeof(buf), &sym, nullptr);
    if (event.state & ControlMask)
    {
        KeySym base = XkbKeycodeToKeysym(event.display, event.keycode, 0, 0);
        if (base >= XK_a && base <= XK_z) sym = base;
    }
    return {sym, n > 0 && n <= int(sizeof(buf)) && status != XBufferOverflow ? std::string(buf, n) : ""};
}

void TextEdit::Reset(size_t offset)
{
    caret = anchor = offset;
    scroll = 0;
    undo.clear();
    redo.clear();
}

bool TextEdit::Insert(std::string& value, const std::string& raw, bool secret)
{
    if (raw.size() > 65536 || !g_utf8_validate(raw.data(), raw.size(), nullptr)) return false;
    std::string text;
    for (unsigned char c : raw)
        if ((c >= 32 && c != 127) || (multiline && (c == '\n' || c == '\t'))) text += char(c);
    if (text.empty() && (!raw.empty() || anchor == caret)) return false;
    size_t a = std::min(caret, anchor), b = std::max(caret, anchor);
    if (b > value.size() || (!multiline && value.size() - (b - a) + text.size() > 65536)) return false;
    if (!secret)
    {
        size_t budget = value.size();
        for (auto& entry : undo)
            budget += entry.value.size();
        while (!undo.empty() && (undo.size() >= 48 || budget > 4 * 1024 * 1024))
        {
            budget -= undo.front().value.size();
            undo.erase(undo.begin());
        }
        if (value.size() <= 4 * 1024 * 1024) undo.push_back({value, caret, anchor});
        redo.clear();
    }
    value.replace(a, b - a, text);
    caret = anchor = a + text.size();
    return true;
}

bool TextEdit::Key(std::string& value, const EditKey& key, const XKeyEvent& e, EditClipboard& clip, bool secret)
{
    if (std::max(caret, anchor) > value.size()) Reset(value.size());
    bool ctrl = e.state & ControlMask, shift = e.state & ShiftMask;
    auto k = key.sym;
    if (ctrl)
    {
        if (k == XK_a)
        {
            anchor = 0;
            caret = value.size();
            return false;
        }
        if (k == XK_c || k == XK_x)
        {
            if (secret || anchor == caret) return false;
            auto [a, b] = std::minmax(anchor, caret);
            clip.Copy(e.display, e.window, value.substr(a, b - a));
            return k == XK_x && Insert(value, "");
        }
        if (k == XK_v)
        {
            clip.Request(e.display, e.window);
            return false;
        }
        if ((k == XK_z || k == XK_y) && !secret)
        {
            bool forward = shift || k == XK_y;
            auto& from = forward ? redo : undo;
            if (from.empty()) return false;
            (forward ? undo : redo).push_back({value, caret, anchor});
            auto entry = std::move(from.back());
            from.pop_back();
            value = std::move(entry.value);
            caret = entry.caret;
            anchor = entry.anchor;
            return true;
        }
        if (k == XK_u)
        {
            anchor = 0;
            caret = value.size();
            return Insert(value, "", secret);
        }
    }
    auto word = [&](size_t i)
    {
        auto c = g_utf8_get_char(value.c_str() + i);
        return g_unichar_isalnum(c) || c == '_';
    };
    auto prev = [&](size_t i) { return PrevGraphemeBoundary(value, i); };
    auto next = [&](size_t i) { return NextGraphemeBoundary(value, i); };
    auto move = [&](bool left)
    {
        size_t p = caret;
        if (!ctrl) return left ? (p ? prev(p) : p) : (p < value.size() ? next(p) : p);
        if (left)
        {
            while (p && !word(prev(p)))
                p = prev(p);
            while (p && word(prev(p)))
                p = prev(p);
        }
        else
        {
            while (p < value.size() && word(p))
                p = next(p);
            while (p < value.size() && !word(p))
                p = next(p);
        }
        return p;
    };
    if (k == XK_BackSpace || k == XK_Delete)
    {
        if (caret == anchor) anchor = move(k == XK_BackSpace);
        return Insert(value, "", secret);
    }
    if (multiline && (k == XK_Return || k == XK_KP_Enter)) return Insert(value, "\n");
    if (multiline && !ctrl && (k == XK_Home || k == XK_End || k == XK_Up || k == XK_Down))
    {
        auto start = caret ? value.rfind('\n', caret - 1) + 1 : 0;
        auto stop = std::min(value.size(), value.find('\n', caret));
        if (k == XK_Home) caret = start;
        if (k == XK_End) caret = stop;
        if ((k == XK_Up && start) || (k == XK_Down && stop < value.size()))
        {
            auto dest = k == XK_Down ? stop + 1 : start > 1 ? value.rfind('\n', start - 2) + 1 : 0;
            for (size_t i = start; i < caret && dest < value.size() && value[dest] != '\n'; i = next(i))
                dest = next(dest);
            caret = dest;
        }
    }
    else if (k == XK_Home)
        caret = 0;
    else if (k == XK_End)
        caret = value.size();
    else if (k == XK_Left || k == XK_Right)
    {
        if (!shift && !ctrl && caret != anchor)
            caret = k == XK_Left ? std::min(caret, anchor) : std::max(caret, anchor);
        else
            caret = move(k == XK_Left);
    }
    else
        return !ctrl && !(e.state & (Mod1Mask | Mod4Mask)) && !key.text.empty() && Insert(value, key.text, secret);
    if (!shift) anchor = caret;
    return false;
}

void TextEdit::PointAt(const std::string& value, Font& font, int x, bool extend)
{
    size_t p = 0;
    int left = -scroll;
    while (p < value.size())
    {
        size_t end = NextGraphemeBoundary(value, p);
        int width = font.TextWidth(value.substr(p, end - p));
        if (x < left + width / 2) break;
        left += width;
        p = end;
    }
    caret = p;
    if (!extend) anchor = p;
}

TextEdit::Layout TextEdit::Measure(const std::string& value, Font& font, int start, int width)
{
    int advance = font.TextWidth(value.substr(0, caret));
    scroll = std::clamp(scroll, std::max(0, advance - std::max(1, width - 2)), advance);
    int cursor = start - scroll + advance;
    int other = anchor == caret ? cursor : start - scroll + font.TextWidth(value.substr(0, anchor));
    return {start - scroll, cursor, std::min(cursor, other), std::max(cursor, other)};
}
}
