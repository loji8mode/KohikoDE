#include "ShortcutEditor.h"

#include "KeyCombo.h"
#include "UiWindow.h"

#include <X11/XKBlib.h>
#include <X11/keysym.h>
#include <X11/Xutil.h>
#include <algorithm>
#include <array>
#include <set>

namespace Kohiko
{
namespace
{
struct Modifier { unsigned mask; const char* label; const char* value; };
constexpr std::array<Modifier, 4> modifiers{{
    {Mod4Mask, "Super", "SUPER"}, {ControlMask, "Ctrl", "CTRL"},
    {Mod1Mask, "Alt", "ALT"}, {ShiftMask, "Shift", "SHIFT"}}};

const std::array<SettingsChoice, 5> buttons{{
    {"BTN1", "Left button", {}, {}, {}}, {"BTN2", "Middle button", {}, {}, {}},
    {"BTN3", "Right button", {}, {}, {}}, {"BTN4", "Scroll up", {}, {}, {}},
    {"BTN5", "Scroll down", {}, {}, {}}}};

std::string KeyLabel(const std::string& token, bool mouse)
{
    if (token.empty()) return mouse ? "Choose a mouse button" : "Choose a key";
    if (mouse)
    {
        const auto button = ResolveBindingButton(token);
        return button > 0 && button <= buttons.size() ? buttons[button - 1].title : token;
    }
    switch (ResolveBindingKeysym(token))
    {
        case XK_Return: return "Enter";
        case XK_space: return "Space";
        case XK_Escape: return "Escape";
        case XK_Prior: return "Page Up";
        case XK_Next: return "Page Down";
        case XK_KP_Enter: return "Keypad Enter";
        case XK_BackSpace: return "Backspace";
        default: break;
    }
    if (token.size() == 1 && token.front() >= 'a' && token.front() <= 'z')
        return std::string(1, static_cast<char>(token.front() - 'a' + 'A'));
    return token;
}

std::string Serialize(unsigned mask, const std::string& token)
{
    if (token.empty()) return {};
    std::string result;
    for (auto modifier : modifiers)
        if (mask & modifier.mask) result += std::string(modifier.value) + '+';
    return result + token;
}

std::vector<SettingsChoice> Keys(Display* display)
{
    int first, last, stride;
    XDisplayKeycodes(display, &first, &last);
    auto* table = XGetKeyboardMapping(display, first, last - first + 1, &stride);
    if (!table) return {};
    std::vector<SettingsChoice> result;
    std::set<KeySym> seen;
    for (int i = 0; i < (last - first + 1) * stride; ++i)
    {
        const auto key = table[i];
        if (key == NoSymbol || IsModifierKey(key) || !seen.insert(key).second) continue;
        const char* name = XKeysymToString(key);
        if (name) result.push_back({name, KeyLabel(name, false), {}, {}, {}});
    }
    XFree(table);
    std::sort(result.begin(), result.end(), [](const auto& a, const auto& b) { return a.title < b.title; });
    return result;
}

Button& AddButton(Widget& panel, const std::string& title, bool primary, std::function<void()> callback)
{
    auto button = std::make_unique<Button>();
    button->label = title;
    button->primary = primary;
    button->onClick = std::move(callback);
    return *static_cast<Button*>(panel.AddChild(std::move(button)));
}

std::optional<std::string> RecordShortcut(Display* display, Window parent, EditClipboard& clip)
{
    UiWindow window;
    if (!window.Create("Record shortcut", "kohiko-shortcut-record", 450, 156, parent, display)) return {};
    XWindowAttributes attributes{};
    if (!XGetWindowAttributes(display, window.GetWindow(), &attributes)) return {};
    XSelectInput(display, window.GetWindow(), attributes.your_event_mask | KeyReleaseMask);
    struct Grab
    {
        Display* display;
        bool held = false;
        ~Grab()
        {
            if (held)
            {
                XUngrabKeyboard(display, CurrentTime);
                XFlush(display);
            }
        }
    } grab{display};

    auto panel = std::make_unique<Widget>();
    auto prompt = std::make_unique<Label>();
    prompt->bounds = {18, 20, 414, 38};
    prompt->role = Label::Role::Heading;
    prompt->text = "Press a shortcut";
    auto* status = static_cast<Label*>(panel->AddChild(std::move(prompt)));
    auto help = std::make_unique<Label>();
    help->bounds = {18, 58, 414, 29};
    help->text = "Hold any modifiers, then press the main key.";
    panel->AddChild(std::move(help));
    auto& cancel = AddButton(*panel, "Cancel", false, [&] { window.Quit(); });
    cancel.bounds = {333, 106, 99, 31};
    window.SetRoot(std::move(panel));
    std::optional<std::string> result;
    std::string pending;
    unsigned captured = 0;
    auto acquire = [&]
    {
        window.RaiseAndFocus();
        grab.held = XGrabKeyboard(display, window.GetWindow(), False, GrabModeAsync, GrabModeAsync,
                                 CurrentTime) == GrabSuccess;
        if (!grab.held)
        {
            status->text = "Keyboard is unavailable for recording";
            window.RequestRedraw();
        }
    };
    if (attributes.map_state == IsViewable) acquire();
    window.SetEventHandler([&](XEvent& e)
    {
        if (e.type == MapNotify && !grab.held) acquire();
        else if (e.type == UnmapNotify || e.type == DestroyNotify ||
                 (e.type == FocusOut && grab.held &&
                  (e.xfocus.mode == NotifyNormal || e.xfocus.mode == NotifyWhileGrabbed)))
            window.Quit();
        else if (e.type == KeyPress)
        {
            const auto key = XkbKeycodeToKeysym(display, e.xkey.keycode, 0, 0);
            if (key == XK_Escape) { window.Quit(); return; }
            if (!grab.held || captured || key == NoSymbol || IsModifierKey(key)) return;
            if (const char* name = XKeysymToString(key))
            {
                pending = Serialize(e.xkey.state, name);
                captured = e.xkey.keycode;
                status->text = BindingLabel(pending);
                window.RequestRedraw();
            }
        }
        else if (e.type == KeyRelease && captured && captured == e.xkey.keycode)
        {
            result = pending;
            window.Quit();
        }
    });
    window.RunModal(parent, clip);
    return result;
}

struct ShortcutPanel : Widget
{
    std::string title;
    ParsedCombo combo;
    bool mouse = false;
    SettingsTextDetails conflict;
    std::string applyError;
    std::array<Button*, modifiers.size()> switches{};
    Button* key = nullptr;
    Button* record = nullptr;
    Button* restore = nullptr;
    Button* clear = nullptr;
    Button* cancel = nullptr;
    Button* save = nullptr;

