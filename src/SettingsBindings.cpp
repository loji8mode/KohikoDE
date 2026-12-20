#include "SettingsWindow.h"

#include "Command.h"
#include "KeyCombo.h"
#include "SettingsDialogs.h"
#include "ShortcutEditor.h"
#include "UiDrawing.h"
#include "Utils.h"

#include <algorithm>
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

std::vector<Action> Actions(int workspaces)
{
    std::vector<Action> result{
        {"exec terminal", "Open terminal", "Applications", "Run the configured terminal"},
        {"exec browser", "Open browser", "Applications", "Run the configured browser"},
        {"exec screenshot", "Take a screenshot", "Applications", "Run the configured screenshot command"},
        {"launcher_toggle", "Open launcher", "Applications", "Show or hide application and file search"},
        {"launcher_reload", "Refresh launcher", "Applications", "Rebuild the launcher inventory"},
        {"notepad_toggle", "Open notepad", "Applications", "Show or hide the session notepad"},
        {"scratchpad_toggle", "Toggle scratchpad", "Windows", "Show or hide the scratchpad"},
        {"close", "Close window", "Windows", "Request that the focused window close"},
        {"toggle_floating", "Toggle floating", "Windows", "Switch the focused window between floating and tiled"},
        {"maximize", "Maximize window", "Windows", "Toggle maximization of the focused window"},
        {"fullscreen", "Toggle fullscreen", "Windows", "Toggle fullscreen on the focused window"},
        {"focus next", "Focus next window", "Windows", "Cycle focus forward on this workspace"},
        {"focus prev", "Focus previous window", "Windows", "Cycle focus backward on this workspace"},
        {"rotate", "Rotate layout", "Tiling", "Rotate the active workspace layout"},
        {"flip", "Flip layout", "Tiling", "Mirror the active workspace layout"},
        {"choose_window", "Edit window rule", "Windows", "Open the rule editor for the focused application"},
        {"choose_window role", "Edit role-specific rule", "Windows", "Limit the rule to the focused window's role"},
        {"choose_window type", "Edit type-specific rule", "Windows", "Limit the rule to the focused window's type"},
        {"choose_window role+type", "Edit role and type rule", "Windows", "Limit the rule to this role and window type"},
        {"lock", "Lock screen", "Session", "Show the session lock screen"},
        {"reload", "Reload configuration", "Session", "Apply changes from the profile"},
        {"quit", "End Kohiko session", "Session", "Exit the window manager"}
    };
    for (const std::string direction : {"left", "right", "up", "down"})
    {
        result.push_back({"focus " + direction, "Focus window " + direction, "Windows", "Focus the neighboring window"});
        result.push_back({"move " + direction, "Move tile " + direction, "Tiling", "Swap with a neighboring tile"});
        result.push_back({"focusmonitor " + direction, "Focus monitor " + direction, "Monitors", "Focus the neighboring output"});
        result.push_back({"movetomonitor " + direction, "Send to monitor " + direction, "Monitors", "Move the focused window to a neighboring output"});
    }
    for (int workspace = 1; workspace <= workspaces; ++workspace)
    {
        const auto number = std::to_string(workspace);
        result.push_back({"workspace " + number, "Open workspace " + number, "Workspaces", "Switch to this workspace"});
        result.push_back({"movetoworkspace " + number, "Send to workspace " + number, "Workspaces", "Move the focused window"});
    }
    result.push_back({"focusmonitor", "Focus a numbered monitor", "Monitors", "Choose the output number"});
    result.push_back({"movetomonitor", "Send to a numbered monitor", "Monitors", "Choose the destination output number"});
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
}

void SettingsWindow::DrawKeybindings(int x, int& y, int width)
{
    DrawText(x, y + 18, "Keyboard shortcuts", m_accentPixel);
    y += 29;
    const int half = (width - 8) / 2;
    InteractiveButton({x, y, half, 30}, "Manage shortcuts", [this] { ManageKeybindings(); });
    InteractiveButton({x + half + 8, y, half, 30}, "Restore defaults", [this] { RestoreKeybindings(); });
    y += 37;
    InteractiveButton({x, y, width, 27}, m_advancedKeybindings ? "Hide advanced bindings" : "Advanced bindings",
                      [this] { m_advancedKeybindings = !m_advancedKeybindings; });
    y += 35;
}

