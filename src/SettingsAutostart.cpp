#include "AppIdentity.h"
#include "OperationWorker.h"
#include "SettingsWindow.h"

#include "SettingsDialogs.h"
#include "UiDrawing.h"
#include "UiIconCache.h"
#include "Utils.h"

#include <algorithm>
#include <filesystem>

namespace Kohiko
{
namespace
{
std::string StartupModeName(StartupMode mode)
{
    switch (mode)
    {
        case StartupMode::Tray: return "System tray";
        case StartupMode::Minimized: return "Minimized";
        case StartupMode::Normal: return "Normal window";
    }
    return {};
}

std::string WorkspaceName(int workspace)
{
    return workspace ? "Workspace " + std::to_string(workspace) : "Any workspace";
}

std::string Joined(const std::vector<std::string>& parts)
{
    std::string value;
    for (const auto& part : parts)
    {
        if (!value.empty()) value += ' ';
        value += part;
    }
    return value;
}
}

void SettingsWindow::LoadStartupApps()
{
    if (m_startupAppsLoaded || m_loadingStartupApps || m_settingsWorker->Fd() < 0) return;
    auto applications = std::make_shared<std::vector<IndexedApp>>();
    m_loadingStartupApps = m_settingsWorker->Submit("startup-apps",
        [applications]
        {
            *applications = AppIndex::Catalog(false, false);
            return OperationResult{true, {}};
        },
        [this, applications](const OperationResult& result)
        {
            m_loadingStartupApps = false;
            m_startupAppsLoaded = true;
            if (result.ok) m_startupApps = std::move(*applications);
            Redraw();
        });
}

std::vector<SettingsWindow::StartupRow> SettingsWindow::StartupRows()
{
    std::vector<StartupRow> rows;
    const auto& panel = *std::find_if(m_rawBlocks.begin(), m_rawBlocks.end(),
        [](const RawBlockPanel& block) { return block.id == "startup"; });
    for (std::size_t i = 0; i < panel.lines.size(); ++i)
    {
        auto entry = ParseStartupEntry(panel.lines[i]);
        if (entry) rows.push_back({std::move(*entry), static_cast<int>(i), "", true});
        else rows.push_back({StartupEntry{true, 0, StartupMode::Normal, false, panel.lines[i]},
                             static_cast<int>(i), "", false});
    }

    auto appendLegacy = [&](const Field& field, int workspace)
    {
        const auto& command = field.currentValue;
        if (Utils::Trim(command).empty()) return;
        // Legacy lists split on whitespace. Treat shell-looking lines as a
        // unit so the graphical editor never rewrites ambiguous arguments.
        if (command.find_first_of("\\\"'`$;&|<>()=") != std::string::npos)
        {
            rows.push_back({StartupEntry{true, workspace, StartupMode::Normal, false, command}, -1, field.option->key, false});
            return;
        }
        const auto programs = Utils::SplitWhitespace(command);
        for (std::size_t i = 0; i < programs.size(); ++i)
            rows.push_back({StartupEntry{true, workspace, StartupMode::Normal, false, programs[i]},
                            static_cast<int>(i), field.option->key, true});
    };
    appendLegacy(Setting("auto_start_programs"), 0);
    for (std::size_t i = 0; i < m_workspaceFields.size(); ++i)
        appendLegacy(m_workspaceFields[i], static_cast<int>(i + 1));
    return rows;
}

void SettingsWindow::SetStartup(const StartupRow& row, std::optional<StartupEntry> entry)
{
    auto& panel = *std::find_if(m_rawBlocks.begin(), m_rawBlocks.end(),
        [](const RawBlockPanel& block) { return block.id == "startup"; });
    if (!row.legacyKey.empty())
    {
        Field* origin = nullptr;
        if (row.legacyKey == "auto_start_programs") origin = &Setting(row.legacyKey);
        else if (row.entry.workspace > 0 && row.entry.workspace <= static_cast<int>(m_workspaceFields.size()))
            origin = &m_workspaceFields[static_cast<std::size_t>(row.entry.workspace - 1)];
        if (!origin) return;
        auto programs = Utils::SplitWhitespace(origin->currentValue);
        if (row.index < 0 || row.index >= static_cast<int>(programs.size())) return;
        programs.erase(programs.begin() + row.index);
        origin->currentValue = Joined(programs);
        if (entry) panel.lines.push_back(SerializeStartupEntry(*entry));
    }
    else if (row.index < 0)
    {
        if (entry) panel.lines.push_back(SerializeStartupEntry(*entry));
    }
    else if (entry)
        panel.lines[static_cast<std::size_t>(row.index)] = SerializeStartupEntry(*entry);
    else
        panel.lines.erase(panel.lines.begin() + row.index);
    panel.lineErrors.assign(panel.lines.size(), "");
}

void SettingsWindow::EditStartup(std::optional<StartupRow> old, bool custom)
{
    StartupEntry entry = old ? old->entry : StartupEntry{};
    if (!old && !custom)
    {
        auto choice = PickSettingsChoice(m_display, m_window, m_clip, "Add startup application", {}, "", []
        {
            auto apps = AppIndex::Catalog(false, false);
            std::vector<SettingsChoice> choices;
            choices.reserve(apps.size());
            for (const auto& app : apps)
            {
                const bool flatpak = app.sourcePath.find("/flatpak/") != std::string::npos;
                choices.push_back({app.desktopId + ".desktop", app.name, flatpak ? "Flatpak" : "",
                                   app.iconPath.empty() ? app.icon : app.iconPath, app.genericName, true});
            }
            std::stable_sort(choices.begin(), choices.end(), [](const auto& a, const auto& b)
                { return Utils::Lower(a.title) < Utils::Lower(b.title); });
            return choices;
        });
        if (!choice) return;
        entry.target = *choice;
        entry.desktop = true;
    }
    else if (!entry.desktop)
    {
        auto command = EditSettingsText(m_display, m_window, m_clip, "Custom startup command", entry.target,
            "Arguments and environment assignments are kept with the command.",
            [](const std::string& value)
            {
                return Utils::Trim(value).empty() || value.find_first_of("\r\n") != std::string::npos
                    ? "Enter a command on one line." : "";
            });
        if (!command) return;
        entry.target = *command;
    }

    for (const auto& row : StartupRows())
    {
        if (old && row.index == old->index && row.legacyKey == old->legacyKey) continue;
        if (row.entry.desktop == entry.desktop && row.entry.target == entry.target)
        {
            ShowStatus("This application or command is already listed.");
            return;
        }
    }

    std::vector<SettingsChoice> workspaces{{"0", "Any workspace", {}, {}, {}}};
    const int workspaceCount = SettingsWorkspaceCount();
    for (int i = 1; i <= workspaceCount; ++i)
        workspaces.push_back({std::to_string(i), WorkspaceName(i), {}, {}, {}});
    if (entry.workspace > workspaceCount)
        workspaces.push_back({std::to_string(entry.workspace), WorkspaceName(entry.workspace), "Currently unavailable", {}, {}});
    auto workspace = PickSettingsChoice(m_display, m_window, m_clip, "Startup workspace", std::move(workspaces),
                                        std::to_string(entry.workspace));
    if (!workspace) return;
    entry.workspace = std::stoi(*workspace);

    const auto support = entry.desktop ? Applications::InspectStartup(entry.target) : Applications::StartupSupport{};
    std::vector<SettingsChoice> modes{
        {"normal", "Normal window", "Launch normally at the next session startup", {}, {}}};
    if (!entry.desktop || support.canTrackProcess)
        modes.push_back({"minimized", "Start minimized", "Minimize windows identified by their startup process", {}, {}});
    if (!support.trayExecutable.empty())
        modes.push_back({"tray", "Start in system tray", "Use the application's installed tray entry point", {}, {}});
    else if (entry.desktop)
        modes.push_back({"unavailable", "Tray startup unavailable", "No verified tray entry point is installed", {}, {}});
    const auto selected = entry.mode == StartupMode::Tray ? "tray" :
                          entry.mode == StartupMode::Minimized ? "minimized" : "normal";
    for (;;)
    {
        auto mode = PickSettingsChoice(m_display, m_window, m_clip, "Startup launch mode", modes, selected);
        if (!mode) return;
        if (*mode == "unavailable")
        {
            ShowStatus("Tray startup is unavailable. Use a verified custom command or choose Normal window.");
            continue;
        }
        entry.mode = *mode == "tray" ? StartupMode::Tray : *mode == "minimized" ? StartupMode::Minimized : StartupMode::Normal;
        break;
    }
    SetStartup(old.value_or(StartupRow{}), std::move(entry));
}

void SettingsWindow::DrawAutostart(int x, int& y, int width)
{
    LoadStartupApps();
    DrawText(x, y + 19, "Startup applications", m_accentPixel);
    y += 28;
    const int half = (width - 8) / 2;
    InteractiveButton({x, y, half, 30}, "Add application", [this] { EditStartup({}); });
    InteractiveButton({x + half + 8, y, half, 30}, "Custom command", [this] { EditStartup({}, true); });
    y += 36;
    const auto rows = StartupRows();
    if (rows.empty())
    {
        DrawText(x + 8, y + 22, "No applications configured in Kohiko Settings", m_mutedPixel);
        y += 34;
    }
    for (const auto& row : rows)
    {
        const Rect card{x, y, width, 47};
        UiRound(m_display, m_frame, m_gc, card, m_panelPixel, 7);
        std::string label = row.entry.target, icon;
        AppIdentityMatch match = row.entry.desktop
            ? AppIdentity::MatchDesktopEntry(m_startupApps, row.entry.target)
            : AppIdentity::MatchCommand(m_startupApps, row.entry.target, &m_settingsIcons->Resolver());
        if (match.app)
            label = match.displayName;
        icon = match.icon;
        const int right = card.Right() - 128;
        const Rect chip{x + 8, y + 13, 21, 21};
        bool drewIcon = false;
        if (chip.y >= m_contentRect.y && chip.Bottom() <= m_contentRect.Bottom() && !icon.empty())
        {
            if (auto* cr = UiPaintFrame::Context(m_frame))
                drewIcon = m_settingsIcons->Draw(cr, icon, chip, m_foregroundPixel);
            else
            {
                Pixmap pixmap, mask;
                if (m_settingsIcons->Get(icon, chip.width, pixmap, mask))
                {
                    if (mask != None)
                    {
                        XSetClipMask(m_display, m_gc, mask);
                        XSetClipOrigin(m_display, m_gc, chip.x, chip.y);
                    }
                    XCopyArea(m_display, pixmap, m_frame, m_gc, 0, 0, chip.width, chip.height, chip.x, chip.y);
                    if (mask != None)
                    {
                        XRectangle clip{short(m_contentRect.x), short(m_contentRect.y),
                            static_cast<unsigned short>(m_contentRect.width), static_cast<unsigned short>(m_contentRect.height)};
                        XSetClipRectangles(m_display, m_gc, 0, 0, &clip, 1, Unsorted);
                    }
                    drewIcon = true;
                }
            }
        }
        if (!drewIcon)
            UiSymbol(m_display, m_frame, m_gc, chip, "application-x-executable", m_mutedPixel);
        std::string detail = !row.editable ? "Advanced startup entry" :
            WorkspaceName(row.entry.workspace) + " · " + StartupModeName(row.entry.mode);
        if (row.entry.desktop && m_startupAppsLoaded && !match.app) detail += " · Unavailable";
        const int start = x + 36;
        for (auto* text : {&label, &detail})
            while (!text->empty() && m_font.TextWidth(*text) > right - start - 8)
                text->resize(Utils::Utf8PrevBoundary(*text, text->size()));
        DrawText(start, y + 19, label, m_foregroundPixel);
        DrawText(start, y + 37, detail, m_mutedPixel);
        if (row.editable)
        {
            auto sw = Rect{right, y + 13, 37, 21};
            DrawSwitch(sw, row.entry.enabled);
            m_interactiveActions.push_back({sw, [this, row]
            {
                auto entry = row.entry;
                entry.enabled = !entry.enabled;
                SetStartup(row, std::move(entry));
            }});
            InteractiveButton({right + 44, y + 10, 45, 27}, "Edit", [this, row] { EditStartup(row); });
            InteractiveButton({right + 94, y + 10, 27, 27}, "×", [this, row] { SetStartup(row, {}); });
        }
        y += card.height + 5;
    }
    InteractiveButton({x, y + 5, width, 30}, "Restore minimized startup windows", [this]
    {
        std::string response;
        if (ReloadRunningKohiko("restorestartup", &response)) ShowStatus(response);
        else ShowStatus("Could not restore startup windows.");
    });
    y += 40;
    InteractiveButton({x, y, width, 30}, m_advancedStartup ? "Hide advanced commands" : "Advanced startup commands",
        [this] { m_advancedStartup = !m_advancedStartup; });
    y += 38;
}
}
