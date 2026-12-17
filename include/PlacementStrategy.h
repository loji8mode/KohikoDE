#pragma once

#include "ManagementMode.h"
#include "PlacementHabitStore.h"
#include "WindowRule.h"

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
    void WorkspaceMoved(const std::string&, WindowID, int) override;
    void TileMoved(const std::string&, WindowID, Rect, Rect, int) override;
    void Forget(WindowID id) { m_store.ForgetInstance(id); }

private:
    int FallbackWorkspace(const PlacementRequest&) override;
    void FillDirections(const PlacementRequest&, bool, std::vector<Direction>&) override;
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

private:
    ManagementMode m_mode = ManagementMode::Rules;
    RulesPlacement m_rules;
    std::optional<AdaptivePlacement> m_adaptive;
};
}
