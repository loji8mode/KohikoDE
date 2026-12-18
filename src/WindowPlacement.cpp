#include "WindowManager.h"
#include "ManagedWindow.h"
#include "XConnection.h"

namespace Kohiko
{
Rect WindowManager::PreferredFloat(ManagedWindow* window, Rect base, Monitor& monitor,
                                   const WindowRuleEffect& rules)
{
    auto key = WindowPreferences::Key(*window);
    auto saved = m_placement.Prediction(key, "size");
    if (saved.empty())
        saved = m_placement.Prediction(key, "dimensions");
    Rect size = WindowPreferences::ParseSize(saved);
    if (size.width)
    {
        size = m_connection.ConstrainSize(window->Id(), size, monitor.WorkArea(), window->BorderWidth());
        size.x = base.CenterX() - size.width / 2;
        size.y = base.CenterY() - size.height / 2;
        base = size.ClampedTo(monitor.WorkArea(), window->BorderWidth());
    }
    auto horizontal = rules.horizontal;
    auto vertical = rules.vertical;
    const auto x = m_placement.Prediction(key, "x");
    const auto y = m_placement.Prediction(key, "y");
    if (horizontal == WindowRule::Horizontal::Default)
    {
        if (x == "left") horizontal = WindowRule::Horizontal::Left;
        if (x == "right") horizontal = WindowRule::Horizontal::Right;
        if (x == "center") base.x = monitor.WorkArea().CenterX() - base.width / 2;
    }
    if (vertical == WindowRule::Vertical::Default)
    {
        if (y == "top") vertical = WindowRule::Vertical::Top;
        if (y == "bottom") vertical = WindowRule::Vertical::Bottom;
        if (y == "center") base.y = monitor.WorkArea().CenterY() - base.height / 2;
    }
    return FloatingRectAtRuleEdges(base, monitor, horizontal, vertical)
        .ClampedTo(monitor.WorkArea(), window->BorderWidth());
}

void WindowManager::ApplyRelativeSlot(ManagedWindow* window, const PlacementRequest& request, Monitor& monitor)
{
    const auto x = request.rules.horizontal == WindowRule::Horizontal::Default
        ? m_placement.Prediction(request.key, "tile-x") : "";
    const auto y = request.rules.vertical == WindowRule::Vertical::Default
        ? m_placement.Prediction(request.key, "tile-y") : "";
    if ((x.empty() && y.empty()) || request.parentWorkspace || request.restoredWorkspace)
        return;
    // Score the actual slots after insertion. Never move an existing
    // pinned client or displace a peer into a rectangle it cannot use.
    RefreshWorkspaceGeometry(window->Workspace(), monitor);
    auto score = [&](ManagedWindow* candidate) {
        auto axes = WindowPreferences::Position(candidate->Geometry(), monitor.WorkArea(),
                                                candidate->BorderWidth(), true);
        return int(!x.empty() && axes["tile-x"] == x) + int(!y.empty() && axes["tile-y"] == y);
    };
    auto fits = [](ManagedWindow* client, ManagedWindow* slot) {
        return client->MinWidth() <= slot->Geometry().width && client->MinHeight() <= slot->Geometry().height;
    };
    auto* best = window;
    int highest = score(window);
    for (auto* peer : m_repository.Visible(window->Workspace()))
    {
        if (peer == window || !peer->IsTiled() || peer->Expanded() || peer->Parent() ||
            !fits(peer, window) || !fits(window, peer))
            continue;
        const auto peerRules = ResolveWindowRules(RuleIdentityOf(*peer));
        if (peerRules.horizontal != WindowRule::Horizontal::Default ||
            peerRules.vertical != WindowRule::Vertical::Default)
            continue;
        int candidate = score(peer);
        if (candidate > highest || (candidate == highest && best != window && peer->Id() < best->Id()))
        {
            highest = candidate;
            best = peer;
        }
    }
    if (best != window)
        m_workspaces.Get(window->Workspace()).Tree().Swap(window, best);
}
}
