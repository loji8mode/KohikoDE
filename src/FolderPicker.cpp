#include "OperationWorker.h"
#include "NativeDialogs.h"
#include "SearchPaths.h"
#include "UiWindow.h"

#include <X11/keysym.h>
#include <algorithm>
#include <filesystem>
#include <glib.h>
#include <unistd.h>

namespace Kohiko
{
namespace fs = std::filesystem;
namespace
{
constexpr int kRow = 36;

struct FolderList : Widget
{
    Button *up = nullptr, *accept = nullptr, *cancel = nullptr;
    TextField* path = nullptr;
    std::vector<fs::path> locations, items;
    fs::path current, selected;
    int focus = -1, first = 0;
    bool loading = false, valid = false;
    std::string status;
    std::function<void(fs::path)> navigate;

    bool WantsInput() const override { return true; }
    bool WantsScroll() const override { return true; }
    int Rows() const { return std::max(1, (bounds.height - 141) / kRow); }
    void Step(int amount)
    {
        if (items.empty()) return;
        focus = std::clamp(focus + amount, 0, int(items.size()) - 1);
        selected = items[focus];
        first = std::clamp(first, std::max(0, focus - Rows() + 1), focus);
    }
    void OnScroll(Point, int amount) override
    {
        first = std::clamp(first - amount, 0, std::max(0, int(items.size()) - Rows()));
    }
    void OnRelease(Point p) override
    {
        if (p.y < 99) return;
        int row = (p.y - 99) / kRow;
        if (p.x < 175)
        {
            if (row < int(locations.size())) navigate(locations[row]);
            return;
        }
        if (row < Rows() && row + first < int(items.size()))
        {
            const auto& entry = items[row + first];
            if (selected == entry || p.x >= bounds.width - 56)
                navigate(entry);
            else
            {
                focus = row + first;
                selected = entry;
            }
        }
    }
    void Draw(UiWindow& window) override
    {
        const auto& theme = window.Theme();
        const int width = bounds.width, height = bounds.height;
        up->bounds = {16, 50, 38, 33};
        path->bounds = {62, 50, width - 78, 33};
        cancel->bounds = {width - 225, height - 42, 84, 30};
        accept->bounds = {width - 132, height - 42, 115, 30};
        accept->enabled = valid && !loading;
        window.FillRect({0, 0, width, 41}, theme.surface);
        window.DrawIcon({18, 11, 19, 19}, "folder");
        window.DrawText(47, 26, "Select a folder", theme.foreground);
        window.FillRoundedRect({16, 99, 153, height - 152}, theme.surface, 8);
        for (int i = 0; i < int(locations.size()) && i < Rows(); ++i)
        {
            const auto& location = locations[i];
            int y = 99 + i * kRow;
            if (location == current) window.FillRoundedRect({20, y + 2, 145, 31}, theme.surfaceActive, 6);
            window.DrawIcon({29, y + 9, 18, 18}, i == 0 ? "user-home" : "drive-harddisk");
            window.DrawTextClipped({54, y, 104, kRow}, i == 0 ? "Home folder" : location.filename(),
                                   theme.foreground, Label::Align::Left);
        }
        if (!loading && valid && items.empty())
            window.DrawStyled({190, 105, width - 206, 33}, "No subfolders", theme.muted,
                              UiWindow::TextStyle::Secondary);
        for (int i = first; i < int(items.size()) && i < first + Rows(); ++i)
        {
            const bool picked = selected == items[i];
            int y = 99 + (i - first) * kRow;
            window.FillRoundedRect({182, y + 2, width - 198, 32},
                                   picked ? theme.surfaceActive : theme.surface, 6);
            window.DrawIcon({193, y + 9, 18, 18}, "folder");
            window.DrawTextClipped({220, y, width - 269, kRow}, items[i].filename(),
                                   theme.foreground, Label::Align::Left);
            window.DrawIcon({width - 43, y + 10, 16, 16}, picked ? "emblem-ok" : "go-next");
        }
        window.FillRect({0, height - 51, width, 51}, theme.surface);
        std::string message = loading ? "Reading folders…" : !status.empty() ? status
            : selected.empty() ? current.filename().string() : selected.filename().string();
        window.DrawTextClipped({16, height - 48, width - 253, 39}, message,
                               valid || loading ? theme.muted : theme.danger, Label::Align::Left);
        DrawChildren(window);
    }
};
}

std::optional<std::string> PickFolder(Display* display, ::Window parent, EditClipboard& clipboard,
                                      std::vector<std::string> volumes)
{
    UiWindow window;
    if (!window.Create("Select a folder", "kohiko-folder-picker", 608, 426, parent, display))
        return std::nullopt;
    const fs::path home = std::getenv("HOME") ? std::getenv("HOME") : "";
    auto list = std::make_unique<FolderList>();
    auto* view = list.get();
    view->locations.push_back(home);
    for (const auto& volume : volumes)
        if (volume != home) view->locations.emplace_back(volume);
    view->path = static_cast<TextField*>(view->AddChild(std::make_unique<TextField>()));
    view->path->iconName = "folder";
    auto button = [&](std::string label, bool primary)
    {
        auto child = std::make_unique<Button>();
        child->label = std::move(label);
        child->primary = primary;
        return static_cast<Button*>(view->AddChild(std::move(child)));
    };
    view->up = button("Up", false);
    view->cancel = button("Cancel", false);
    view->accept = button("Select Folder", true);
    window.SetRoot(std::move(list));

    std::optional<std::string> choice;
    OperationWorker worker;
    window.WatchFd(worker.Fd(), [&] { worker.Dispatch(); });
    view->navigate = [&](fs::path next)
    {
        if (view->loading) return;
        view->loading = true;
        view->status.clear();
        view->selected.clear();
        view->path->text = next.string();
        auto folders = std::make_shared<std::vector<fs::path>>();
        auto resolved = std::make_shared<fs::path>();
        if (!worker.Submit("directory", [next, folders, resolved]
        {
            std::error_code error;
            if (!SearchPaths::Allowed(next))
                return OperationResult::Failure("Choose an accessible local folder.");
            const Mounts mounts;
            if (!mounts.Local(next.lexically_normal()))
                return OperationResult::Failure("Choose a folder on a local drive.");
            auto canonical = fs::canonical(next, error);
            if (error || canonical != next.lexically_normal() || !mounts.Local(canonical) ||
                !SearchPaths::Allowed(canonical) || canonical.string().find(';') != std::string::npos)
                return OperationResult::Failure("The folder cannot be indexed.");
            fs::directory_iterator it(canonical, error), end;
            if (error) return OperationResult::Failure("Could not read this folder.");
            size_t inspected = 0;
            for (; it != end && !error && inspected < 12000; it.increment(error), ++inspected)
            {
                auto state = it->symlink_status(error);
                if (!error && fs::is_directory(state) && SearchPaths::Allowed(it->path()) && mounts.Local(it->path()) &&
                    g_utf8_validate(it->path().c_str(), -1, nullptr) &&
                    it->path().string().find(';') == std::string::npos &&
                    access(it->path().c_str(), R_OK | X_OK) == 0)
                    folders->push_back(it->path());
                if (folders->size() >= 2048) break;
                error.clear();
            }
            std::sort(folders->begin(), folders->end());
            *resolved = std::move(canonical);
            return OperationResult{true, inspected >= 12000 || folders->size() >= 2048
                ? "Results limited. Enter a path to open another folder." : ""};
        }, [&, folders, resolved](const OperationResult& result)
        {
            view->loading = false;
            view->status = result.message;
            view->valid = result.ok;
            if (result.ok)
            {
                view->current = *resolved;
                view->path->text = resolved->string();
                view->items = std::move(*folders);
                view->focus = -1;
                view->first = 0;
            }
            window.RequestRedraw();
        }))
        {
            view->loading = false;
            view->status = "Could not start the folder reader.";
        }
        window.RequestRedraw();
    };
    view->up->onClick = [view] { view->navigate(view->current.parent_path()); };
    view->cancel->onClick = [&] { window.Quit(); };
    view->accept->onClick = [&]
    {
        if (!view->valid || view->loading) return;
        choice = (view->selected.empty() ? view->current : view->selected).string();
        window.Quit();
    };

    window.SetEventHandler([&](XEvent& event)
    {
        if (event.type != KeyPress) return;
        const auto key = XLookupKeysym(&event.xkey, 0);
        if (key == XK_Escape) window.Quit();
        if ((key == XK_Return || key == XK_KP_Enter) && view->path->focused) { view->navigate(view->path->text); return; }
        if (window.KeyboardFocus() || view->loading) return;
        if (key == XK_Up || key == XK_Down || key == XK_Page_Up || key == XK_Page_Down)
            view->Step(key == XK_Up ? -1 : key == XK_Down ? 1 : key == XK_Page_Up ? -view->Rows() : view->Rows());
        else if (key == XK_Right && !view->selected.empty()) view->navigate(view->selected);
        else if (key == XK_Left || key == XK_BackSpace) view->up->onClick();
        else if (key == XK_Return || key == XK_KP_Enter) view->accept->onClick();
        window.RequestRedraw();
    });
    view->navigate(home);
    XFlush(display);
    window.RunModal(parent, clipboard);
    return choice;
}
}
