#include "WindowManager.h"
#include "ManagedWindow.h"
#include "XConnection.h"

#include <algorithm>
#include <X11/Xutil.h>

namespace Kohiko
{
void WindowManager::ApplyState(ManagedWindow* window, const std::vector<Atom>& states, bool initial)
{
    if (window->IsScratchpad())
        return;
    auto has = [&](Atom key) { return std::find(states.begin(), states.end(), key) != states.end(); };
    ManagedWindow::Presentation hints{
        has(m_atoms.NET_WM_STATE_MAXIMIZED_VERT), has(m_atoms.NET_WM_STATE_MAXIMIZED_HORZ),
        has(m_atoms.NET_WM_STATE_ABOVE), has(m_atoms.NET_WM_STATE_MODAL),
        has(m_atoms.NET_WM_STATE_HIDDEN)
    };
    const bool fullscreen = has(m_atoms.NET_WM_STATE_FULLSCREEN);
    const auto old = window->Hints();
    if (!initial && hints == old && fullscreen == window->IsFullscreen())
        return; // includes notifications from our own property writes

    CancelInteraction(window);
    const bool activate = !hints.minimized &&
        (old.minimized || (fullscreen && !window->IsFullscreen()) ||
         (hints.vertical && !old.vertical) || (hints.horizontal && !old.horizontal) ||
         (hints.modal && !old.modal));
    if (fullscreen != window->IsFullscreen())
    {
        if (fullscreen)
        {
            window->SetPreviousState(window->State());
            window->SetState(WindowState::Fullscreen);
        }
        else
            window->SetState(window->PreviousState());
    }
    window->SetHints(hints);
    if (!hints.minimized) m_startupMinimized.erase(window->Id());
    if (initial || old.minimized != hints.minimized)
        m_connection.SetIconic(m_atoms, window->Id(), hints.minimized);
    if (initial || activate)
        window->SetRaiseSerial(++m_raiseCounter);
    if (initial)
        return;
    Arrange();
    if (activate && IsWorkspaceVisible(window->Workspace()))
        Focus(window->Id(), false);
    else if (!hints.minimized && IsWorkspaceVisible(window->Workspace()))
        SyncFocusToPointer();
}

void WindowManager::ChangeState(ManagedWindow* window, long action, Atom first, Atom second)
{
    if (!window || window->IsScratchpad() || action < 0 || action > 2)
        return;
    auto states = m_connection.ReadStates(m_atoms, window->Id());
    auto update = [&](Atom flag) {
        if (flag != m_atoms.NET_WM_STATE_FULLSCREEN && flag != m_atoms.NET_WM_STATE_MAXIMIZED_VERT &&
            flag != m_atoms.NET_WM_STATE_MAXIMIZED_HORZ && flag != m_atoms.NET_WM_STATE_ABOVE &&
            flag != m_atoms.NET_WM_STATE_MODAL && flag != m_atoms.NET_WM_STATE_HIDDEN)
            return;
        const bool present = std::find(states.begin(), states.end(), flag) != states.end();
        const bool add = action == 2 ? !present : action == 1;
        if (add == present)
            return;
        if (flag == m_atoms.NET_WM_STATE_FULLSCREEN && add && ResolveWindowRules(RuleIdentityOf(*window)).denyFullscreen)
            return;
        if (add)
            states.push_back(flag);
        else
            std::erase(states, flag);
    };
    const auto original = states;
    update(first);
    if (second != first)
        update(second);
    if (states != original)
        m_connection.WriteStates(m_atoms, window->Id(), states);
    ApplyState(window, states);
}

ManagedWindow* WindowManager::BeginPointerAction(const XButtonEvent& event)
{
    if (m_lockScreen.IsLocked() || m_launcher.IsOpen() || m_notepad.IsOpen() || m_powerMenu.IsOpen())
        return nullptr;
    // Root grabs identify the real child, including while a swap animates.
    // Never fall through an unmanaged overlay to a covered tree leaf.
    auto* window = event.subwindow ? m_repository.Get(event.subwindow)
                                   : WindowAt({event.x_root, event.y_root});
    if (!window || window->IsFullscreen() || window->IsScratchpad() || FocusTarget(window) != window)
        return nullptr;
    Focus(window->Id());
    if (window->Expanded())
    {
        Rect before = window->Geometry();
        ChangeState(window, 0, m_atoms.NET_WM_STATE_MAXIMIZED_VERT, m_atoms.NET_WM_STATE_MAXIMIZED_HORZ);
        // Keep the same fractional grab point when restoring a floating client.
        if (window->IsFloating())
        {
            Rect rect = window->Geometry();
            rect.x = event.x_root - (event.x_root - before.x) * rect.width / std::max(1, before.width);
            rect.y = event.y_root - (event.y_root - before.y) * rect.height / std::max(1, before.height);
            rect = rect.ClampedTo(FocusedMonitor().WorkArea(), window->BorderWidth());
            window->SetGeometry(rect);
            window->SetFloatingGeometry(rect);
            m_connection.MoveResizeWindow(window->Id(), rect);
            Focus(window->Id(), false);
        }
    }
    return window;
}
}
