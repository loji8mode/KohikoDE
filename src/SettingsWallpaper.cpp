#include "OperationWorker.h"
#include "SettingsWindow.h"

#include "NativeDialogs.h"
#include "SettingsDialogs.h"
#include "UiDrawing.h"
#include "Utils.h"
#include "WallpaperPreview.h"
#include "WallpaperRuleConfig.h"

#include <algorithm>
#ifdef KOHIKO_HAVE_XRANDR
#include <X11/extensions/Xrandr.h>
#endif

namespace Kohiko
{
namespace
{
std::vector<std::string> Outputs(Display* display)
{
    std::vector<std::string> result;
#ifdef KOHIKO_HAVE_XRANDR
    if (auto* resources = XRRGetScreenResourcesCurrent(display, DefaultRootWindow(display)))
    {
        for (int i = 0; i < resources->noutput; ++i)
            if (auto* output = XRRGetOutputInfo(display, resources, resources->outputs[i]))
            {
                if (output->connection == RR_Connected && output->crtc)
                    result.emplace_back(output->name, static_cast<std::size_t>(output->nameLen));
                XRRFreeOutputInfo(output);
            }
        XRRFreeScreenResources(resources);
    }
#else
    (void)display;
#endif
    if (result.empty()) result.emplace_back("default");
    return result;
}

std::string ModeName(const std::string& mode, bool allowInherit)
{
    if (mode == "fill") return "Fill";
    if (mode == "fit") return "Fit";
    if (mode == "center") return "Center";
    if (mode == "stretch") return "Stretch";
    return mode.empty() && allowInherit ? "Use default mode" : "Custom mode";
}

std::vector<SettingsChoice> WallpaperModes(bool inherit)
{
    std::vector<SettingsChoice> modes;
    if (inherit) modes.push_back({{}, "Use default mode", "Follow the default wallpaper setting", {}, {}});
    modes.push_back({"fill", "Fill", "Cover the display and crop the edges", {}, {}});
    modes.push_back({"fit", "Fit", "Show the whole picture with margins if needed", {}, {}});
    modes.push_back({"center", "Center", "Keep the original size and center the picture", {}, {}});
    modes.push_back({"stretch", "Stretch", "Match the display's width and height", {}, {}});
    return modes;
}

std::string WallpaperTarget(const std::string& id, bool workspace)
{
    if (!workspace) return id;
    try
    {
        const int n = std::stoi(id);
        return n > 0 ? std::to_string(n) : "";
    }
    catch (...) { return {}; }
}
}

void SettingsWindow::DrawWallpaper(int x, int& y, int width)
{
    if (!m_wallpaperOutputsLoaded)
    {
        m_wallpaperOutputs = Outputs(m_display);
        m_wallpaperOutputsLoaded = true;
    }
    const auto path = Setting("wallpaper.default").currentValue;
    if (path != m_wallpaperPreviewPath && !path.empty() && m_settingsWorker->Fd() >= 0)
    {
        auto thumbnail = std::make_shared<std::shared_ptr<WallpaperThumbnail>>();
        m_settingsWorker->Submit("wallpaper-main-preview",
            [path, thumbnail]
            {
                *thumbnail = LoadWallpaperThumbnail(path);
                return OperationResult{true, {}};
            },
            [this, path, thumbnail](const OperationResult&)
            {
                m_wallpaperPreviewPath = path;
                m_wallpaperPreview = std::move(*thumbnail);
                Redraw();
            }, 1);
    }

    DrawText(x, y + 20, "Default wallpaper", m_accentPixel);
    y += 28;
    const Rect thumb{x, y, std::max(98, std::min(235, width / 2)), 108};
    UiRound(m_display, m_frame, m_gc, thumb, m_panelPixel, 7);
    if (thumb.y >= m_contentRect.y && thumb.Bottom() <= m_contentRect.Bottom())
        if (auto* cr = UiPaintFrame::Context(m_frame))
        {
            if (m_wallpaperPreview && m_wallpaperPreviewPath == path)
                PaintWallpaperThumbnail(cr, thumb.Shrunk(5), *m_wallpaperPreview);
            else UiSymbol(m_display, m_frame, m_gc, thumb.Shrunk(33), "image", m_mutedPixel);
        }
    const int left = thumb.Right() + 10;
    const int rightWidth = width - thumb.width - 10;
    std::string name = path.empty() ? "Solid background" : std::filesystem::path(path).filename().string();
    while (!name.empty() && m_font.TextWidth(name) > rightWidth - 4)
        name.resize(Utils::Utf8PrevBoundary(name, name.size()));
    DrawText(left, y + 18, name, m_foregroundPixel);
    if (!path.empty() && m_wallpaperPreviewPath == path && !m_wallpaperPreview)
        DrawText(left, y + 37, "Preview unavailable", m_mutedPixel);
    int half = (rightWidth - 5) / 2;
    InteractiveButton({left, y + 46, half, 28}, "Browse", [this, path]
    {
        if (auto image = PickWallpaper(m_display, m_window, m_clip, path)) StageSetting("wallpaper.default", *image);
    });
    InteractiveButton({left + half + 5, y + 46, half, 28}, "Clear", [this] { StageSetting("wallpaper.default", ""); },
                      !path.empty());
    InteractiveButton({left, y + 80, rightWidth, 28}, ModeName(Setting("wallpaper.mode").currentValue, false), [this]
    {
        auto& field = Setting("wallpaper.mode");
        if (auto mode = PickSettingsChoice(m_display, m_window, m_clip, "Wallpaper display mode", WallpaperModes(false),
                                          field.currentValue))
            StageSetting("wallpaper.mode", *mode);
    });
    y += 119;
    DrawWallpaperOverrides(x, y, width, false);
    DrawWallpaperOverrides(x, y, width, true);
    InteractiveButton({x, y + 3, width, 29}, m_advancedWallpaper ? "Hide advanced wallpaper settings" : "Advanced wallpaper settings",
                      [this] { m_advancedWallpaper = !m_advancedWallpaper; });
    y += 39;
}

void SettingsWindow::DrawWallpaperOverrides(int x, int& y, int width, bool workspace)
{
    const std::string blockId = workspace ? "wallpaperworkspace" : "wallpapermonitor";
    auto& selected = workspace ? m_wallpaperWorkspace : m_wallpaperMonitor;
    const auto& block = *std::find_if(m_rawBlocks.begin(), m_rawBlocks.end(),
        [&](const RawBlockPanel& panel) { return panel.id == blockId; });
    const int count = SettingsWorkspaceCount();
    std::vector<std::string> candidates = workspace ? std::vector<std::string>{} : m_wallpaperOutputs;
    if (workspace)
        for (int i = 1; i <= count; ++i) candidates.push_back(std::to_string(i));
    for (const auto& line : block.lines)
        if (auto rule = ParseWallpaperOverride(line))
        {
            auto id = WallpaperTarget(rule->target, workspace);
            if (!id.empty() && std::find(candidates.begin(), candidates.end(), id) == candidates.end())
                candidates.push_back(std::move(id));
        }
    if (std::find(candidates.begin(), candidates.end(), selected) == candidates.end())
        selected = candidates.empty() ? "" : candidates.front();
    std::optional<WallpaperOverride> current;
    for (const auto& line : block.lines)
        if (auto rule = ParseWallpaperOverride(line); rule && WallpaperTarget(rule->target, workspace) == selected)
            current = std::move(rule);

    const auto label = workspace ? "Workspace wallpaper" : "Monitor wallpaper";
    DrawText(x, y + 19, label, m_accentPixel);
    const auto id = selected;
    const auto target = workspace ? "Workspace " + id : id;
    InteractiveButton({x + width - 145, y, 145, 27}, target, [this, workspace, candidates, id]
    {
        std::vector<SettingsChoice> options;
        for (const auto& candidate : candidates)
        {
            const bool active = workspace ? std::stoi(candidate) <= SettingsWorkspaceCount() :
                std::find(m_wallpaperOutputs.begin(), m_wallpaperOutputs.end(), candidate) != m_wallpaperOutputs.end();
            options.push_back({candidate, workspace ? "Workspace " + candidate : candidate,
                active ? "" : workspace ? "Outside the configured workspace count" : "Disconnected output", {}, {}});
        }
        auto value = PickSettingsChoice(m_display, m_window, m_clip,
            workspace ? "Choose a workspace" : "Choose a monitor", std::move(options), id);
        if (value) (workspace ? m_wallpaperWorkspace : m_wallpaperMonitor) = *value;
    });
    y += 32;
    std::string filename = current ? std::filesystem::path(current->path).filename().string() : "Use default wallpaper";
    const int buttonWidth = std::max(68, width / 5);
    const int controls = width - buttonWidth * 3 - 16;
    if (!current && controls < 176) filename = "Default wallpaper";
    UiRound(m_display, m_frame, m_gc, {x, y, width, 33}, m_panelPixel, 7);
    while (!filename.empty() && m_font.TextWidth(filename) > controls - 9)
        filename.resize(Utils::Utf8PrevBoundary(filename, filename.size()));
    DrawText(x + 9, y + 22, filename, m_foregroundPixel);
    InteractiveButton({x + controls, y + 3, buttonWidth, 27}, "Browse", [this, workspace, id]
        { EditWallpaperOverride(workspace, id, false); }, !id.empty());
    InteractiveButton({x + controls + buttonWidth + 5, y + 3, buttonWidth, 27},
        current && !current->mode.empty() ? ModeName(current->mode, true) : "Mode",
        [this, workspace, id] { EditWallpaperOverride(workspace, id, true); }, current.has_value());
    InteractiveButton({x + controls + buttonWidth * 2 + 10, y + 3, buttonWidth, 27},
        buttonWidth < 96 ? "Default" : "Use default",
        [this, workspace, id] { ClearWallpaperOverride(workspace, id); }, current.has_value());
    y += 44;
}

void SettingsWindow::EditWallpaperOverride(bool workspace, const std::string& target, bool editMode)
{
    const std::string blockId = workspace ? "wallpaperworkspace" : "wallpapermonitor";
    auto& block = *std::find_if(m_rawBlocks.begin(), m_rawBlocks.end(),
        [&](const RawBlockPanel& panel) { return panel.id == blockId; });
    auto match = block.lines.end();
    WallpaperOverride current{target, {}, {}, {}};
    for (auto it = block.lines.begin(); it != block.lines.end(); ++it)
        if (auto rule = ParseWallpaperOverride(*it); rule && WallpaperTarget(rule->target, workspace) == target)
        {
            current = *rule;
            match = it;
        }

    if (editMode)
    {
        auto mode = PickSettingsChoice(m_display, m_window, m_clip, "Wallpaper display mode",
                                      WallpaperModes(true), current.mode);
        if (!mode) return;
        current.mode = *mode;
    }
    else
    {
        auto image = PickWallpaper(m_display, m_window, m_clip, current.path);
        if (!image) return;
        current.path = *image;
    }

    if (match != block.lines.end()) *match = SerializeWallpaperOverride(current);
    else block.lines.push_back(SerializeWallpaperOverride(current));
    block.lineErrors.assign(block.lines.size(), "");
}

void SettingsWindow::ClearWallpaperOverride(bool workspace, const std::string& target)
{
    const std::string blockId = workspace ? "wallpaperworkspace" : "wallpapermonitor";
    auto& block = *std::find_if(m_rawBlocks.begin(), m_rawBlocks.end(),
        [&](const RawBlockPanel& panel) { return panel.id == blockId; });
    std::erase_if(block.lines, [&](const auto& line)
    {
        auto rule = ParseWallpaperOverride(line);
        return rule && WallpaperTarget(rule->target, workspace) == target;
    });
    block.lineErrors.assign(block.lines.size(), "");
}
}
