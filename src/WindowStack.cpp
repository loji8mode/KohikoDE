#include "WindowManager.h"
#include "ManagedWindow.h"
#include "XConnection.h"

#include <algorithm>
#include <tuple>

namespace Kohiko
{
namespace
{
Rect Footprint(const ManagedWindow* client)
{
    Rect rect = client->Geometry();
    rect.width += 2 * client->DisplayBorder();
    rect.height += 2 * client->DisplayBorder();
    return rect;
}

int Layer(const ManagedWindow* client)
{
    if (client->IsFullscreen()) return 4;
    if (client->Hints().above) return 3;
    if (client->Expanded()) return 2;
    if (client->IsFloating() || client->Hints().modal) return 1;
    return 0;
}

struct Entry
{
    ManagedWindow* client;
    int layer;
    int depth;
    bool modal;
    auto Priority() const { return std::tuple(layer, depth, modal); }
};

// A pairwise "compare size only if overlapping" sort is non-transitive.
// Within each priority, add edges from larger to smaller overlapping
// floats. All edges strictly decrease area, so there can be no cycle.
// Emit ready clients in history order, including ties in area.
void AppendFloats(const std::vector<Entry>& entries, size_t begin, size_t end,
                  std::vector<WindowID>& order)
{
    const size_t n = end - begin;
    std::vector<std::vector<size_t>> edges(n);
    std::vector<int> pending(n);
    for (size_t i = 0; i < n; ++i)
    {
        Rect a = Footprint(entries[begin + i].client);
        for (size_t j = 0; j < i; ++j)
        {
            Rect b = Footprint(entries[begin + j].client);
            if (a.Right() <= b.x || b.Right() <= a.x || a.Bottom() <= b.y || b.Bottom() <= a.y)
                continue;
            const auto areaA = int64_t(a.width) * a.height;
            const auto areaB = int64_t(b.width) * b.height;
            if (areaA == areaB)
                continue;
            size_t lower = areaA > areaB ? i : j;
            size_t higher = lower == i ? j : i;
            edges[lower].push_back(higher);
            ++pending[higher];
        }
    }
    for (size_t i = 0; i < n; ++i)
    {
        auto next = std::find(pending.begin(), pending.end(), 0);
        size_t index = next - pending.begin();
        *next = -1;
        order.push_back(entries[begin + index].client->Id());
        for (size_t higher : edges[index])
            --pending[higher];
    }
}
}

void WindowManager::SetTransientParent(ManagedWindow* window, WindowID parent)
{
    // A client may change WM_TRANSIENT_FOR after mapping. Reject cycles
    // and never retain an unresolved id across XID reuse.
    auto* owner = m_repository.Get(parent);
    window->SetParent(None);
    for (auto* ancestor = owner; ancestor; ancestor = m_repository.Get(ancestor->Parent()))
        if (ancestor == window)
            return;
    if (owner)
        window->SetParent(parent);
}

void WindowManager::Restack()
{
    std::vector<Entry> entries;
    for (const auto& monitor : m_monitors.All())
    {
        auto* workspace = monitor->ActiveWorkspace();
        if (!workspace)
            continue;
        for (auto* window : m_repository.Visible(workspace->Id()))
        {
            Entry entry{window, Layer(window), 0, window->Hints().modal};
            for (auto* p = m_repository.Get(window->Parent()); p && p->Workspace() == window->Workspace();
                 p = m_repository.Get(p->Parent()))
            {
                entry.layer = std::max(entry.layer, Layer(p));
                ++entry.depth;
                entry.modal |= p->Hints().modal;
            }
            if (window == m_activeDragWindow && window->IsTiled())
                entry.layer = 5;
            entries.push_back(entry);
        }
    }
    std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
        return std::tuple(a.Priority(), a.client->RaiseSerial(), a.client->Id()) <
               std::tuple(b.Priority(), b.client->RaiseSerial(), b.client->Id());
    });
    std::vector<WindowID> order;
    order.reserve(entries.size());
    for (size_t i = 0; i < entries.size();)
    {
        size_t end = i + 1;
        while (end < entries.size() && entries[i].Priority() == entries[end].Priority())
            ++end;
        if (end - i > 1 && (entries[i].layer == 1 || entries[i].layer == 3))
            AppendFloats(entries, i, end, order);
        else
            for (size_t j = i; j < end; ++j)
                order.push_back(entries[j].client->Id());
        i = end;
    }
    if (m_scratchpad.IsVisible() && m_scratchpad.HasWindow())
        order.push_back(m_scratchpad.Window());
    if (order == m_stack)
        return;
    m_stack = std::move(order);
    m_connection.Restack(m_stack);
    RaiseModalWindows();
}

ManagedWindow* WindowManager::WindowAt(const Point& point)
{
    for (auto i = m_stack.rbegin(); i != m_stack.rend(); ++i)
        if (auto* client = m_repository.Get(*i); client && Footprint(client).Contains(point))
            return client;
    return nullptr;
}

ManagedWindow* WindowManager::FocusTarget(ManagedWindow* requested)
{
    if (!requested || requested->Hints().minimized)
        return nullptr;
    if (requested->IsScratchpad())
        return m_scratchpad.IsVisible() ? requested : nullptr;
    if (!IsWorkspaceVisible(requested->Workspace()))
        return nullptr;
    for (auto i = m_stack.rbegin(); i != m_stack.rend(); ++i)
    {
        auto* higher = m_repository.Get(*i);
        if (higher == requested)
            break;
        if (!higher || higher->Workspace() != requested->Workspace() || higher->IsScratchpad())
            continue;
        if (higher->Hints().modal)
        {
            for (auto* p = m_repository.Get(higher->Parent()); p; p = m_repository.Get(p->Parent()))
                if (p == requested)
                    return higher;
        }
        // The first covering client may have a modal descendant above
        // it. Resolve that owner's focus too. The second pass stops at
        // this client before it can encounter another covering client.
        if (higher->IsFullscreen() || higher->Maximized())
            return FocusTarget(higher);
    }
    return requested;
}

void WindowManager::ReconcileFocus()
{
    auto* current = m_repository.Focused();
    if (!current)
        return;
    auto* target = FocusTarget(current);
    if (!target)
        FocusNextAvailable();
    else if (target != current)
        Focus(target->Id(), false);
}

void WindowManager::CancelInteraction(ManagedWindow* window)
{
    m_animator.Cancel(window);
    m_mouse.Cancel(window);
    if (m_activeDragWindow == window)
    {
        m_activeDragWindow = nullptr;
        m_dragHoverTarget = nullptr;
        m_cursor.SetDragging(false);
    }
    if (m_dragHoverTarget == window)
        m_dragHoverTarget = nullptr;
    if (m_activeResizeWindow == window)
        m_activeResizeWindow = nullptr;
}
}
