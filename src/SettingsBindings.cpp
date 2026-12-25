#include "SettingsWindow.h"

#include "Command.h"
#include "KeyCombo.h"
#include "SettingsDialogs.h"
#include "ShortcutEditor.h"
#include "UiDrawing.h"
#include "Utils.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <sstream>
#include <unistd.h>

namespace Kohiko
{
namespace
{
struct Binding
{
    std::string shortcut, action;
};

Binding ReadBinding(const std::string& line)
{
    const auto text = Utils::Trim(line);
    const auto separator = text.find(' ');
    return separator == std::string::npos ? Binding{text, ""} :
        Binding{text.substr(0, separator), Utils::Trim(text.substr(separator + 1))};
}

struct Action
{
    std::string command, name, category, description;
};

constexpr std::array<const char*, 6> kShortcutGroups = {{
    "Applications and desktop components",
    "Window focus",
    "Window management",
    "Workspaces",
    "Monitors",
    "System actions",
}};
constexpr int kGroupHeaderGap = 26;

std::vector<Action> Actions(int workspaces)
{
    std::vector<Action> result{
        // Applications and desktop components
        {"exec terminal", "Open terminal", "Applications and desktop components", "Run the configured terminal"},
        {"exec browser", "Open browser", "Applications and desktop components", "Run the configured browser"},
        {"exec screenshot", "Take a screenshot", "Applications and desktop components", "Run the configured screenshot command"},
        {"launcher_toggle", "Open launcher", "Applications and desktop components", "Show or hide application and file search"},
        {"launcher_reload", "Refresh launcher", "Applications and desktop components", "Rebuild the launcher inventory"},
        {"notepad_toggle", "Open notepad", "Applications and desktop components", "Show or hide the session notepad"},
        {"emoji_toggle", "Open emoji picker", "Applications and desktop components", "Show the native emoji, kaomoji and symbol picker"},
        // Window focus
        {"focus left", "Focus window left", "Window focus", "Focus the neighboring window to the left"},
        {"focus right", "Focus window right", "Window focus", "Focus the neighboring window to the right"},
        {"focus up", "Focus window up", "Window focus", "Focus the neighboring window above"},
        {"focus down", "Focus window down", "Window focus", "Focus the neighboring window below"},
        {"focus next", "Focus next window", "Window focus", "Cycle focus forward on this workspace"},
        {"focus prev", "Focus previous window", "Window focus", "Cycle focus backward on this workspace"},
        // Window management
        {"scratchpad_toggle", "Toggle scratchpad", "Window management", "Show or hide the scratchpad"},
        {"close", "Close window", "Window management", "Request that the focused window close"},
        {"toggle_floating", "Toggle floating", "Window management", "Switch the focused window between floating and tiled"},
        {"maximize", "Maximize window", "Window management", "Toggle maximization of the focused window"},
        {"fullscreen", "Toggle fullscreen", "Window management", "Toggle fullscreen on the focused window"},
        {"rotate", "Rotate layout", "Window management", "Rotate the active workspace layout"},
        {"flip", "Flip layout", "Window management", "Mirror the active workspace layout"},
        {"move left", "Move tile left", "Window management", "Swap with the neighboring tile to the left"},
        {"move right", "Move tile right", "Window management", "Swap with the neighboring tile to the right"},
        {"move up", "Move tile up", "Window management", "Swap with the neighboring tile above"},
        {"move down", "Move tile down", "Window management", "Swap with the neighboring tile below"},
        {"choose_window", "Edit window rule", "Window management", "Open the rule editor for the focused application"},
        {"choose_window role", "Edit role-specific rule", "Window management", "Limit the rule to the focused window's role"},
        {"choose_window type", "Edit type-specific rule", "Window management", "Limit the rule to the focused window's type"},
        {"choose_window role+type", "Edit role and type rule", "Window management", "Limit the rule to this role and window type"},
        // Workspaces
        // Monitors
        // System actions
        {"lock", "Lock screen", "System actions", "Show the session lock screen"},
        {"reload", "Reload configuration", "System actions", "Apply changes from the profile"},
        {"quit", "End Kohiko session", "System actions", "Exit the window manager"},
    };
    for (int workspace = 1; workspace <= workspaces; ++workspace)
    {
        const auto number = std::to_string(workspace);
        result.push_back({"workspace " + number, "Open workspace " + number, "Workspaces", "Switch to this workspace"});
        result.push_back({"movetoworkspace " + number, "Send to workspace " + number, "Workspaces", "Move the focused window"});
    }
    for (const std::string direction : {"left", "right", "up", "down"})
    {
        result.push_back({"focusmonitor " + direction, "Focus monitor " + direction, "Monitors", "Focus the neighboring output"});
        result.push_back({"movetomonitor " + direction, "Send to monitor " + direction, "Monitors", "Move the focused window to a neighboring output"});
    }
    return result;
}

bool SameAction(const std::string& a, const std::string& b)
{
    const auto left = Command::Parse(a), right = Command::Parse(b);
    if (left.type == CommandType::NoCommand || right.type == CommandType::NoCommand) return a == b;
    return left.type == right.type && left.intArg == right.intArg &&
           left.stringArg == right.stringArg && left.directionArg == right.directionArg;
}

std::string ActionName(const std::vector<Action>& actions, const std::string& text)
{
    const auto known = std::find_if(actions.begin(), actions.end(),
        [&](const auto& action) { return SameAction(action.command, text); });
    if (known != actions.end()) return known->name;
    const auto parsed = Command::Parse(text);
    switch (parsed.type)
    {
        case CommandType::Exec: return parsed.stringArg.empty() ? "Custom command" : parsed.stringArg;
        case CommandType::Workspace: return "Open workspace " + std::to_string(parsed.intArg);
        case CommandType::MoveToWorkspace: return "Send to workspace " + std::to_string(parsed.intArg);
        case CommandType::FocusMonitor: return "Focus monitor " + parsed.stringArg;
        case CommandType::MoveToMonitor: return "Send to monitor " + parsed.stringArg;
        default: return text.empty() ? "Custom binding" : text;
    }
}

std::vector<std::string> DefaultBindings()
{
    namespace fs = std::filesystem;
    std::error_code error;
    const auto executable = fs::read_symlink("/proc/self/exe", error).parent_path();
    for (const auto& path : {executable / "config/default.conf", executable.parent_path() / "share/kohiko/default.conf",
                             fs::path("/usr/local/share/kohiko/default.conf"), fs::path("/usr/share/kohiko/default.conf")})
    {
        ConfigWriter config;
        if (config.Load(path.string())) return config.GetRawBlock("bind=");
    }
    return {};
}

bool SameShortcut(Display* display, const std::string& a, const std::string& b)
{
    const auto left = ParseCombo(a), right = ParseCombo(b);
    if (!left.valid || !right.valid || left.modifiers != right.modifiers) return false;
    const auto key = XKeysymToKeycode(display, ResolveBindingKeysym(left.token));
    return key && key == XKeysymToKeycode(display, ResolveBindingKeysym(right.token));
}

bool ContainsLower(const std::string& haystack, const std::string& needleLower)
{
    return Utils::Lower(haystack).find(needleLower) != std::string::npos;
}
} // namespace

void SettingsWindow::DrawKeybindings(int x, int& y, int width, bool searching)
{
    auto panelIt = std::find_if(m_rawBlocks.begin(), m_rawBlocks.end(),
        [](const RawBlockPanel& block) { return block.id == "bind"; });
    if (panelIt == m_rawBlocks.end())
        return;
    auto& panel = *panelIt;
    const auto actions = Actions(SettingsWorkspaceCount());

    bool drewHeading = false;
    const std::string needle = searching ? Utils::Lower(m_searchText) : std::string{};
    if (!searching)
    {
        DrawText(x, y + 18, "Keyboard shortcuts", m_accentPixel);
        y += 29;
        const int half = (width - 8) / 2;
        InteractiveButton({x, y, half, 30}, "Restore defaults", [this] { RestoreKeybindings(); });
        InteractiveButton({x + half + 8, y, half, 30},
                          m_advancedKeybindings ? "Hide advanced bindings" : "Advanced bindings",
                          [this] { m_advancedKeybindings = !m_advancedKeybindings; });
        y += 40;
    }

    std::vector<Binding> bindings;
    bindings.reserve(panel.lines.size());
    for (const auto& line : panel.lines)
        bindings.push_back(ReadBinding(line));

    auto drawShortcutRow = [&](const Action& action, bool& drewGroup, size_t index,
                               const std::string& currentShortcut)
    {
        if (searching)
        {
            if (!ContainsLower(action.name, needle) && !ContainsLower(action.description, needle) &&
                !ContainsLower(action.command, needle) && !ContainsLower(action.category, needle) &&
                !ContainsLower(BindingLabel(currentShortcut), needle))
                return;
            if (!drewHeading)
            {
                DrawText(x, y + m_boldFont.Ascent(), "Keyboard shortcuts", m_accentPixel);
                y += kGroupHeaderGap;
                drewHeading = true;
            }
        }
        else if (!drewGroup)
        {
            DrawText(x, y + m_font.Ascent(), action.category, m_mutedPixel);
            y += kGroupHeaderGap - 4;
            drewGroup = true;
        }
        const int rowH = 34;
        const Rect row{x, y, width, rowH};
        if (row.Bottom() > m_contentRect.y - 40 && row.y < m_contentRect.Bottom() + 40)
        {
            UiRound(m_display, m_frame, m_gc, row, m_panelPixel, 7);
            const int base = y + (rowH - m_font.Height()) / 2 + m_font.Ascent();
            const std::string shortcutText = currentShortcut.empty() ? "Unassigned" : BindingLabel(currentShortcut);
            const int shortcutW = std::min(width / 2, std::max(96, m_font.TextWidth(shortcutText) + 28));
            const Rect pill{row.Right() - shortcutW - 26, y + 5, shortcutW, rowH - 10};
            UiRound(m_display, m_frame, m_gc, pill, m_fieldPixel, 5);
            DrawText(x + 12, base, action.name, m_foregroundPixel);
            DrawText(pill.x + 10, base, shortcutText,
                     currentShortcut.empty() ? m_mutedPixel : m_foregroundPixel);
            UiSymbol(m_display, m_frame, m_gc, {row.Right() - 22, y + (rowH - 16) / 2, 16, 16},
                     "go-next", m_mutedPixel);
        }
        const std::string command = action.command;
        const std::string name = action.name;
        m_interactiveActions.push_back({row, [this, command, name, index, currentShortcut]
        {
            auto& bindPanel = *std::find_if(m_rawBlocks.begin(), m_rawBlocks.end(),
                [](const RawBlockPanel& block) { return block.id == "bind"; });
            const auto allActions = Actions(SettingsWorkspaceCount());
            std::string defaultCombo;
            for (const auto& line : DefaultBindings())
            {
                const auto candidate = ReadBinding(line);
                if (SameAction(command, candidate.action)) { defaultCombo = candidate.shortcut; break; }
            }
            EditShortcut(m_display, m_window, m_clip, name, currentShortcut,
                defaultCombo, false,
                [&](const std::string& shortcut)
                {
                    const auto parsed = ParseCombo(shortcut);
                    if (!parsed.valid || !XKeysymToKeycode(m_display, ResolveBindingKeysym(parsed.token)))
                        return std::string("Choose a key on this keyboard.");
                    for (std::size_t i = 0; i < bindPanel.lines.size(); ++i)
                    {
                        if (i == index) continue;
                        const auto other = ReadBinding(bindPanel.lines[i]);
                        if (SameShortcut(m_display, shortcut, other.shortcut))
                            return "Already assigned to " + ActionName(allActions, other.action);
                    }
                    return std::string{};
                },
                [&](const std::string& shortcut)
                {
                    return ApplyKeyboardShortcut(command, index, currentShortcut, shortcut);
                });
        }});
        y += rowH + 4;
    };

    for (const char* group : kShortcutGroups)
    {
        bool drewGroup = false;
        for (const auto& action : actions)
        {
            if (action.category != group)
                continue;
            bool assigned = false;
            for (size_t i = 0; i < bindings.size(); ++i)
                if (SameAction(bindings[i].action, action.command))
                {
                    drawShortcutRow(action, drewGroup, i, bindings[i].shortcut);
                    assigned = true;
                }
            if (!assigned)
                drawShortcutRow(action, drewGroup, bindings.size(), {});
        }
        if (drewGroup) y += 6;
    }
}

std::string SettingsWindow::ApplyKeyboardShortcut(const std::string& command, size_t index,
                                                  const std::string& currentShortcut, const std::string& newShortcut)
{
    if (newShortcut == currentShortcut)
        return {};

    const auto allActions = Actions(SettingsWorkspaceCount());
    if (!newShortcut.empty())
    {
        const auto parsed = ParseCombo(newShortcut);
        if (!parsed.valid || !XKeysymToKeycode(m_display, ResolveBindingKeysym(parsed.token)))
            return "Choose a key on this keyboard.";
    }

    auto panelIt = std::find_if(m_rawBlocks.begin(), m_rawBlocks.end(),
        [](const RawBlockPanel& block) { return block.id == "bind"; });
    if (panelIt == m_rawBlocks.end())
        return "Keyboard bindings configuration is unavailable.";
    auto& bindPanel = *panelIt;

    // Load fresh from disk so we persist ONLY this single shortcut change and
    // never commit unrelated pending Settings edits.
    ConfigWriter current;
    std::error_code readError;
    if (!current.Load(m_configPath) && (std::filesystem::exists(m_configPath, readError) || readError))
        return "Could not read current configuration.";

    auto diskLines = current.GetRawBlock("bind=");
    const bool hadExisting = index < bindPanel.lines.size();
    const std::string oldLine = hadExisting ? bindPanel.lines[index] : std::string{};
    const Binding oldBinding = hadExisting ? ReadBinding(oldLine) : Binding{};

    size_t diskIndex = diskLines.size();
    if (hadExisting)
    {
        for (size_t i = 0; i < diskLines.size(); ++i)
        {
            if (diskLines[i] == oldLine)
            {
                diskIndex = i;
                break;
            }
        }
        if (diskIndex == diskLines.size())
        {
            for (size_t i = 0; i < diskLines.size(); ++i)
            {
                const auto candidate = ReadBinding(diskLines[i]);
                if (SameShortcut(m_display, candidate.shortcut, oldBinding.shortcut) &&
                    SameAction(candidate.action, oldBinding.action))
                {
                    diskIndex = i;
                    break;
                }
            }
        }
    }

    if (!newShortcut.empty())
    {
        for (size_t i = 0; i < diskLines.size(); ++i)
        {
            if (i == diskIndex) continue;
            const auto other = ReadBinding(diskLines[i]);
            if (SameShortcut(m_display, newShortcut, other.shortcut))
                return "Already assigned to " + ActionName(allActions, other.action);
        }
        for (size_t i = 0; i < bindPanel.lines.size(); ++i)
        {
            if (hadExisting && i == index) continue;
            const auto other = ReadBinding(bindPanel.lines[i]);
            if (SameShortcut(m_display, newShortcut, other.shortcut))
                return "Already assigned to " + ActionName(allActions, other.action);
        }
    }

    const std::string newLine = newShortcut.empty() ? std::string{} : (newShortcut + " " + command);
    if (diskIndex < diskLines.size())
    {
        if (newShortcut.empty())
            diskLines.erase(diskLines.begin() + static_cast<std::ptrdiff_t>(diskIndex));
        else
            diskLines[diskIndex] = newLine;
    }
    else if (!newShortcut.empty())
    {
        diskLines.push_back(newLine);
    }

    std::error_code dirError;
    const auto directory = std::filesystem::path(m_configPath).parent_path();
    if (!directory.empty())
        std::filesystem::create_directories(directory, dirError);
    current.ReplaceRawBlock("bind=", diskLines);
    if (dirError || !current.Save(m_configPath))
        return "Could not write " + m_configPath + " - check permissions.";

    // Sync writer snapshot & this single binding entry without disturbing
    // unrelated pending Settings fields or unrelated unsaved binding edits.
    m_writer = std::move(current);
    bindPanel.loadedLines = m_writer.GetRawBlock("bind=");
    if (hadExisting)
    {
        if (newShortcut.empty())
            bindPanel.lines.erase(bindPanel.lines.begin() + static_cast<std::ptrdiff_t>(index));
        else
            bindPanel.lines[index] = newLine;
    }
    else if (!newShortcut.empty())
    {
        bindPanel.lines.push_back(newLine);
    }
    bindPanel.lineErrors.assign(bindPanel.lines.size(), "");

    const bool reloaded = ReloadRunningKohiko("reloadbindings");
    if (reloaded)
        ShowStatus(newShortcut.empty() ? "Shortcut cleared." : "Shortcut saved and applied.");
    else
        ShowStatus("Shortcut saved, but could not reach Kohiko to update live bindings.");
    return {};
}

void SettingsWindow::RestoreKeybindings()
{
    auto defaults = DefaultBindings();
    if (defaults.empty()) { ShowStatus("Could not find the shipped default shortcuts."); return; }
    auto choice = PickSettingsChoice(m_display, m_window, m_clip, "Restore default keyboard shortcuts",
        {{"cancel", "Keep current shortcuts", {}, {}, {}},
         {"restore", "Restore shipped defaults", "Additional commands are kept", {}, {}}}, "cancel");
    if (choice != "restore") return;
    auto& panel = *std::find_if(m_rawBlocks.begin(), m_rawBlocks.end(),
        [](const RawBlockPanel& block) { return block.id == "bind"; });
    std::erase_if(panel.lines, [&](const auto& line)
    {
        const auto current = ReadBinding(line);
        return std::any_of(defaults.begin(), defaults.end(), [&](const auto& value)
        {
            return SameAction(current.action, ReadBinding(value).action);
        });
    });
    for (const auto& line : defaults)
    {
        const auto binding = ReadBinding(line);
        if (std::none_of(panel.lines.begin(), panel.lines.end(), [&](const auto& other)
            { return SameShortcut(m_display, binding.shortcut, ReadBinding(other).shortcut); }))
            panel.lines.push_back(line);
    }
    panel.lineErrors.assign(panel.lines.size(), "");
    ShowStatus("Default shortcuts staged. Additional bindings take precedence if they conflict.");
}

void SettingsWindow::EditMouseBinding(Field& field)
{
    const bool move = field.option->key == "mouse.swap";
    auto& other = Setting(move ? "mouse.resize" : "mouse.swap");
    auto choice = EditShortcut(m_display, m_window, m_clip, move ? "Move or swap window" : "Resize window",
        field.currentValue, field.option->defaultValue, true, [&](const std::string& value)
        {
            const auto a = ParseCombo(value), b = ParseCombo(other.currentValue);
            return a.modifiers == b.modifiers && ResolveBindingButton(a.token) == ResolveBindingButton(b.token)
                ? move ? "Already assigned to Resize window" : "Already assigned to Move or swap window" : "";
        });
    if (choice) StageSetting(field.option->key, *choice);
}

std::string SettingsWindow::KeybindingConflict(const RawBlockPanel& panel)
{
    const auto actions = Actions(SettingsWorkspaceCount());
    for (std::size_t i = 0; i < panel.lines.size(); ++i)
        for (std::size_t j = 0; j < i; ++j)
        {
            const auto a = ReadBinding(panel.lines[i]), b = ReadBinding(panel.lines[j]);
            if (!SameShortcut(m_display, a.shortcut, b.shortcut)) continue;
            const auto previous = [&](const auto& line)
                { return std::count(panel.loadedLines.begin(), panel.loadedLines.end(), line); };
            const bool existed = panel.lines[i] == panel.lines[j] ? previous(panel.lines[i]) >= 2 :
                previous(panel.lines[i]) && previous(panel.lines[j]);
            if (!existed) return BindingLabel(a.shortcut) + " conflicts with " + ActionName(actions, b.action) + ".";
        }
    return {};
}
} // namespace Kohiko
