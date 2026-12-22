#include "AutostartPlan.h"

#include "Utils.h"

#include <set>
#include <charconv>

namespace Kohiko
{

std::optional<StartupEntry> ParseStartupEntry(const std::string& line)
{
    std::string_view rest(line);
    auto read = [&]() -> std::string_view
    {
        auto end = rest.find(',');
        if (end == std::string_view::npos) return {};
        auto value = rest.substr(0, end);
        rest.remove_prefix(end + 1);
        return value;
    };
    const auto enabled = read(), workspace = read(), mode = read(), kind = read();
    StartupEntry result;
    if (enabled != "1" && enabled != "0") return {};
    result.enabled = enabled == "1";
    if (workspace.empty()) return {};
    const auto* end = workspace.data() + workspace.size();
    auto number = std::from_chars(workspace.data(), end, result.workspace);
    if (number.ec != std::errc{} || number.ptr != end || result.workspace < 0 || result.workspace > 64) return {};
    if (mode == "tray") result.mode = StartupMode::Tray;
    else if (mode == "minimized") result.mode = StartupMode::Minimized;
    else if (mode != "normal") return {};
    if (kind != "app" && kind != "command") return {};
    result.desktop = kind == "app";
    result.target = rest;
    if (result.target.empty() || result.target.find_first_of("\r\n") != std::string::npos) return {};
    if (result.desktop && (!result.target.ends_with(".desktop") || result.target.find('/') != std::string::npos)) return {};
    if (!result.desktop && result.mode == StartupMode::Tray) return {};
    return result;
}

std::string SerializeStartupEntry(const StartupEntry& entry)
{
    return std::string(entry.enabled ? "1," : "0,") + std::to_string(entry.workspace) +
        (entry.mode == StartupMode::Tray ? ",tray," : entry.mode == StartupMode::Minimized ? ",minimized," : ",normal,") +
        (entry.desktop ? "app," : "command,") + entry.target;
}

std::string ProgramIdentity(const std::string& command)
{
    for (const std::string& word : Utils::SplitWhitespace(command))
    {
        if (word == "env")
            continue;

        // VAR=value assignments in front of the real command.
        std::size_t eq = word.find('=');
        if (eq != std::string::npos && eq > 0 && word.find('/') > eq)
            continue;

        std::size_t slash = word.find_last_of('/');
        std::string base = (slash == std::string::npos) ? word : word.substr(slash + 1);

        return Utils::Lower(base);
    }

    return std::string();
}

AutostartPlan PlanAutostart(const AutostartInputs& inputs)
{
    AutostartPlan plan;

    // Identities claimed by each more-explicit mechanism.
    std::set<std::string> claimedByWorkspace;
    std::set<std::string> claimedByPrograms;
    std::set<std::string> managedIds, managedPrograms, managedTargets;

    for (const auto& entry : inputs.managed)
    {
        const auto& settings = entry.settings;
        const std::string identity = settings.desktop ? entry.executable : ProgramIdentity(settings.target);
        if (settings.desktop) managedIds.insert(settings.target);
        if (!identity.empty() && identity != "flatpak" && identity != "env" && identity != "sh")
            managedPrograms.insert(identity);

        AutostartItem item;
        item.source = AutostartItem::Source::Managed;
        item.workspace = settings.workspace;
        item.mode = settings.mode;
        if (settings.desktop) item.desktopId = settings.target;
        else item.command = settings.target;
        if (!managedTargets.insert((settings.desktop ? "app:" : "command:") + settings.target).second)
            plan.skipped.push_back({item, "already configured in the startup application list"});
        else if (settings.enabled)
            plan.launch.push_back(std::move(item));
    }

    for (const auto& [workspace, program] : inputs.workspacePrograms)
    {
        std::string id = ProgramIdentity(program);

        if (!id.empty())
            claimedByWorkspace.insert(id);
    }

    // auto_start_programs: dropped only if a workspace line launches
    // the same program. Duplicates WITHIN the list are all kept.
    for (const std::string& program : inputs.programs)
    {
        AutostartItem item;
        item.source = AutostartItem::Source::ProgramList;
        item.command = program;

        std::string id = ProgramIdentity(program);
        if (managedPrograms.contains(id))
        {
            plan.skipped.push_back({item, "managed in the startup application list"});
            continue;
        }
        if (!id.empty() && claimedByWorkspace.count(id))
        {
            plan.skipped.push_back({ item,
                "also listed under a workspace<N>= line, which launches it" });
            continue;
        }

        if (!id.empty())
            claimedByPrograms.insert(id);

        plan.launch.push_back(item);
    }

    // XDG entries: dropped if either explicit mechanism launches the
    // same program - the user's own configuration is what they asked
    // for; an entry some package dropped into ~/.config/autostart
    // isn't.
    for (const auto& [desktopId, exec] : inputs.xdgEntries)
    {
        AutostartItem item;
        item.source = AutostartItem::Source::Xdg;
        item.command = exec;
        item.desktopId = desktopId;

        std::string id = ProgramIdentity(exec);

        if (managedIds.contains(desktopId + ".desktop") || managedPrograms.contains(id))
        {
            plan.skipped.push_back({item, "managed in the startup application list"});
            continue;
        }
        if (!id.empty() && claimedByWorkspace.count(id))
        {
            plan.skipped.push_back({ item,
                "also listed under a workspace<N>= line, which launches it" });
            continue;
        }

        if (!id.empty() && claimedByPrograms.count(id))
        {
            plan.skipped.push_back({ item,
                "also listed in auto_start_programs, which launches it" });
            continue;
        }

        plan.launch.push_back(item);
    }

    for (const auto& [workspace, program] : inputs.workspacePrograms)
    {
        AutostartItem item;
        item.source = AutostartItem::Source::WorkspaceLine;
        item.command = program;
        item.workspace = workspace;
        if (managedPrograms.contains(ProgramIdentity(program)))
        {
            plan.skipped.push_back({item, "managed in the startup application list"});
            continue;
        }
        plan.launch.push_back(item);
    }

    return plan;
}

}
