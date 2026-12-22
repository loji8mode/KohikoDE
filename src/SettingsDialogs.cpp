#include "OperationWorker.h"
#include "SettingsDialogs.h"
#include "UiWindow.h"
#include "Utils.h"

#include <X11/keysym.h>
#include <algorithm>
#include <glib.h>
#include <sys/timerfd.h>
#include <unistd.h>

namespace Kohiko
{
namespace
{
constexpr int rowHeight = 42;

std::string Fold(const std::string& text)
{
    auto* value = g_utf8_casefold(text.c_str(), static_cast<gssize>(text.size()));
    std::string folded = value ? value : text;
    g_free(value);
    return folded;
}

Button& AddButton(Widget& parent, const std::string& label, bool primary, std::function<void()> action)
{
    auto button = std::make_unique<Button>();
    button->label = label;
    button->primary = primary;
    button->onClick = std::move(action);
    return *static_cast<Button*>(parent.AddChild(std::move(button)));
}

struct ClockUpdates
{
    int fd = -1;

    explicit ClockUpdates(UiWindow& window, bool enabled)
    {
        if (!enabled) return;
        fd = timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC | TFD_NONBLOCK);
        if (fd < 0) return;
        const itimerspec interval{{1, 0}, {1, 0}};
        if (timerfd_settime(fd, 0, &interval, nullptr) != 0)
        {
            close(fd);
            fd = -1;
            return;
        }
        window.WatchFd(fd, [this, &window]
        {
            uint64_t expirations;
            if (read(fd, &expirations, sizeof(expirations)) > 0) window.RequestRedraw();
        });
    }

    ~ClockUpdates() { if (fd >= 0) close(fd); }
};

struct ChoiceList : Widget
{
    std::string title;
    std::vector<SettingsChoice> choices;
    std::vector<std::string> searchTerms;
    std::vector<int> matches;
    TextField* search = nullptr;
    Button* cancel = nullptr;
    Button* apply = nullptr;
    int selected = -1, first = 0;
    bool loading = false, clock = false;
    Point pointer{-1, -1};
    std::string error;

    int Top() const { return search ? 94 : 53; }
    int Rows() const { return std::max(1, (bounds.height - Top() - 49) / rowHeight); }
    bool WantsInput() const override { return true; }
    bool WantsScroll() const override { return true; }

    void Filter(const std::string& query, const std::string* current = nullptr)
    {
        const auto terms = Utils::SplitWhitespace(Fold(query));
        matches.clear();
        for (int i = 0; i < static_cast<int>(choices.size()); ++i)
            if (std::all_of(terms.begin(), terms.end(),
                [&](const auto& term) { return searchTerms[i].find(term) != std::string::npos; }))
                matches.push_back(i);
        selected = matches.empty() ? -1 : 0;
        if (current)
        {
            auto match = std::find_if(matches.begin(), matches.end(),
                [&](int item) { return choices[item].value == *current; });
            if (match != matches.end()) selected = static_cast<int>(match - matches.begin());
        }
        first = std::max(0, selected - Rows() + 1);
    }

    void SetChoices(std::vector<SettingsChoice> rows, const std::string& current)
    {
        choices = std::move(rows);
        searchTerms.clear();
        searchTerms.reserve(choices.size());
        for (const auto& item : choices)
            searchTerms.push_back(Fold(item.title + " " + item.details + " " + item.keywords + " " + item.value));
        Filter(search ? search->text : "", &current);
    }

    const SettingsChoice* Selected() const { return selected >= 0 ? &choices[matches[selected]] : nullptr; }

    void Step(int delta)
    {
        if (matches.empty()) return;
        selected = std::clamp(selected + delta, 0, static_cast<int>(matches.size()) - 1);
        first = std::clamp(first, std::max(0, selected - Rows() + 1), selected);
    }

    void OnScroll(Point, int delta) override
    {
        first = std::clamp(first - delta, 0, std::max(0, static_cast<int>(matches.size()) - Rows()));
    }

    void OnRelease(Point p) override
    {
        if (p.y < Top() || p.y >= Top() + Rows() * rowHeight) return;
        const int index = first + (p.y - Top()) / rowHeight;
        if (index < static_cast<int>(matches.size())) selected = index;
    }

