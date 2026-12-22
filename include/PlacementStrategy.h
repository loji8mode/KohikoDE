#pragma once

#include "ManagementMode.h"
#include "PlacementHabitStore.h"
#include "WindowRule.h"
#include "WindowPreferences.h"

namespace Kohiko
{
// Inputs are values, never X connections, tree nodes or client pointers.
// A zero workspace means the WM keeps its provisional focused workspace.
struct PlacementRequest
{
    std::string app;
    WindowRuleEffect rules;
    int workspaceCount;
    int restoredWorkspace;
    int startupWorkspace;
    int parentWorkspace;
    bool preferSession;
    bool opportunity;
    std::string key{};
    bool legacyClass = true;
};

class RulesPlacement
{
public:
    virtual ~RulesPlacement() = default;
    int Workspace(const PlacementRequest& request);
    std::vector<Direction> TileDirections(const PlacementRequest& request, int tileCount);

    virtual void WorkspaceMoved(const std::string&, WindowID, int) {}
    virtual void TileMoved(const std::string&, WindowID, Rect, Rect, int) {}

private:
    virtual int FallbackWorkspace(const PlacementRequest&) { return 0; }
    virtual void FillDirections(const PlacementRequest&, bool, std::vector<Direction>&) {}
};

class AdaptivePlacement final : public RulesPlacement
{
public:
    explicit AdaptivePlacement(WindowPreferences& store) : m_recent(store) {}
    void WorkspaceMoved(const std::string&, WindowID, int) override;
    void TileMoved(const std::string&, WindowID, Rect, Rect, int) override;
    void Forget(WindowID id) { m_store.ForgetInstance(id); }

private:
    int FallbackWorkspace(const PlacementRequest&) override;
    void FillDirections(const PlacementRequest&, bool, std::vector<Direction>&) override;
    WindowPreferences& m_recent;
    PlacementHabitStore m_store;
};

// Lazy construction keeps a Rules-only session completely out of the
// habit file. Retain per-XID votes across switches until actual unmanage.
class PlacementStrategies
{
public:
    void Select(ManagementMode mode);
    ManagementMode Mode() const { return m_mode; }
    RulesPlacement& Active();
    void Forget(WindowID id);
    std::string Prediction(const std::string& key, const std::string& field) const;
    void Observe(const ManagedWindow& window, WindowPreferences::Choices choices);
    std::string Command(const std::string& request) { return m_preferences.Command(request); }

private:
    ManagementMode m_mode = ManagementMode::Rules;
    RulesPlacement m_rules;
    WindowPreferences m_preferences;
    std::optional<AdaptivePlacement> m_adaptive;
};
}
