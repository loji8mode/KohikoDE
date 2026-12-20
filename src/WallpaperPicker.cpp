#include "OperationWorker.h"
#include "NativeDialogs.h"
#include "SearchPaths.h"
#include "UiWindow.h"
#include "WallpaperPreview.h"

#include <X11/keysym.h>
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <glib.h>
#include <map>

namespace Kohiko
{
namespace fs = std::filesystem;
namespace
{
constexpr int rowHeight = 31;
struct Entry { fs::path path; bool directory; };
struct Directory
{
    fs::path path;
    std::vector<Entry> entries;
    std::vector<fs::path> locations;
};

struct Browser : Widget
{
    fs::path directory, selected;
    std::vector<Entry> entries;
    std::vector<fs::path> locations;
    std::shared_ptr<WallpaperThumbnail> preview;
    std::string status;
    int first = 0, locationFirst = 0, focus = -1;
    bool scanning = false, readingImage = false;
    TextField* path = nullptr;
    Button *up = nullptr, *open = nullptr, *cancel = nullptr, *apply = nullptr;
    std::function<void(const fs::path&)> navigate;
    std::function<void(const fs::path&)> select;

    int Rows() const { return std::max(1, (bounds.height - 147) / rowHeight); }
    int Left() const { return bounds.width < 500 ? 92 : 133; }
    int PreviewWidth() const { return std::min(245, std::max(118, bounds.width / 3)); }
    int ResultsRight() const { return bounds.width - PreviewWidth() - 23; }
    bool WantsInput() const override { return true; }
    bool WantsScroll() const override { return true; }

    void Step(int amount)
    {
        if (entries.empty()) return;
        focus = std::clamp(focus + amount, 0, static_cast<int>(entries.size()) - 1);
        first = std::clamp(first, std::max(0, focus - Rows() + 1), focus);
        if (!entries[focus].directory) select(entries[focus].path);
        else { selected.clear(); preview.reset(); }
    }

    void OnScroll(Point point, int amount) override
    {
        if (point.x < Left() && point.y >= 94)
            locationFirst = std::clamp(locationFirst - amount, 0, std::max(0, static_cast<int>(locations.size()) - Rows()));
        else if (point.x < ResultsRight())
            first = std::clamp(first - amount, 0, std::max(0, static_cast<int>(entries.size()) - Rows()));
    }

    void OnRelease(Point point) override
    {
        if (point.y < 94 || point.y >= 94 + Rows() * rowHeight) return;
        const int row = (point.y - 94) / rowHeight;
        if (point.x < Left())
        {
            const int index = locationFirst + row;
            if (index < static_cast<int>(locations.size())) navigate(locations[index]);
        }
        else if (point.x < ResultsRight())
        {
            const int index = first + row;
            if (index >= static_cast<int>(entries.size())) return;
            focus = index;
            if (entries[index].directory) navigate(entries[index].path);
            else select(entries[index].path);
        }
    }