void SettingsWindow::ManageKeybindings()
{
    auto& panel = *std::find_if(m_rawBlocks.begin(), m_rawBlocks.end(),
        [](const RawBlockPanel& block) { return block.id == "bind"; });
    const auto actions = Actions(SettingsWorkspaceCount());
    std::vector<SettingsChoice> options;
    options.push_back({"custom", "Add custom command", "Applications · Run a command with arguments", {}, {}});
    for (std::size_t i = 0; i < panel.lines.size(); ++i)
    {
        const auto binding = ReadBinding(panel.lines[i]);
        if (binding.shortcut.empty()) continue;
        const auto action = std::find_if(actions.begin(), actions.end(),
            [&](const auto& item) { return SameAction(item.command, binding.action); });
        const auto category = action == actions.end() ? "Advanced" : action->category;
        options.push_back({"binding:" + std::to_string(i), ActionName(actions, binding.action),
                           category + " · " + BindingLabel(binding.shortcut), {}, binding.action});
    }
    for (const auto& action : actions)
        options.push_back({"add:" + action.command, action.name, action.category + " · " + action.description,
                           {}, "new assign unbound " + action.command});
    auto choice = PickSettingsChoice(m_display, m_window, m_clip, "Keyboard shortcuts", std::move(options));
    if (!choice) return;
    Binding binding;
    std::size_t index = panel.lines.size();
    if (choice->starts_with("binding:"))
    {
        index = static_cast<std::size_t>(std::stoul(choice->substr(8)));
        binding = ReadBinding(panel.lines[index]);
    }
    else if (*choice == "custom")
    {
        auto command = EditSettingsText(m_display, m_window, m_clip, "Custom startup command", "",
            "Enter the command and any arguments.",
            [](const std::string& text) { return Utils::Trim(text).empty() ? "Enter a command." : ""; });
        if (!command) return;
        binding.action = "exec " + *command;
    }
    else
    {
        binding.action = choice->substr(4);
        if (binding.action == "focusmonitor" || binding.action == "movetomonitor")
        {
            auto number = EditSettingsText(m_display, m_window, m_clip, "Monitor number", "1", "Use the monitor order shown in Settings.",
                [](const std::string& value)
                {
                    try
                    {
                        std::size_t end;
                        if (std::stoi(value, &end) > 0 && end == value.size()) return "";
                    }
                    catch (...) {}
                    return "Enter a positive monitor number.";
                });
            if (!number) return;
            binding.action += " " + *number;
        }
    }

    std::string defaultCombo;
    for (const auto& line : DefaultBindings())
    {
        const auto candidate = ReadBinding(line);
        if (SameAction(binding.action, candidate.action)) { defaultCombo = candidate.shortcut; break; }
    }
    auto result = EditShortcut(m_display, m_window, m_clip, ActionName(actions, binding.action), binding.shortcut,
        defaultCombo, false, [&](const std::string& shortcut)
        {
            const auto parsed = ParseCombo(shortcut);
            if (!XKeysymToKeycode(m_display, ResolveBindingKeysym(parsed.token))) return std::string("Choose a key on this keyboard.");
            for (std::size_t i = 0; i < panel.lines.size(); ++i)
            {
                if (i == index) continue;
                const auto other = ReadBinding(panel.lines[i]);
                if (SameShortcut(m_display, shortcut, other.shortcut))
                    return "Already assigned to " + ActionName(actions, other.action);
            }
            return std::string{};
        });
    if (!result) return;
    if (index == panel.lines.size())
    {
        if (!result->empty()) panel.lines.push_back(*result + " " + binding.action);
    }
    else if (result->empty())
        panel.lines.erase(panel.lines.begin() + index);
    else
        panel.lines[index] = *result + " " + binding.action;
    panel.lineErrors.assign(panel.lines.size(), "");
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
}
