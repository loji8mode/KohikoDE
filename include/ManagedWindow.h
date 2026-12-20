#pragma once

#include "Types.h"

#include <string>

namespace Kohiko
{

// Everything Kohiko knows about one client window - the spec's list:
// geometry, state, workspace, monitor, title, PID, class, role,
// border, focus, urgent, floating, fullscreen, scratchpad.
class ManagedWindow
{
public:

    explicit ManagedWindow(
        WindowID id
    );

    WindowID Id() const;

    const Rect& Geometry() const;

    void SetGeometry(
        const Rect& rect
    );

    // Where a floating window sits/should be restored to - kept
    // separate from Geometry() so toggling fullscreen or re-floating
    // a tiled window can put it back where it was.
    const Rect& FloatingGeometry() const;

    void SetFloatingGeometry(
        const Rect& rect
    );

    void SetTitle(
        const std::string& title
    );

    const std::string& Title() const;

    void SetClassName(
        const std::string& className
    );

    const std::string& ClassName() const;

    void SetInstanceName(
        const std::string& instanceName
    );

    const std::string& InstanceName() const;

    void SetRole(
        const std::string& role
    );

    const std::string& Role() const;

    // The window's primary _NET_WM_WINDOW_TYPE, normalised ("normal",
    // "utility", ...), as it was when the window was first managed;
    // empty if the window declares none. Part of what a window rule's
    // `type:` selector matches (see WindowRule.h).
    void SetWindowType(
        const std::string& type
    );

    const std::string& WindowType() const;

    void SetPid(
        long pid
    );

    long Pid() const;

    void SetWorkspace(
        int workspace
    );

    int Workspace() const;

    void SetMonitor(
        int monitor
    );

    int Monitor() const;

    void SetFocused(
        bool focused
    );

    bool Focused() const;

    void SetUrgent(
        bool urgent
    );

    bool Urgent() const;

    void SetState(
        WindowState state
    );

    WindowState State() const;

    // What State() was before it got overridden by Fullscreen, so
    // ToggleFullscreen(off) knows what to go back to.
    void SetPreviousState(
        WindowState state
    );

    WindowState PreviousState() const;

    bool IsTiled() const;

    bool IsFloating() const;

    bool IsFullscreen() const;

    bool IsScratchpad() const;

    // Whether this window still has a leaf reserved for it in its
    // workspace's BSP tree right now - NOT the same question as
    // IsTiled(). A window that was tiled and then went fullscreen
    // (Super+F, a client's own EWMH request, `windowrule=fullscreen`)
    // moves to WindowState::Fullscreen but is deliberately left in the
    // tree exactly where it was, so toggling fullscreen back off
    // restores it to the same spot - which means IsTiled() alone is
    // the wrong question everywhere a caller actually needs to know
    // "does WindowManager::Unmanage()/MoveFocusedToWorkspace()/
    // ToggleScratchpadForFocused() need to remove a tree node for
    // this window", since checking only IsTiled() there answers "no"
    // for a currently-fullscreen window and leaves a stale leaf/split
    // behind reserving its share of the screen forever (until the WM
    // restarts) - this is what previously made a tiled window that
    // went fullscreen right before closing (Telegram's media viewer,
    // which asks for real fullscreen, being the case that actually
    // surfaced it) leave permanent dead space once closed.
    bool OccupiesTreeSlot() const;

    // Presentation is independent of the retained BSP leaf / floating rect.
    struct Presentation
    {
        bool vertical = false;
        bool horizontal = false;
        bool above = false;
        bool modal = false;
        bool minimized = false;
        bool operator==(const Presentation&) const = default;
    };
    const Presentation& Hints() const { return m_hints; }
    void SetHints(Presentation hints) { m_hints = hints; }
    bool Maximized() const { return m_hints.vertical && m_hints.horizontal; }
    bool Expanded() const { return m_hints.vertical || m_hints.horizontal; }
    int DisplayBorder() const { return IsFullscreen() || Expanded() ? 0 : BorderWidth(); }
    WindowID Parent() const { return m_parent; }
    void SetParent(WindowID parent) { m_parent = parent; }

    // Stable history across workspace changes. Automatic focus recovery
    // does not change the tie breaker between equal-sized clients.
    void SetRaiseSerial(
        unsigned long serial
    );

    unsigned long RaiseSerial() const;
    void SetFocusSerial(unsigned long serial) { m_focusSerial = serial; }
    unsigned long FocusSerial() const { return m_focusSerial; }

    void SetBorderWidth(
        int width
    );

    int BorderWidth() const;

    // The client's own declared minimum usable size, straight from
    // WM_NORMAL_HINTS (PMinSize) - read once in Manage() and kept here
    // so every later capacity check (TryTile, FindWorkspaceWithRoom,
    // ToggleFloating back to tiled, ...) can defer to it without
    // re-querying X every time. 0 means the client didn't declare one;
    // callers fall back to the configured general.min_tile_width/
    // height in that case, same as before this existed.
    void SetMinSize(
        int width,
        int height
    );

    int MinWidth() const;
    int MinHeight() const;

    // How many times, in a row since this window was last (re-)tiled,
    // its own ConfigureRequest has asked for geometry different from
    // the fixed tile Kohiko actually gave it - WindowManager's proxy
    // signal for "this client is fighting tiled geometry" (repeated
    // resize attempts, repeated ConfigureRequest loops - see
    // general.tiling_misbehavior_threshold/fallback in the README).
    // Reset to 0 by ResetTilingMisbehavior() whenever this window is
    // freshly tiled or the fallback actually fires, so the count
    // always reflects how it's behaving *right now*, not some earlier
    // tile it may have already been moved out of.
    void RegisterTilingMisbehavior();

    void ResetTilingMisbehavior();

    int TilingMisbehaviorCount() const;

    // Called right before WindowManager unmaps this window itself
    // (workspace switch, scratchpad hide) so the resulting UnmapNotify
    // isn't mistaken for the client withdrawing/closing.
    void IgnoreNextUnmap();

    // Returns true (and consumes one) if an ignored unmap was pending.
    bool ConsumeIgnoredUnmap();

private:

    WindowID m_id;

    Rect m_geometry;
    Rect m_floatingGeometry;

    std::string m_title;
    std::string m_className;
    std::string m_instanceName;
    std::string m_role;
    std::string m_windowType;
    long m_pid = 0;

    int m_workspace = 1;
    int m_monitor = 0;

    bool m_focused = false;
    bool m_urgent = false;

    WindowState m_state = WindowState::Tiled;
    WindowState m_previousState = WindowState::Tiled;

    Presentation m_hints;
    WindowID m_parent = None;
    unsigned long m_raiseSerial = 0;
    unsigned long m_focusSerial = 0;

    int m_borderWidth = 0;

    int m_minWidth = 0;
    int m_minHeight = 0;

    int m_tilingMisbehaviorCount = 0;

    int m_ignoredUnmaps = 0;

};

}