    void Draw(UiWindow& window) override
    {
        const auto& theme = window.Theme();
        const int width = bounds.width, height = bounds.height;
        const int left = Left(), right = ResultsRight();
        window.DrawStyled({16, 4, width - 32, 43}, "Choose a wallpaper", theme.foreground, UiWindow::TextStyle::Heading);
        up->bounds = {14, 50, 43, 33};
        path->bounds = {63, 50, width - 135, 33};
        open->bounds = {width - 66, 50, 52, 33};
        cancel->bounds = {width - 218, height - 43, 88, 31};
        apply->bounds = {width - 122, height - 43, 108, 31};
        apply->enabled = preview && !selected.empty() && !readingImage && !scanning;

        window.FillRoundedRect({14, 94, left - 19, Rows() * rowHeight,}, theme.surface, 8);
        for (int row = 0; row < Rows() && locationFirst + row < static_cast<int>(locations.size()); ++row)
        {
            const auto& location = locations[locationFirst + row];
            const int y = 94 + row * rowHeight;
            if (location == directory) window.FillRoundedRect({17, y + 1, left - 25, rowHeight - 2}, theme.surfaceActive, 5);
            const auto label = locationFirst + row == 0 ? "Home" : location == "/" ? "Computer" : location.filename().string();
            window.DrawTextClipped({23, y, left - 31, rowHeight}, label, theme.foreground, Label::Align::Left);
        }
        for (int row = 0; row < Rows() && first + row < static_cast<int>(entries.size()); ++row)
        {
            const auto& item = entries[first + row];
            const int y = 94 + row * rowHeight;
            const bool picked = item.path == selected || first + row == focus;
            window.FillRoundedRect({left, y + 1, right - left, rowHeight - 2},
                                   picked ? theme.surfaceActive : theme.surface, 5);
            window.DrawIcon({left + 8, y + 7, 17, 17}, item.directory ? "folder" : "image");
            window.DrawTextClipped({left + 32, y, right - left - 40, rowHeight}, item.path.filename(),
                                   theme.foreground, Label::Align::Left);
        }
        const Rect previewArea{right + 8, 94, width - right - 22, std::max(60, height - 191)};
        window.FillRoundedRect(previewArea, theme.surface, 8);
        if (preview) PaintWallpaperThumbnail(window.PaintContext(), previewArea.Shrunk(7), *preview);
        else window.DrawTextClipped(previewArea.Shrunk(7), readingImage ? "Preparing preview…" : "Image preview",
                                    theme.muted, Label::Align::Center);
        if (!selected.empty())
            window.DrawTextClipped({previewArea.x, previewArea.Bottom() + 6, previewArea.width, 29},
                                   selected.filename(), theme.foreground, Label::Align::Center);
        const auto info = scanning ? "Reading folder…" : !status.empty() ? status :
            entries.empty() ? "No images or folders" : "";
        window.DrawTextClipped({14, height - 46, width - 240, 39}, info, theme.muted, Label::Align::Left);
        DrawChildren(window);
    }
};
}

std::optional<std::string> PickWallpaper(Display* display, Window parent, EditClipboard& clip, const std::string& current)
{
    UiWindow window;
    if (!window.Create("Choose a wallpaper", "kohiko-wallpaper-picker", 684, 471, parent, display)) return {};
    auto panel = std::make_unique<Browser>();
    auto* browser = panel.get();
    auto button = [&](const std::string& label, bool primary)
    {
        auto control = std::make_unique<Button>();
        control->label = label;
        control->primary = primary;
        return static_cast<Button*>(browser->AddChild(std::move(control)));
    };
    browser->up = button("Up", false);
    browser->path = static_cast<TextField*>(browser->AddChild(std::make_unique<TextField>()));
    browser->path->iconName = "folder";
    browser->open = button("Open", false);
    browser->cancel = button("Cancel", false);
    browser->apply = button("Use image", true);

    const fs::path home = g_get_home_dir();
    const auto* pictures = g_get_user_special_dir(G_USER_DIRECTORY_PICTURES);
    browser->locations = {home, pictures && *pictures ? fs::path(pictures) : home / "Pictures", "/"};
    window.SetRoot(std::move(panel));
    std::optional<std::string> result;
    OperationWorker worker;
    if (worker.Fd() < 0) return {};
    window.WatchFd(worker.Fd(), [&] { worker.Dispatch(); });

    std::map<fs::path, std::shared_ptr<WallpaperThumbnail>> previews;
    auto loadPreview = [&]
    {
        if (browser->selected.empty()) return;
        const auto target = browser->selected;
        auto thumbnail = std::make_shared<std::shared_ptr<WallpaperThumbnail>>();
        if (auto cached = previews.find(target); cached != previews.end())
        {
            browser->preview = cached->second;
            browser->readingImage = false;
            browser->status.clear();
            window.RequestRedraw();
            return;
        }
        worker.Submit("preview", [target, thumbnail]
        {
            const Mounts mounts;
            std::error_code error;
            auto path = fs::canonical(target, error);
            if (error || !mounts.Local(path)) return OperationResult::Failure("Image is unavailable on this local drive.");
            *thumbnail = LoadWallpaperThumbnail(path.string());
            return *thumbnail ? OperationResult{true, {}} : OperationResult::Failure("Could not read this image.");
        },
        [&, target, thumbnail](const OperationResult& completed)
        {
            if (completed.ok)
            {
                if (previews.size() >= 10) previews.erase(previews.begin());
                previews[target] = *thumbnail;
            }
            if (browser->selected == target)
            {
                browser->preview = *thumbnail;
                browser->readingImage = false;
                browser->status = completed.message;
                window.RequestRedraw();
            }
            else if (!browser->selected.empty())
                browser->select(browser->selected);
        }, 1);
    };
    browser->select = [&](const fs::path& path)
    {
        browser->selected = path;
        browser->preview.reset();
        browser->status.clear();
        browser->readingImage = true;
        loadPreview();
        window.RequestRedraw();
    };

    browser->navigate = [&](const fs::path& path)
    {
        if (browser->scanning) return;
        browser->scanning = true;
        browser->selected.clear();
        browser->preview.reset();
        browser->readingImage = false;
        browser->status.clear();
        const auto absolute = path.is_absolute() ? path : browser->directory / path;
        browser->path->text = absolute.string();
        auto listing = std::make_shared<Directory>();
        auto file = std::make_shared<fs::path>();
        worker.Submit("directory", [absolute, listing, file]
        {
            std::error_code error;
            const Mounts mounts;
            auto canonical = fs::canonical(absolute, error);
            if (error || !mounts.Local(canonical))
                return OperationResult::Failure("Choose a folder or image on an accessible local drive.");
            if (fs::is_regular_file(canonical, error))
            {
                *file = canonical;
                canonical = canonical.parent_path();
            }
            fs::directory_iterator it(canonical, error), end;
            if (error) return OperationResult::Failure("Could not read this folder.");
            int inspected = 0;
            for (; it != end && !error && inspected < 16000; it.increment(error), ++inspected)
            {
                std::error_code entryError;
                const auto& child = it->path();
                if (!g_utf8_validate(child.c_str(), -1, nullptr)) continue;
                const auto state = it->symlink_status(entryError);
                if (entryError) continue;
                if (fs::is_directory(state)) listing->entries.push_back({child, true});
                else if ((fs::is_regular_file(state) || fs::is_symlink(state)) && WallpaperImageName(child))
                    listing->entries.push_back({child, false});
                if (listing->entries.size() >= 4096) break;
            }
            std::sort(listing->entries.begin(), listing->entries.end(), [](const Entry& a, const Entry& b)
                { return a.directory != b.directory ? a.directory : a.path.filename() < b.path.filename(); });
            listing->path = std::move(canonical);
            for (const auto& volume : SearchPaths::Volumes()) listing->locations.emplace_back(volume);
            return OperationResult{true, inspected >= 16000 || listing->entries.size() >= 4096
                ? "Showing a limited list. Enter an image path to open it." : ""};
        }, [&, listing, file](const OperationResult& finished)
        {
            browser->scanning = false;
            browser->status = finished.message;
            if (finished.ok)
            {
                browser->directory = listing->path;
                browser->path->text = listing->path.string();
                browser->entries = std::move(listing->entries);
                browser->focus = -1;
                browser->first = 0;
                for (const auto& location : listing->locations)
                    if (std::find(browser->locations.begin(), browser->locations.end(), location) == browser->locations.end())
                        browser->locations.push_back(location);
                if (!file->empty()) browser->select(*file);
            }
            window.RequestRedraw();
        });
        window.RequestRedraw();
    };

    browser->up->onClick = [&] { browser->navigate(browser->directory.parent_path()); };
    browser->open->onClick = [&] { browser->navigate(browser->path->text); };
    browser->cancel->onClick = [&] { window.Quit(); };
    browser->apply->onClick = [&]
    {
        if (!browser->preview || browser->selected.empty() || browser->scanning || browser->readingImage) return;
        result = browser->selected.string();
        window.Quit();
    };
    window.SetEventHandler([&](XEvent& event)
    {
        if (event.type != KeyPress) return;
        const auto key = XLookupKeysym(&event.xkey, 0);
        if (key == XK_Escape) { window.Quit(); return; }
        if ((key == XK_Return || key == XK_KP_Enter) && browser->path->focused)
        {
            browser->open->onClick();
            return;
        }
        if (window.KeyboardFocus() || browser->scanning) return;
        if (key == XK_Up || key == XK_Down || key == XK_Page_Up || key == XK_Page_Down)
            browser->Step(key == XK_Up ? -1 : key == XK_Down ? 1 : key == XK_Page_Up ? -browser->Rows() : browser->Rows());
        else if (key == XK_Left || key == XK_BackSpace) browser->up->onClick();
        else if ((key == XK_Return || key == XK_KP_Enter || key == XK_Right) && browser->focus >= 0 &&
                 browser->entries[browser->focus].directory)
            browser->navigate(browser->entries[browser->focus].path);
        else if (key == XK_Return || key == XK_KP_Enter) browser->apply->onClick();
        window.RequestRedraw();
    });

    browser->navigate(current.empty() ? home : fs::path(current));
    window.RunModal(parent, clip);
    return result;
}
}