    std::string Value() const { return Serialize(combo.modifiers, combo.token); }

    void Draw(UiWindow& window) override
    {
        const auto& theme = window.Theme();
        const int width = bounds.width, height = bounds.height;
        const int right = width - 214;
        window.DrawStyled({18, 5, width - 36, 42}, title, theme.foreground, UiWindow::TextStyle::Heading);
        window.DrawStyled({18, 56, right - 32, 22}, "Modifiers", theme.muted, UiWindow::TextStyle::Secondary);
        window.DrawStyled({right, 56, 196, 22}, mouse ? "Mouse button" : "Main key",
                          theme.muted, UiWindow::TextStyle::Secondary);
        const int step = (right - 25) / static_cast<int>(modifiers.size());
        for (std::size_t i = 0; i < modifiers.size(); ++i)
        {
            switches[i]->bounds = {18 + static_cast<int>(i) * step, 83, step - 4, 31};
            switches[i]->primary = combo.modifiers & modifiers[i].mask;
        }
        key->bounds = {right, 83, 196, 31};
        key->label = KeyLabel(combo.token, mouse);
        if (record) record->bounds = {right, 123, 196, 31};
        restore->bounds = {18, 123, 137, 31};
        clear->bounds = {162, 123, 82, 31};
        const auto error = !combo.token.empty() && conflict ? conflict(Value()) : std::string{};
        const auto displayError = !error.empty() ? error : applyError;
        const auto status = displayError.empty()
            ? (combo.token.empty() ? "No shortcut assigned" : BindingLabel(Value(), mouse))
            : displayError;
        window.DrawTextClipped({18, 165, width - 36, 34}, status,
                               displayError.empty() ? theme.muted : theme.danger, Label::Align::Left);
        save->enabled = error.empty();
        cancel->bounds = {width - 207, height - 41, 86, 31};
        save->bounds = {width - 113, height - 41, 95, 31};
        DrawChildren(window);
    }
};
}

std::string BindingLabel(const std::string& text, bool mouse)
{
    const auto combo = ParseCombo(text);
    if (!combo.valid) return "Unassigned";
    std::string result;
    for (auto modifier : modifiers)
        if (combo.modifiers & modifier.mask) result += std::string(modifier.label) + " + ";
    return result + KeyLabel(combo.token, mouse);
}

std::optional<std::string> EditShortcut(
    Display* display, Window parent, EditClipboard& clip, const std::string& title, const std::string& combo,
    const std::string& defaultCombo, bool mouse, SettingsTextDetails conflict,
    SettingsTextDetails onApply)
{
    UiWindow window;
    if (!window.Create("Edit shortcut", "kohiko-shortcut-editor", 552, 247, parent, display)) return {};
    auto panel = std::make_unique<ShortcutPanel>();
    auto* editor = panel.get();
    editor->title = title;
    editor->combo = ParseCombo(combo);
    editor->mouse = mouse;
    editor->conflict = std::move(conflict);
    for (std::size_t i = 0; i < modifiers.size(); ++i)
        editor->switches[i] = &AddButton(*editor, modifiers[i].label, false,
            [editor, i] { editor->combo.modifiers ^= modifiers[i].mask; editor->applyError.clear(); });
    editor->key = &AddButton(*editor, "", false, [&]
    {
        auto keys = mouse ? std::vector<SettingsChoice>(buttons.begin(), buttons.end()) : Keys(display);
        if (auto value = PickSettingsChoice(display, window.GetWindow(), clip, mouse ? "Mouse button" : "Main key",
                                            std::move(keys), editor->combo.token))
        {
            editor->combo.token = *value;
            editor->applyError.clear();
        }
    });
    if (!mouse)
        editor->record = &AddButton(*editor, "Record shortcut", false, [&]
        {
            if (auto value = RecordShortcut(display, window.GetWindow(), clip))
            {
                editor->combo = ParseCombo(*value);
                editor->applyError.clear();
            }
        });
    editor->restore = &AddButton(*editor, "Restore default", false, [&] { editor->combo = ParseCombo(defaultCombo); editor->applyError.clear(); });
    editor->clear = &AddButton(*editor, "Clear", false, [&] { editor->combo = {}; editor->applyError.clear(); });

    std::optional<std::string> result;
    editor->cancel = &AddButton(*editor, "Cancel", false, [&] { window.Quit(); });
    editor->save = &AddButton(*editor, "Apply", true, [&]
    {
        auto value = editor->Value();
        if (!value.empty() && editor->conflict)
        {
            if (auto err = editor->conflict(value); !err.empty())
            {
                editor->applyError = std::move(err);
                window.RequestRedraw();
                return;
            }
        }
        if (onApply)
        {
            if (auto err = onApply(value); !err.empty())
            {
                editor->applyError = std::move(err);
                window.RequestRedraw();
                return;
            }
        }
        result = value;
        window.Quit();
    });
    window.SetRoot(std::move(panel));
    window.SetEventHandler([&](XEvent& e)
    {
        if (e.type == KeyPress && XLookupKeysym(&e.xkey, 0) == XK_Escape) window.Quit();
    });
    window.RunModal(parent, clip);
    return result;
}
}