    void OnMotion(Point p, bool) override { pointer = p; }

    void Draw(UiWindow& window) override
    {
        const auto& theme = window.Theme();
        const int width = bounds.width, height = bounds.height;
        first = std::clamp(first, 0, std::max(0, static_cast<int>(matches.size()) - Rows()));
        window.DrawStyled({18, 4, width - 36, 44}, title, theme.foreground, UiWindow::TextStyle::Heading);
        if (search) search->bounds = {18, 49, width - 36, 33};
        cancel->bounds = {width - 204, height - 40, 83, 30};
        apply->bounds = {width - 112, height - 40, 94, 30};
        apply->enabled = Selected() != nullptr && !loading;
        if (matches.empty())
            window.DrawStyled({18, Top(), width - 36, rowHeight},
                loading ? "Loading…" : error.empty() ? "No matching entries" : error,
                error.empty() ? theme.muted : theme.danger, UiWindow::TextStyle::Secondary);
        for (int i = first; i < static_cast<int>(matches.size()) && i < first + Rows(); ++i)
        {
            const auto& item = choices[matches[i]];
            const Rect row{18, Top() + (i - first) * rowHeight, width - 36, rowHeight - 4};
            window.FillRoundedRect(row, i == selected ? theme.surfaceActive
                : row.Contains(pointer) ? theme.surfaceHover : theme.surface, 7);
            const bool icon = !item.icon.empty();
            if (icon) window.DrawIcon({row.x + 9, row.y + 8, 22, 22}, item.icon, item.applicationIcon);
            const int left = row.x + (icon ? 40 : 10);
            const auto label = clock && !item.value.empty() ? FormatSettingsTime(item.value) : item.title;
            window.DrawTextClipped({left, row.y, row.Right() - left - 31, item.details.empty() ? row.height : 20},
                                   label, theme.foreground, Label::Align::Left);
            if (!item.details.empty())
                window.DrawTextClipped({left, row.y + 20, row.Right() - left - 31, 16},
                                       item.details, theme.muted, Label::Align::Left);
            if (i == selected) window.DrawIcon({row.Right() - 23, row.y + 11, 15, 15}, "emblem-ok");
        }
        DrawChildren(window);
    }
};

struct TextPanel : Widget
{
    std::string title, help;
    SettingsTextDetails errorFor, previewFor;
    TextField* field = nullptr;
    Button* cancel = nullptr;
    Button* apply = nullptr;

    void Draw(UiWindow& window) override
    {
        const auto& theme = window.Theme();
        int width = bounds.width;
        field->bounds = {18, 58, width - 36, 34};
        cancel->bounds = {width - 204, bounds.height - 42, 83, 30};
        apply->bounds = {width - 112, bounds.height - 42, 94, 30};
        window.DrawStyled({18, 5, width - 36, 44}, title, theme.foreground, UiWindow::TextStyle::Heading);
        auto error = errorFor ? errorFor(field->text) : std::string{};
        apply->enabled = error.empty();
        window.DrawStyled({18, 102, width - 36, 30}, error.empty() && previewFor ? previewFor(field->text) : error,
                          error.empty() ? theme.accent : theme.danger, UiWindow::TextStyle::Body);
        auto split = help.find('\n');
        window.DrawStyled({18, 137, width - 36, 23}, help.substr(0, split), theme.muted, UiWindow::TextStyle::Secondary);
        if (split != std::string::npos)
            window.DrawStyled({18, 163, width - 36, 23}, help.substr(split + 1), theme.muted, UiWindow::TextStyle::Secondary);
        DrawChildren(window);
    }
};
}

