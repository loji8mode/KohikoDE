#include "Applications.h"
#include "OperationWorker.h"
#include "NativeDialogs.h"
#include "UiWindow.h"
#include <X11/keysym.h>
#include <algorithm>
#include <clocale>
#include <filesystem>
#include <stdexcept>

namespace Kohiko
{
using namespace Applications;
namespace
{
struct Choices final : Widget
{
    std::vector<Handler> handlers;
    int selected = 0, first = 0;
    std::string title, type, message, current;
    bool busy = true;
    std::string defaultLabel;
    Button *once, *always, *cancel;
    int Rows() const { return std::max(1, (bounds.height - 136) / 40); }
    void Select(int n)
    {
        if (busy || handlers.empty()) return;
        selected = std::clamp(n, 0, int(handlers.size()) - 1);
        first = std::clamp(first, std::max(0, selected - Rows() + 1), selected);
    }
    bool WantsInput() const override { return true; }
    bool WantsScroll() const override { return true; }
    void OnScroll(Point, int delta) override { Select(selected - delta); }
    void OnPress(Point p) override
    {
        int row = (p.y - 59) / 40;
        if (p.y >= 59 && row < Rows() && row + first < int(handlers.size())) Select(row + first);
    }
    void Draw(UiWindow& w) override
    {
        const auto& t = w.Theme();
        int width = bounds.width, bottom = bounds.height - 48;
        cancel->bounds = {14, bottom, 102, 32};
        always->bounds = {width - 238, bottom, 105, 32};
        once->bounds = {width - 132, bottom, 118, 32};
        once->enabled = always->enabled = !busy && !handlers.empty();
        w.FillRoundedRect({15, 9, 39, 39}, t.surfaceActive, 8);
        w.DrawIcon({24, 18, 21, 21}, "text-x-generic");
        w.DrawStyled({65, 4, width - 81, 32}, title, t.foreground, UiWindow::TextStyle::Title);
        w.DrawStyled({65, 34, width - 81, 16}, type, t.muted, UiWindow::TextStyle::Secondary);
        Select(selected);
        for (int i = first; i < int(handlers.size()) && i < first + Rows(); i++)
        {
            auto& h = handlers[i];
            int y = 59 + (i - first) * 40;
            bool active = i == selected;
            w.FillRoundedRect({14, y, width - 28, 37}, active ? t.surfaceActive : t.surface, 6);
            if (active) w.FillRect({14, y + 5, 3, 27}, t.accent);
            w.DrawIcon({25, y + 6, 24, 24}, h.icon.empty() ? "application-x-executable" : h.icon, true);
            w.DrawTextClipped({62, y, width - 164, 37}, h.name, t.foreground, Label::Align::Left);
            if (h.id == current)
            {
                w.FillRoundedRect({width - 112, y + 8, 65, 21}, t.surfaceHover, 6);
                w.DrawTextClipped({width - 112, y + 8, 65, 21}, defaultLabel, t.accent, Label::Align::Center);
            }
            if (active) w.DrawIcon({width - 38, y + 11, 15, 15}, "emblem-ok");
        }
        if (int(handlers.size()) > Rows())
            w.FillRect({width - 9, 59 + 40 * Rows() * first / int(handlers.size()), 3,
                        std::max(4, 40 * Rows() * Rows() / int(handlers.size()))},
                       t.muted);
        w.DrawTextClipped({16, bottom - 28, width - 32, 24}, message, busy ? t.muted : t.danger,
                          Label::Align::Left);
        w.FillRect({0, bottom - 4, width, 52}, t.surface);
        DrawChildren(w);
    }
};
}
int OpenWithDialog(const std::string& input)
{
    auto locale = std::setlocale(LC_MESSAGES, nullptr);
    bool uk = locale && std::string(locale).starts_with("uk");
    UiWindow window;
    if (!window.Create(uk ? "Відкрити за допомогою" : "Open With", "kohiko-open-with", 490, 327))
        throw std::runtime_error("Cannot open display");
    auto root = std::make_unique<Choices>();
    auto view = root.get();
    view->defaultLabel = uk ? "Типова" : "Default";
    view->title = std::filesystem::path(input).filename().string();
    if (view->title.empty()) view->title = input;
    auto button = [&](std::string label, bool primary = false)
    {
        auto b = std::make_unique<Button>();
        b->label = std::move(label);
        b->primary = primary;
        return static_cast<Button*>(view->AddChild(std::move(b)));
    };
    view->cancel = button(uk ? "Скасувати" : "Cancel");
    view->once = button(uk ? "Лише раз" : "Just Once", true);
    view->always = button(uk ? "Завжди" : "Always");
    window.SetRoot(std::move(root));
    struct Data
    {
        Target target;
        std::vector<Handler> handlers;
        std::string current;
    };
    auto data = std::make_shared<Data>();
    OperationWorker worker;
    window.WatchFd(worker.Fd(), [&] { worker.Dispatch(); });
    view->message = uk ? "Пошук програм…" : "Finding applications…";
    auto complete = [&](const OperationResult& result)
    {
        view->busy = false;
        view->message = result.message;
        window.RequestRedraw();
    };
    worker.Submit(
        "discover",
        [data, input]
        {
            try
            {
                data->target = Identify(input);
                data->handlers = Compatible(AppIndex::Catalog(true, false), data->target.type);
                data->current = Default(data->target.type);
                return OperationResult{true, {}};
            }
            catch (const std::exception& e)
            {
                return OperationResult::Failure(e.what());
            }
        },
        [&](const OperationResult& result)
        {
            complete(result);
            if (!result.ok) return;
            view->handlers = std::move(data->handlers);
            view->current = data->current;
            view->type = data->target.type;

            if (view->handlers.empty())
                view->message = uk ? "Немає сумісних програм" : "No compatible applications installed";
            for (int i = 0; i < int(view->handlers.size()); i++)
                if (view->handlers[i].id == view->current) view->Select(i);
        });
    auto open = [&](bool remember)
    {
        if (view->busy || view->handlers.empty()) return;
        view->busy = true;
        view->cancel->enabled = false;
        view->message = uk ? "Відкриття…" : "Opening…";
        auto id = view->handlers[view->selected].id;
        worker.Submit(
            "open",
            [data, id, remember]
            {
                try
                {
                    Open({data->target}, id, remember);
                    return OperationResult{true, {}};
                }
                catch (const std::exception& e)
                {
                    return OperationResult::Failure(e.what());
                }
            },
            [&](const OperationResult& result)
            {
                view->cancel->enabled = true;
                complete(result);
                if (result.ok) window.Quit();
            });
    };
    view->once->onClick = [&] { open(false); };
    view->always->onClick = [&] { open(true); };
    view->cancel->onClick = [&] { window.Quit(); };
    window.SetEventHandler(
        [&](XEvent& e)
        {
            if (e.type != KeyPress) return;
            auto key = XLookupKeysym(&e.xkey, 0);
            if (key == XK_Escape && view->cancel->enabled) window.Quit();
            if (key == XK_Down || key == XK_Up) view->Select(view->selected + (key == XK_Down ? 1 : -1));
            if (key == XK_Home || key == XK_End) view->Select(key == XK_Home ? 0 : int(view->handlers.size()) - 1);
            if ((key == XK_Return || key == XK_KP_Enter) && !window.KeyboardFocus()) open(false);
            window.RequestRedraw();
        });
    window.Run();
    return 0;
}
}
