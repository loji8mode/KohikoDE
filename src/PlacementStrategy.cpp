#include "PlacementStrategy.h"
#include "ManagedWindow.h"

namespace Kohiko
{
int RulesPlacement::Workspace(const PlacementRequest& r)
{
    auto valid = [&](int id) { return id > 0 && id <= r.workspaceCount; };
    if (r.preferSession && valid(r.restoredWorkspace)) return r.restoredWorkspace;
    if (valid(r.rules.forceWorkspace)) return r.rules.forceWorkspace;
    if (valid(r.restoredWorkspace)) return r.restoredWorkspace;
    if (valid(r.startupWorkspace)) return r.startupWorkspace;
    if (valid(r.parentWorkspace)) return r.parentWorkspace;
    return FallbackWorkspace(r);
}

std::vector<Direction> RulesPlacement::TileDirections(const PlacementRequest& r, int tileCount)
{
    std::vector<Direction> result;
    if (r.rules.horizontal == WindowRule::Horizontal::Left)  result.push_back(Direction::Left);
    if (r.rules.horizontal == WindowRule::Horizontal::Right) result.push_back(Direction::Right);
    if (r.rules.vertical == WindowRule::Vertical::Top)       result.push_back(Direction::Up);
    if (r.rules.vertical == WindowRule::Vertical::Bottom)    result.push_back(Direction::Down);
    FillDirections(r, tileCount >= 2, result);
    return result;
}

int AdaptivePlacement::FallbackWorkspace(const PlacementRequest& r)
{
    const auto recent = m_recent.Predict(r.key, "workspace");
    int predicted = 0;
    if (!recent.empty())
        predicted = std::stoi(recent);
    else if (r.legacyClass && m_recent.UseLegacy(r.key, "workspace"))
        predicted = m_store.PredictWorkspace(r.app);
    if (predicted > 0 && predicted <= r.workspaceCount)
        return predicted;
    if (r.opportunity && r.legacyClass)
        m_store.RecordWorkspaceOpening(r.app);
    return 0;
}

void AdaptivePlacement::FillDirections(const PlacementRequest& r, bool hasPeer,
                                       std::vector<Direction>& result)
{
    if (!hasPeer || !r.legacyClass)
        return;
    bool horizontal = r.rules.horizontal == WindowRule::Horizontal::Default;
    bool vertical = r.rules.vertical == WindowRule::Vertical::Default;
    // Keep the model's confidence order for axes left open by the rules.
    for (Direction d : m_store.PredictPositions(r.app))
    {
        bool isX = d == Direction::Left || d == Direction::Right;
        if (!m_recent.UseLegacy(r.key, isX ? "tile-x" : "tile-y"))
            continue;
        bool& available = isX ? horizontal : vertical;
        if (available)
        {
            result.push_back(d);
            available = false;
        }
    }
    if (r.opportunity && r.legacyClass)
        m_store.RecordPositionOpening(r.app, horizontal, vertical);
}

void AdaptivePlacement::WorkspaceMoved(const std::string& app, WindowID id, int workspace)
{
    m_store.RecordWorkspaceMove(app, workspace, id);
}

void AdaptivePlacement::TileMoved(const std::string& app, WindowID id, Rect rect, Rect area, int border)
{
    m_store.RecordPositionMove(app, rect, area, border, id);
}

void PlacementStrategies::Select(ManagementMode mode)
{
    if (mode == ManagementMode::Adaptive && !m_adaptive)
        m_adaptive.emplace(m_preferences);
    m_mode = mode;
}

RulesPlacement& PlacementStrategies::Active()
{
    if (m_mode == ManagementMode::Adaptive)
        return *m_adaptive;
    return m_rules;
}

std::string PlacementStrategies::Prediction(const std::string& key, const std::string& field) const
{
    if (field != "size" && m_mode != ManagementMode::Adaptive)
        return {};
    return m_preferences.Predict(key, field);
}

void PlacementStrategies::Observe(const ManagedWindow& window, WindowPreferences::Choices choices)
{
    if (m_mode != ManagementMode::Adaptive)
        std::erase_if(choices, [](const auto& entry) { return entry.first != "size"; });
    if (!choices.empty())
        m_preferences.Record(WindowPreferences::Key(window), window.Id(), choices);
}

void PlacementStrategies::Forget(WindowID id)
{
    m_preferences.Forget(id);
    if (m_adaptive)
        m_adaptive->Forget(id);
}
}