std::optional<std::string> PickSettingsChoice(
    Display* display, Window parent, EditClipboard& clip, const std::string& title,
    std::vector<SettingsChoice> items, const std::string& selected, LoadSettingsChoices load, bool clockPreview)
{
    UiWindow window;
    const bool searchable = load || items.size() > 7;
    const int height = searchable ? 444 : std::max(231, 105 + rowHeight * static_cast<int>(items.size()));
    if (!window.Create(title, "kohiko-settings-picker", 520, height, parent, display)) return {};
    auto panel = std::make_unique<ChoiceList>();
    auto* list = panel.get();
    list->title = title;
    list->clock = clockPreview;
    if (searchable)
    {
        auto search = std::make_unique<TextField>();
        search->placeholder = "Search";
        search->iconName = "edit-find";
        search->onChange = [list](const std::string& value) { list->Filter(value); };
        list->search = static_cast<TextField*>(list->AddChild(std::move(search)));
    }
    std::optional<std::string> result;
    auto accept = [&]
    {
        if (const auto* item = list->Selected(); item && !list->loading)
        {
            result = item->value;
            window.Quit();
        }
    };
    list->cancel = &AddButton(*list, "Cancel", false, [&] { window.Quit(); });
    list->apply = &AddButton(*list, "Select", true, accept);
    list->SetChoices(std::move(items), selected);
    window.SetRoot(std::move(panel));
    if (list->search) window.SetFocus(list->search);

    OperationWorker worker;
    if (load)
    {
        auto discovered = std::make_shared<std::vector<SettingsChoice>>();
        list->loading = worker.Fd() >= 0 && worker.Submit("choices",
            [load = std::move(load), discovered]
            {
                *discovered = load();
                return OperationResult{true, {}};
            },
            [&, discovered](const OperationResult& result)
            {
                list->loading = false;
                if (result.ok) list->SetChoices(std::move(*discovered), selected);
                else list->error = "Could not load choices";
                window.RequestRedraw();
            });
        if (list->loading) window.WatchFd(worker.Fd(), [&] { worker.Dispatch(); });
    }

    ClockUpdates clock(window, clockPreview);
    window.SetEventHandler([&](XEvent& event)
    {
        if (event.type != KeyPress) return;
        const auto key = XLookupKeysym(&event.xkey, 0);
        if (key == XK_Escape) window.Quit();
        else if ((key == XK_Return || key == XK_KP_Enter) &&
                 (!window.KeyboardFocus() || (list->search && list->search->focused))) accept();
        else if (key == XK_Down || key == XK_Up || key == XK_Page_Down || key == XK_Page_Up)
        {
            list->Step(key == XK_Down ? 1 : key == XK_Up ? -1 : key == XK_Page_Down ? list->Rows() : -list->Rows());
            window.RequestRedraw();
        }
    });
    window.RunModal(parent, clip);
    return result;
}

std::optional<std::string> EditSettingsText(
    Display* display, Window parent, EditClipboard& clip, const std::string& title,
    const std::string& initial, const std::string& help, SettingsTextDetails error, SettingsTextDetails preview)
{
    UiWindow window;
    if (!window.Create(title, "kohiko-settings-text", 520, 240, parent, display)) return {};
    auto panel = std::make_unique<TextPanel>();
    auto* editor = panel.get();
    editor->title = title;
    editor->help = help;
    editor->errorFor = std::move(error);
    editor->previewFor = std::move(preview);
    auto field = std::make_unique<TextField>();
    field->text = initial;
    field->editor.caret = initial.size();
    editor->field = static_cast<TextField*>(editor->AddChild(std::move(field)));
    std::optional<std::string> result;
    auto accept = [&]
    {
        if (editor->errorFor && !editor->errorFor(editor->field->text).empty()) return;
        result = editor->field->text;
        window.Quit();
    };
    editor->cancel = &AddButton(*editor, "Cancel", false, [&] { window.Quit(); });
    editor->apply = &AddButton(*editor, "Apply", true, accept);
    window.SetRoot(std::move(panel));
    window.SetFocus(editor->field);
    ClockUpdates clock(window, static_cast<bool>(editor->previewFor));
    window.SetEventHandler([&](XEvent& e)
    {
        if (e.type != KeyPress) return;
        const auto key = XLookupKeysym(&e.xkey, 0);
        if (key == XK_Escape) window.Quit();
        else if ((key == XK_Return || key == XK_KP_Enter) &&
                 (!window.KeyboardFocus() || editor->field->focused)) accept();
    });
    window.RunModal(parent, clip);
    return result;
}
}
