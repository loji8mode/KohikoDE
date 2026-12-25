#pragma once

#include "Animator.h"
#include "AppDirWatcher.h"
#include "Bar.h"
#include "PanelKeyboard.h"
#include "KeyboardLayoutConfig.h"
#include "CursorManager.h"
#include "EmojiPicker.h"
#include "EventDispatcher.h"
#include "IPCServer.h"
#include "IdleWatcher.h"
#include "KeyboardManager.h"
#include "Launcher.h"
#include "LayoutEngine.h"
#include "LockScreen.h"
#include "MonitorManager.h"
#include "MouseManager.h"
#include "NotificationCenter.h"
#include "NotificationServer.h"
#include "Notepad.h"
#include "PowerMenu.h"
#include "Scratchpad.h"
#include "ScreenSaverInhibitor.h"
#include "SessionLockBridge.h"
#include "SessionStore.h"
#include "SystemTray.h"
#include "Types.h"
#include "WallpaperManager.h"
#include "WindowRepository.h"
#include "AutostartPlan.h"
#include "WindowRule.h"
#include "PlacementStrategy.h"
#include "WorkspaceManager.h"
#include "XAtoms.h"

#include <X11/Xlib.h>

#include <chrono>
#include <optional>
#include <unordered_set>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace Kohiko
{

class XConnection;
class Config;
class ManagedWindow;
struct Command;

// The coordinator. Owns every other manager and wires X11 events to
// them, but does no geometry math itself (LayoutEngine) and no tree
// surgery itself (BSPTree) - it just sequences calls like the spec's
// examples:
//
//   MapRequest -> Create ManagedWindow -> Workspace.Insert() -> Layout() -> Focus()
//   Destroy    -> Workspace.Remove() -> Layout()
//   Workspace switch -> Hide windows -> Show windows -> Layout()
//
// Multi-monitor: each Monitor (MonitorManager.h) owns exactly one
// ActiveWorkspace() at a time, and no two monitors ever show the same
// one - so "the current workspace" is no longer a single global
// notion. Every place that used to mean that now means "the focused
// monitor's active workspace" (FocusedMonitor(), FocusedWorkspaceId())
// for keyboard commands, or "whichever monitor a given window/
// workspace is actually on" (MonitorShowing()) for placement/
// relocation logic. Arrange() is the one place that still walks every
// monitor at once - see its comment.
class WindowManager
{
public:

    WindowManager(
        XConnection& connection,
        Config& config,
        std::string configPath
    );

    bool Initialize(bool forceStartupLock = false);

    void Shutdown();

    bool IsRunning() const;

    EventDispatcher& Dispatcher();

    IPCServer& Ipc();

    // For EventLoop's own select() set, exactly like Ipc() above -
    // see ScreenSaverInhibitor::Fd()/Dispatch().
    ScreenSaverInhibitor& SleepInhibitor();

    // Fd() for EventLoop's select() set, same as SleepInhibitor()
    // above - but unlike ScreenSaverInhibitor::Dispatch(), draining
    // AppDirWatcher's events isn't self-contained: "an application
    // directory changed" has to reach m_launcher (private to
    // WindowManager, same as everywhere else Launcher is touched -
    // see ReloadDesktopEntries()'s other call sites), so that part is
    // this method instead of something EventLoop calls directly on
    // the watcher object itself.
    AppDirWatcher& AppWatcher();
    Notepad& NotepadView() { return m_notepad; }
    Launcher& LauncherView() { return m_launcher; }
    EmojiPicker& EmojiPickerView() { return m_emojiPicker; }
    bool IsLocked() const { return m_lockScreen.IsLocked(); }
    ::Window LockScreenWindowId() const { return m_lockScreen.WindowId(); }
    void EnsureLockScreenTop() { m_lockScreen.EnsureTop(); }

    // Called by EventLoop once AppWatcher().Fd() is readable - drains
    // the pending events and, if anything actually changed, re-scans
    // the launcher's application list the exact same way `kohikoctl
    // reloadlauncher` already does.
    void HandleAppDirChanged();

    // Fd() for EventLoop's select() set, same shape as AppWatcher()
    // above - see SessionLockBridge.h for what this actually
    // integrates with and why. Dispatch() is fully self-contained
    // (unlike AppWatcher(), it needs no separate WindowManager-side
    // "what to do" method - see SessionLockBridge::HandleMessage()),
    // so EventLoop calls .Fd()/.Dispatch() on it directly, the exact
    // same shape as SleepInhibitor() above.
    SessionLockBridge& LockBridge();

    // Fd() for EventLoop's select() set, same pattern as AppWatcher()
    // above (unlike LockBridge() just above, WallpaperManager also
    // needs a separate WindowManager-side "what to do" method - see
    // HandleWallpaperFileChanged()).
    WallpaperManager& Wallpaper();

    // Called by EventLoop once Wallpaper().Fd() is readable - if a
    // currently-in-use wallpaper file changed on disk, re-renders it.
    void HandleWallpaperFileChanged();

    // Called by EventLoop: roughly once a second when idle so the
    // bar's clock keeps ticking with no X11/IPC activity, or as often
    // as ~120Hz while a Swap-drop animation is in flight (see
    // HasActiveAnimation()).
    void Tick();

    // Tells EventLoop whether to shorten its select() timeout so a
    // Swap-drop animation plays smoothly instead of idling at ~1Hz.
    bool HasActiveAnimation() const;

    // Tells EventLoop whether to shorten its select() timeout so a
    // notification's own 2.5-second expiry (see NotificationCenter::
    // Tick()) is caught promptly instead of only at the idle ~1Hz
    // cadence - a much lighter cadence than HasActiveAnimation()'s own
    // ~125Hz (an expiring toast needs to be caught promptly, not
    // played back smoothly frame-by-frame - see EventLoop.cpp's own
    // comment for the exact rate chosen and why).
    auto NotificationDeadline() const { return m_notifications.NextExpiry(); }
    void ExpireNotifications() { m_notifications.Tick(); }

    // The earliest deadline among windows Manage() is still holding
    // back as possible tray icons (see m_pendingXEmbedWindows), or
    // nullopt when there are none. EventLoop::Run() folds this into
    // its select() timeout so the hold ends at the deadline itself
    // rather than at the next ~1 Hz Tick() after it - a one-shot,
    // bounded wakeup that exists only while such a window is
    // actually pending, not a polling loop.
    std::optional<std::chrono::steady_clock::time_point> NextXEmbedDeadline() const;
    std::optional<std::chrono::steady_clock::time_point> NextModalDeadline() const;
    void ServiceModalDeadlines(std::chrono::steady_clock::time_point now);

    // Manages every pending _XEMBED_INFO window whose deadline has
    // passed (and forgets any that were docked in the meantime).
    // Cheap no-op when nothing is pending - EventLoop::Run() calls it
    // every iteration.
    void CheckPendingXEmbedWindows();

    // Posts a native toast notification (see NotificationCenter.h) on
    // FocusedMonitor(), bottom-right, for the spec's default 2.5s
    // lifetime - the reusable entry point every other component (see
    // kohiko-audio-tray's own PostDeviceToast(), which uses the exact
    // same NotificationCenter class directly rather than going through
    // WindowManager at all, since it has no WindowManager instance to
    // call this on) doesn't strictly need, but that WindowManager
    // itself, and anything driving it via IPC (see HandleIpcCommand()'s
    // "notify" verb, and `kohikoctl notify` below), can use to prove
    // out and exercise the exact same mechanism live.
    void ShowPopupNotification(const std::string& text);

    // --- X11 event handlers (called by EventDispatcher) -------------------

    void HandleMapRequest(const XMapRequestEvent& event);
    void HandleConfigureRequest(const XConfigureRequestEvent& event);
    void HandleUnmapNotify(const XUnmapEvent& event);
    void HandleDestroyNotify(const XDestroyWindowEvent& event);
    void HandleEnterNotify(const XCrossingEvent& event);
    void HandlePropertyNotify(const XPropertyEvent& event);

    // Ambient pointer tracking (root has PointerMotionMask selected
    // whether or not a Super+drag is in progress - see XConnection::
    // BecomeWindowManager()) - MouseManager calls this itself whenever
    // it sees a MotionNotify while no drag is active, purely so
    // "focused monitor" can follow the cursor across bare desktop
    // between monitors, not just across window boundaries (which
    // HandleEnterNotify already covers). See UpdateFocusedMonitorFromPointer().
    void HandlePointerMotion(const XMotionEvent& event);

    // Second line of defence against focus-stealing while the
    // Launcher/Notepad is open (the first is Manage() not calling
    // Focus() on a newly-mapped window in the first place) - catches
    // any window, however it got there, ending up with real X input
    // focus while a modal should have it instead, and immediately
    // hands focus back. See EventDispatcher's FocusIn case for why
    // this always fires.
    void HandleFocusIn(const XFocusChangeEvent& event);
    void HandleButtonPressOnClient(const XButtonEvent& event);
    void HandleExpose(const XExposeEvent& event);
    void HandleClientMessage(const XClientMessageEvent& event);
    void HandleLauncherButtonPress(const XButtonEvent& event);

    // Handles a ButtonPress that landed on any bar window or the
    // open PowerMenu itself - returns false for anything else, so
    // EventDispatcher's caller falls through to its normal
    // Mod4Mask/client handling exactly as before this existed. See
    // EventDispatcher.cpp's ButtonPress case for where this sits in
    // that priority chain.
    bool HandleNotificationClick(const XButtonEvent& event) { return m_notifications.HandleClick(event); }
    NotificationServer& Notifications() { return m_notificationServer; }
    bool HandlePanelEvent(const XEvent&);
    bool HandleBarOrPowerMenuButtonPress(const XButtonEvent& event);

    void ClosePowerMenu();
    ::Window LauncherWindowId() const;

    // XRandR's event numbers are only known at runtime (see
    // MonitorManager::Initialize()), not fixed constants like every
    // core X11 event - EventDispatcher checks this before its normal
    // event.type switch, and routes anything it accepts to
    // HandleMonitorEvent() instead.
    bool IsMonitorEvent(const XEvent& event) const;
    void HandleMonitorEvent(const XEvent& event);

    // Gives the Launcher/Notepad first refusal on every KeyPress while
    // either is open, returning true if it consumed the event (which
    // is always, while one is open - see the class comment on
    // Launcher for why this never touches an X11 keyboard grab).
    // EventDispatcher falls through to the normal KeyboardManager path
    // only when this returns false.
    bool HandleModalKeyPress(const XKeyEvent& event);
    void HandleKeyRelease(const XKeyEvent& event);

    bool IsManaged(WindowID id) const;

    // --- Command execution (keybinds + `kohikoctl dispatch ...`) ----------

    void Execute(const Command& command);

    // --- MouseManager-facing API --------------------------------------------

    ManagedWindow* WindowAt(const Point& point);

    ManagedWindow* BeginPointerAction(const XButtonEvent& event);

    // Configurable move/resize drag integration for the frameless Notepad.
    bool BeginNotepadPointerAction(const XButtonEvent& event, bool move, const Point& cursor);
    void UpdateNotepadDrag(const Point& cursor);
    void EndNotepadDrag(const Point& cursor);
    void UpdateNotepadResize(const Point& cursor);
    void EndNotepadResize(const Point& cursor);

    // Configurable move drag integration for the Emoji Picker popup.
    bool IsPointOnEmojiPicker(const Point& cursor) const;
    bool BeginEmojiPointerAction(const XButtonEvent& event, const Point& cursor);
    void UpdateEmojiDrag(const Point& cursor);
    void EndEmojiDrag(const Point& cursor);

    void SwapWindows(ManagedWindow* first, ManagedWindow* second);
    void ResizeWindow(ManagedWindow* window, int dx, int dy);
    void SetResizingCursor(bool resizing);

    // Super+LMB drag lifecycle - see MouseManager's class comment for
    // the press/motion/release sequencing that drives these.
    void BeginSwapDrag(ManagedWindow* window, const Point& cursor);
    void UpdateSwapDrag(ManagedWindow* window, const Point& cursor);
    void EndSwapDrag(ManagedWindow* window, const Point& cursor);

    // The floating-window equivalent of the Swap-drag trio above - a
    // plain 1:1 follow-the-cursor move rather than a pick-up-and-swap,
    // since a floating window has no tiled slot to swap. Live monitor
    // crossing (see requirement 3): every UpdateFloatingDrag() checks
    // which monitor the window's center now sits over and re-homes it
    // onto that monitor's own active workspace immediately, without
    // waiting for release - "drag across the boundary, it belongs to
    // the new monitor" - only its on-screen position is left exactly
    // where the cursor put it until EndFloatingDrag() clamps/finalizes it.
    void BeginFloatingDrag(ManagedWindow* window, const Point& cursor);
    void UpdateFloatingDrag(ManagedWindow* window, const Point& cursor);
    void EndFloatingDrag(ManagedWindow* window, const Point& cursor);

    // The floating-window equivalent of RMB resize - ResizeWindow()
    // above only ever means "adjust the BSP divider ratio between two
    // tiled siblings", which has no meaning for a window that isn't in
    // the tree at all (a floating window's own Resize() call on the
    // tree simply finds no leaf and silently no-ops). Instead,
    // whichever edge(s) of the window are closest to the point it was
    // grabbed at grow/shrink live with the cursor, and the opposite
    // edge(s) stay anchored in place, exactly like dragging a border
    // on any other floating window manager - grab near the right edge
    // to resize width only, near a corner to resize both axes at once.
    // Clamped throughout to the window's own declared minimum size
    // (falling back to general.min_tile_width/height, same floor
    // TryTile() enforces) and to the bounds of whichever monitor it's
    // currently on, so it can never be resized down to nothing or out
    // past the edge of the screen.
    void BeginFloatingResize(ManagedWindow* window, const Point& cursor);
    void UpdateFloatingResize(ManagedWindow* window, const Point& cursor);
    void EndFloatingResize(ManagedWindow* window, const Point& cursor);

    // --- IPCServer-facing API ------------------------------------------------

    std::string HandleIpcCommand(const std::string& request);
    std::string m_fileManager;

private:

    void Manage(WindowID id, bool skipXEmbedCheck = false, bool adopted = false);
    void Unmanage(WindowID id);

    // Startup-only: walks the root window's existing children and
    // Manage()s whatever a previous window manager (or no window
    // manager at all - a bare X session) left mapped, so restarting
    // Kohiko looks the same as it never having restarted at all,
    // rather than leaving every already-open window unmanaged until
    // it's individually reopened. See Initialize()'s call site for
    // exactly where this needs to run relative to everything else
    // startup does.
    void AdoptExistingWindows();

    // The saved session record for `id`, or nullptr. Returns a record
    // at most once per window, and only for a window that existed when
    // Kohiko started (see m_sessionRestoreIds) - never for a window
    // created later that happens to reuse a dead window's X11 ID.
    const SessionWindowState* ConsumeSessionRecord(WindowID id);

    // Interprets lockscreen.after (never/manual/suspend/always - see
    // ConfigSchema and the README's "Suspend integration" section):
    // whether the *manual* `lock` command (bind=/`kohikoctl dispatch
    // lock`) is allowed to lock at all (false only for "never" - every
    // other value still allows locking on demand, they only differ in
    // what triggers it *automatically*), and separately, whether
    // Suspend should lock automatically before it runs. "always" adds
    // one more automatic trigger on top of "suspend": also locking
    // once, right at startup/Initialize() - see that function's own
    // call site - so a session freshly started (or resumed from a
    // crash) never sits unlocked either.
    bool LockScreenManualAllowed() const;
    bool LockScreenAutoOnSuspend() const;
    bool LockScreenAutoOnStartup() const;

    // Idle-timeout locking (lockscreen.idle_timeout_minutes) - called
    // once per Tick(). A no-op whenever the extension IdleWatcher
    // needs isn't available, the screen is already locked, locking is
    // fully disabled (lockscreen.after=never), or the timeout itself
    // is 0 (disabled, the default).
    void CheckIdleTimeoutLock();
    LockScreen::LockResult LockSession();
    void PublishCurrentDesktop();
    void AssignWindowWorkspace(ManagedWindow*, int);

    // Display-sleep inhibition (see include/ScreenSaverInhibitor.h) -
    // called once per Tick(). Keeps the display from powering off via
    // DPMS while there's a reason it shouldn't: an application
    // actively holding a D-Bus Inhibit() (the primary mechanism - any
    // video/media player or presentation tool that supports the
    // standard org.freedesktop.ScreenSaver/PowerManagement
    // interfaces, whether or not its window is fullscreen), or,
    // failing that, IsAnyVisibleWindowFullscreen() as an X11-only
    // fallback for content that doesn't make that call itself. Does
    // NOT touch DPMS/screensaver settings when neither condition
    // holds - the display's own configured timeout keeps counting
    // down completely normally the rest of the time.
    void CheckSleepInhibition();

    // Windows Manage() left unmapped because IsXEmbedWindow() found
    // _XEMBED_INFO on them (see Manage()'s own comment, and
    // CHANGELOG.md's 0.20.4 and 0.22.0 entries for the investigations)
    // - provisionally treated as a soon-to-be-docked tray icon, with a
    // *short* deadline (kXEmbedDockGrace in Manage()) to get claimed by
    // a real SYSTEM_TRAY_REQUEST_DOCK before CheckPendingXEmbedWindows()
    // gives up and manages the window normally instead. Removed from
    // this list the instant a dock request actually arrives too
    // (HandleClientMessage()) - the deadline sweep is the fallback for
    // "never arrived", not the primary way a fast dock gets noticed.
    //
    // The deadline is serviced by EventLoop::Run() directly (see
    // NextXEmbedDeadline()), NOT by the ~1 Hz Tick(): every Qt
    // top-level window carries _XEMBED_INFO whether or not it will
    // ever dock, so anything that quantizes this deadline to a tick
    // boundary delays every Qt application's first appearance.
    struct PendingXEmbedWindow
    {
        WindowID id;
        std::chrono::steady_clock::time_point deadline;
        bool adopted;
    };
    std::vector<PendingXEmbedWindow> m_pendingXEmbedWindows;

    // Whether any window that's actually being displayed right now
    // (not just marked fullscreen on some other, currently-hidden
    // workspace) is fullscreen - CheckSleepInhibition()'s X11-only
    // fallback heuristic.
    bool IsAnyVisibleWindowFullscreen() const;

    void Focus(WindowID id, bool record = true);

    // Focuses the front visible window on `monitor`'s active
    // workspace, or clears X input focus entirely if it has none -
    // the same "what should have focus right now" fallback used after
    // a workspace switch, a window closing, a Swap drag ending
    // somewhere empty, and so on. FocusNextAvailable() is just this
    // for FocusedMonitor(), which is what every one of those call
    // sites actually wants; FocusNextAvailableOn() exists separately
    // for the handful of places (closing/moving a window that lives
    // on a monitor other than the focused one) that need to fix up
    // *that* monitor's focus instead, without stealing real input
    // focus away from whatever the user is actually looking at.
    void FocusNextAvailable();
    void FocusNextAvailableOn(Monitor& monitor, bool restoreHistory = false);
    void ClearClientFocus();

    // Lays out and maps/unmaps every monitor's active workspace in
    // one pass - the only place that still needs to think about every
    // monitor at once, since it's also what decides which windows are
    // visible *anywhere* right now (anything not on some monitor's
    // ActiveWorkspace() gets unmapped) and which aren't. Every other
    // method that changes what should be visible (a workspace switch,
    // a window moving to another workspace/monitor, a hotplug, ...)
    // just mutates state and calls this - it never needs to reason
    // about mapping/unmapping itself. See ArrangeMonitor() for the
    // actual per-monitor layout work this delegates to.
    void Arrange();
    void ArrangeMonitor(Monitor& monitor);

    // The monitor keyboard commands/new windows operate on right now.
    // Always valid (MonitorManager never leaves this null once
    // Initialize() has run).
    Monitor& FocusedMonitor() const;

    // FocusedMonitor()'s ActiveWorkspace()'s id - shorthand for the
    // single most common thing callers actually want.
    int FocusedWorkspaceId() const;

    // Whichever connected monitor currently has `workspaceId` as its
    // ActiveWorkspace(), or nullptr if it's a background workspace
    // nothing is showing right now.
    Monitor* MonitorShowing(int workspaceId) const;

    // Shorthand for MonitorShowing(workspaceId) != nullptr - reads
    // better at call sites that only care about the yes/no.
    bool IsWorkspaceVisible(int workspaceId) const;

    // Moves keyboard/placement focus to `monitor` itself - the engine
    // behind *every* way focus can move to a different monitor: the
    // pointer entering a window there (HandleEnterNotify()), the
    // pointer merely crossing into its bare desktop
    // (UpdateFocusedMonitorFromPointer(), see below - this is the
    // primary mechanism now; there is deliberately no default keybind
    // for this anymore, see FocusMonitorCommand()'s comment), or the
    // explicit `focusmonitor` command for anyone who still wants to
    // bind one. Focuses whatever was last visible there, or clears
    // focus if it has nothing.
    void FocusMonitor(Monitor& monitor);

    // Resolves `monitor`'s Containing() monitor and calls FocusMonitor()
    // if it's not already the focused one - the single chokepoint both
    // HandleEnterNotify() (crossing into a window) and
    // HandlePointerMotion() (crossing bare desktop) funnel through, so
    // "which monitor last saw the pointer" can never disagree between
    // the two. A no-op if the pointer is transiently outside every
    // known monitor rect (e.g. mid-hotplug) or already on the focused one.
    void UpdateFocusedMonitorFromPointer(const Point& pointer);

    // Focus/mouse consistency: several transitions - a
    // Swap/Rotate/Flip/Resize rearranging the tiled layout,
    // and adopting whatever session survived a restart - can all leave
    // a *different* window than whatever's now visibly under the
    // pointer still marked focused, because none of them are triggered
    // by an actual pointer crossing (the pointer, in absolute screen
    // terms, never moved - only the content under it did), so neither
    // HandleEnterNotify() nor HandlePointerMotion() ever fires to
    // reconcile the two. This is the deliberate, explicit fix: query
    // the pointer's real current position directly (QueryPointer(),
    // same reasoning as Initialize()'s own use of it) and focus
    // whatever's actually there right now - floating over tiled,
    // matching every other hit-test in this file - the instant a
    // caller believes such a mismatch might just have opened up.
    // A no-op under every one of HandleEnterNotify()'s own guards
    // (general.focus_follows_mouse disabled, Launcher/Notepad holding
    // input focus, nothing at all under the pointer, or the window
    // there is already focused) - deliberately not called after a
    // brand new window opens, since a fresh window grabbing focus
    // regardless of pointer position is itself the intended, ordinary
    // policy there, not a bug this should "correct" back onto
    // whatever the pointer happens to be resting on instead.
    void SyncFocusToPointer();

    // Shared focus-policy helpers used across map, workspace switch,
    // pointer crossing, drag/resize, presentation, monitor and unlock paths.
    bool FocusFollowsMouse() const;
    WindowID ActiveModalWindow() const;
    ManagedWindow* PointerFocusTarget(Monitor* requiredMonitor = nullptr, Point* pointerOut = nullptr);

    // `focusmonitor`/`movetomonitor` remain fully functional commands
    // (kohikoctl, or a bind someone adds back themselves) - they're
    // just not bound by default anymore now that the pointer crossing
    // into a monitor is what focuses it in normal use (see
    // UpdateFocusedMonitorFromPointer()).
    void FocusMonitorCommand(const std::string& arg);

    // Switches `monitor`'s own active workspace to `id`, leaving every
    // other monitor's completely untouched - see the class comment on
    // why this replaced the old single global "current workspace"
    // model. If `id` is already active on some *other* monitor, the
    // request is rejected outright - a notification is shown on
    // `monitor`'s own bar (see ShowNotificationOnMonitor()) and nothing
    // else changes. i3-style: workspaces never silently swap or get
    // stolen out from under the monitor already showing one just
    // because another monitor asked for it too.
    void SwitchWorkspace(int id);
    void SwitchWorkspaceOnMonitor(Monitor& monitor, int id);

    // Shows `text` on `monitor`'s own bar for a few seconds (in place
    // of its title) - Tick() keeps redrawing it until the notification
    // expires. Used for a rejected workspace-switch request (see
    // SwitchWorkspaceOnMonitor()) - could grow other uses later, but
    // that's the only one today.
    void ShowNotificationOnMonitor(Monitor& monitor, const std::string& text);

    void MoveFocusedToWorkspace(int id);

    // Moves `window` onto `target` monitor's own active workspace,
    // preserving floating/tiled/fullscreen state - see the class doc
    // and MoveFocusedToMonitorCommand() for the keybind surface.
    void MoveWindowToMonitor(ManagedWindow* window, Monitor& target);
    void MoveFocusedToMonitorCommand(const std::string& arg);

    void ToggleFloating();
    void ToggleFullscreen();
    void ToggleScratchpadForFocused();
    void CloseFocused();
    void FocusDirection(Direction direction);

    // Swaps the focused tiled window with its neighbor in `direction`
    // (via the existing SwapWindows() helper) - unlike FocusDirection,
    // focus stays on the window that moved.
    void MoveFocusedDirection(Direction direction);

    // Cycles real focus among every visible window on the focused
    // monitor's workspace, in Visible()'s order, wrapping around;
    // `step` is +1 for "next", -1 for "prev". A plain, spatial-
    // direction-agnostic alternative to FocusDirection() for simple
    // "just cycle through my windows" bindings.
    void FocusCycle(int step);

    void RotateFocused();
    void FlipFocused();
    void ReloadConfig();

    // Which monitor the launcher/notepad should open centered on:
    // whichever one currently contains the cursor (a fresh
    // QueryPointer(), not whatever UpdateFocusedMonitorFromPointer()
    // last recorded, so this is correct even if nothing has moved the
    // mouse since Kohiko started); if the cursor is outside every
    // monitor (a hotplug in progress, or a screen-locking edge case),
    // whichever monitor is Focused(); Primary() only if neither of
    // those resolves to anything.
    Monitor& MonitorForModal() const;

    // Runs kohiko-choose-window for the focused window (the
    // `choose_window` command): the dialog that creates, edits or
    // deletes that application's explicit window rule. Takes effect on
    // windows opened afterwards (after the dialog's own `kohikoctl
    // reload`); never moves a window that is already open.
    void ChooseWindowRuleForFocused(const std::string& scope = std::string());

    void ToggleLauncher();
    void CloseLauncher(bool run);

    // Runs one LaunchRequest the Launcher produced when Enter was
    // accepted. Takes it by const reference to the immutable snapshot -
    // there is no way to reach the Launcher's (mutable) selection from
    // here - and starts the process exactly once.
    void SubmitLaunch(const LaunchRequest& request);

    // Called after any workspace/monitor-focus transition, whichever
    // way it was triggered (keyboard shortcut, taskbar click, IPC):
    // keeps an open Launcher/Notepad attached to where the user now is
    // instead of where it was opened. See the definition.
    void ReconcileModalsAfterWorkspaceChange();

    std::string DumpLauncherJson() const;
    std::string DumpNotepadJson() const;
    std::string DumpEmojiJson() const;
    void ToggleNotepad();
    void CloseNotepad();
    void OpenEmojiPicker();
    void CloseEmojiPicker();
    void SetEmojiEscapeGrab(bool grabbed);
    void RestoreFocusAfterModal();

    // Applies `keyboard.layouts`/`keyboard.layout_toggle` via
    // setxkbmap - see the class comment on the call site in
    // Initialize() for why this makes every listed language work in
    // every window, not just ones Kohiko manages. Safe to call again
    // on `reload` (setxkbmap is idempotent), unlike RunAutostart().
    void ApplyKeyboardLayouts();

    // Launches the startup programs - the ONE place anything is
    // launched at startup. Three mechanisms can ask for a program:
    // `auto_start_programs`, every `workspace<N>=` line (N from 1 to
    // workspace.count), and freedesktop XDG autostart .desktop entries
    // (CollectXdgAutostartEntries() below - how the audio/network/
    // Bluetooth tray widgets, desktop/kohiko-*-tray.desktop, actually
    // get started; Kohiko has no session manager of its own to do this
    // otherwise). They are merged into a single plan by PlanAutostart()
    // (AutostartPlan.h) so a program that two of them mention is
    // launched once, by the more explicit one. Each `workspace<N>=`
    // program is also recorded in m_pendingWorkspaceAutostarts so
    // Manage() can land its window(s) on workspace N once they show up.
    //
    // Runs at most once per login SESSION, not once per process: a
    // marker on the root window makes a restarted Kohiko (crash
    // recovery) leave the already-running programs alone - see the
    // function body. Deliberately never called from ReloadConfig(), or
    // `kohikoctl reload` would relaunch every autostart program (a
    // second Telegram, a second Discord, a second tray icon...) every
    // time someone reloads the config.
    void RunAutostart();

    // The freedesktop-autostart half of RunAutostart() above: scans
    // every directory Xdg::AutostartDirs() returns, in priority order,
    // parses each ".desktop" file found (skipping any desktop ID
    // already seen in a higher-priority directory, exactly as the spec
    // requires - see AutostartDirs()'s own comment), and returns
    // (desktop id, Exec command) for whichever ones ShouldAutostart()
    // accepts. It only gathers: whether an entry is actually launched
    // is decided by PlanAutostart(), which knows about the other two
    // mechanisms.
    std::vector<std::pair<std::string, std::string>> CollectXdgAutostartEntries();

    // Distinguish an untargeted startup launch from a manual opening.
    std::optional<int> StartupWorkspace(long pid, bool& minimized) const;

    // The area actually available for tiling on `monitor` - its own
    // WorkArea() (Geometry() minus the bar, for whichever monitor is
    // hosting it - see RefreshMonitorWorkAreas()) - shared by
    // ArrangeMonitor() and the capacity checks below so they can
    // never disagree about what "fits".
    Rect TilingArea(Monitor& monitor);

    // Recomputes every monitor's WorkArea() from its Geometry() minus
    // the bar it hosts - every monitor gets its own bar now (see
    // RebuildBars()), so this reserves space on all of them, not just
    // Primary(). Called at the top of Arrange() and whenever the bar's
    // configured height might have changed (ReloadConfig()).
    void RefreshMonitorWorkAreas();

    // Creates/destroys Bar instances to match the current monitor set,
    // keyed by Monitor* so a monitor that merely changed geometry (as
    // opposed to actually disconnecting) keeps its same Bar rather than
    // flickering through a destroy/recreate. Called from Initialize()
    // and from HandleMonitorTopologyChanged() after every hotplug.
    // Re-attaches the system tray (a single, X11-wide selection - see
    // SystemTray.h - so it can only ever live on *one* bar) to
    // whichever bar now corresponds to Primary().
    void RebuildBars();
    void ConfigurePanel(const Config&);
    void UpdatePanelStatus();

    // (Re)builds m_notifications' font/theme from m_config - same
    // "bar.background/bar.foreground/general.border_color_active,
    // general.font" palette PowerMenu::Configure() already reads, so a
    // native toast reads as one consistent visual family with the
    // rest of Kohiko's own UI regardless of which component actually
    // posted it. Called once from Initialize() and again from
    // ReloadConfig(), same as every other Configure() call in this
    // file - safe either time (NotificationCenter::Initialize() just
    // reloads the font and updates the theme new popups will use; any
    // already-showing popup is left alone until it expires, exactly
    // like Bar's own Configure() leaves whatever's on screen alone
    // until the next Redraw()).
    void InitializeNotificationCenter();

    // nullptr if `monitor` has no bar yet (shouldn't normally happen -
    // RebuildBars() keeps every connected monitor's bar current - but
    // callers that run mid-reconciliation should still check).
    Bar* BarFor(Monitor& monitor) const;

    // Whichever bar owns X window `id`, or nullptr if `id` isn't one -
    // replaces the old single "id == m_bar.WindowId()" checks now that
    // there's one per monitor.
    Bar* BarWindowMatching(::Window id) const;

    // Pushes each monitor's own workspace-count/active-id, its own
    // title (the focused monitor shows whatever window actually holds
    // real X input focus right now; every other monitor is left blank -
    // X focus is singular, so an unfocused monitor has no genuine
    // "focused window" of its own to show, and a stale one would be
    // more misleading than nothing), and the (global) scratchpad/
    // notepad indicator state to every bar, then redraws all of them -
    // the multi-monitor replacement for the old single
    // "m_bar.SetWorkspaces(...); m_bar.SetTitle(...); m_bar.Redraw();"
    // call sites.
    void UpdateAllBars();

    // Bug #4: before Insert()-ing a new tile, checks whether doing so
    // would shrink some area below the configured minimum. TryTile()
    // is the single choke point every tiling insertion goes through
    // (Manage(), MoveFocusedToWorkspace(), MoveWindowToMonitor(),
    // ToggleFloating()); it only mutates `window` on success.
    // `referenceMonitor` is whichever monitor's WorkArea() the
    // capacity math should be sized against - the monitor `window` is
    // actually landing on when it's currently visible anywhere, or a
    // best-effort guess (whichever monitor asked for the tile) for a
    // purely background workspace nothing is displaying yet; see
    // BSPTree::Insert()'s comment for why a workspace's ratios adapt
    // to whatever monitor eventually shows it regardless; this only
    // affects the *absolute*-pixel accept/reject decision, never the
    // actual on-screen result once something real. FindWorkspaceWithRoom()
    // is Manage()'s fallback search across the *other* workspaces when
    // the requested one is full.
    bool TryTile(ManagedWindow* window, int workspaceId, Monitor& referenceMonitor);
    int FindWorkspaceWithRoom(ManagedWindow* window, int excludeId, Monitor& referenceMonitor);

    // Session Restore's BSP-position half (see SessionStore's header
    // comment and BSPTree::InsertNextTo()): if `session` recorded a
    // neighbor for this window and that neighbor is already tiled on
    // this exact workspace right now (i.e. it's already been restored
    // or otherwise mapped in this session), splices `window` in next
    // to it in the same relative position it held at last shutdown,
    // and returns true - the same success bookkeeping TryTile() does
    // (Tiled state, ResetTilingMisbehavior(), stale-geometry refresh
    // for a background workspace). Returns false, touching nothing,
    // whenever there's no usable neighbor to restore against (no
    // session data, a floating/leftmost-leaf window, or a neighbor
    // that hasn't reappeared yet this session) - the caller falls
    // straight through to the ordinary TryTile() in that case.
    bool TryRestoreSessionPosition(
        ManagedWindow* window,
        const SessionWindowState* session,
        Monitor& referenceMonitor);

    // Both strategies use the same bounded BSP walk.
    void ApplyRelativeSlot(ManagedWindow* window, const PlacementRequest& request, Monitor& monitor);
    Rect PreferredFloat(ManagedWindow* window, Rect base, Monitor& monitor, const WindowRuleEffect& rules);
    void ApplyTileDirections(ManagedWindow* window, const std::vector<Direction>& directions);

    // The same rule fields for a FLOATING window: moves `rect` flush
    // to the requested edge(s) of `monitor`'s work area (inset by
    // general.outer_gap) on the axis each names, leaving the other
    // axis exactly as given. Returns `rect` unchanged when both are
    // Default.
    Rect FloatingRectAtRuleEdges(
        Rect rect,
        const Monitor& monitor,
        WindowRule::Horizontal horizontal,
        WindowRule::Vertical vertical) const;

    // `new_workspace` fallback destination: whichever *other*
    // workspace currently has the fewest windows on it (ties broken
    // by lowest id) - unlike FindWorkspaceWithRoom() above, this
    // doesn't care whether that workspace has tiling capacity, since
    // the whole point of this fallback is landing the window
    // somewhere floating, not necessarily tiled. Returns 0 if
    // `excludeId` is the only workspace that exists.
    int FindWorkspaceWithFewestWindows(int excludeId);

    // Called once a window's TilingMisbehaviorCount() reaches
    // general.tiling_misbehavior_threshold: pulls it out of its
    // workspace's BSP tree (if it's in one) and lands it floating -
    // on the same workspace, or on whichever has the fewest windows,
    // per general.tiling_misbehavior_fallback - and never puts it
    // back into any tile as part of this call. That last part is
    // deliberate: a window that's already proven it fights tiled
    // geometry would just as easily fight a *different* tile, so
    // unlike Manage()'s own "nowhere had room" fallback, this one
    // always floats rather than trying TryTile() again anywhere.
    void ApplyTilingMisbehaviorFallback(ManagedWindow* window);

    // Recomputes and applies `window`'s border colour from its own
    // current focused/unfocused state - shared by Focus() (repainting
    // every window's border after a focus change) and the Swap-drag
    // hover highlight (restoring a window's real colour once it's no
    // longer the hovered drop target).
    void RefreshBorderColor(ManagedWindow* window);

    // Recomputes and caches node/window geometry for `workspaceId`'s
    // tree - against `referenceMonitor`'s WorkArea() - without
    // touching X11 window mapping. Used right after tiling onto a
    // workspace that isn't currently visible on any monitor
    // (ArrangeMonitor() only ever lays out a workspace that IS one's
    // ActiveWorkspace()). Without this, a workspace built up entirely
    // "in the background" would keep every node's cached Geometry()
    // at its default {0,0,0,0}, which would make Insert()'s
    // DirectionForRect(anchor->Geometry()) see a 0x0 rect and always
    // default to a Vertical split - silently chaining every
    // subsequent window into a narrower and narrower strip regardless
    // of what TryTile()'s capacity check approved.
    void RefreshWorkspaceGeometry(int workspaceId, Monitor& referenceMonitor);

    // Keeps the root window's _NET_CLIENT_LIST in sync with
    // m_repository - called from Manage()/Unmanage() every time a
    // window starts or stops being managed, so EWMH-aware tools (see
    // XConnection::InitializeEwmhSupport()) always see the current set.
    void RefreshClientList();

    // `monitor` is whichever one the resulting rect should be
    // centered/clamped against - the window's own target monitor
    // (FocusedMonitor() for a fresh top-level window, the parent's
    // monitor for a transient, the destination monitor for
    // MoveWindowToMonitor(), ...), never assumed to be Primary().
    Rect CenteredFloatingRect(Monitor& monitor, float widthFraction, float heightFraction);

    // What a floating window (a transient/dialog, a `windowrule=float`
    // match, or the "no workspace has room" fallback) should actually
    // be sized to: the client's own requested size where it gave one
    // (WM_NORMAL_HINTS, else its current on-screen size at map time),
    // clamped to comfortably fit `monitor` and centered - never the
    // flat 50%-of-the-screen guess CenteredFloatingRect(monitor, 0.5,
    // 0.5) makes on its own. Falls back to that same 50/50 guess only
    // when the client's own idea of its size is missing or unusably
    // small.
    //
    // `parent` is the managed window this one is WM_TRANSIENT_FOR, if
    // any (nullptr otherwise, e.g. an ordinary `windowrule=float` match
    // or a transient hint that didn't resolve to a window Kohiko
    // manages). When given, the result is centered over `parent`'s own
    // Geometry() instead of `monitor` - "center the child relative to
    // its parent when possible" - and only clamped against `monitor`'s
    // bounds so it can never end up partly off-screen even if the
    // parent itself is sitting near an edge. `monitor` should always
    // be the parent's own monitor when `parent` is given (see
    // MonitorShowing()) - transient/dialog windows always follow
    // their parent's monitor, never the focused one.
    Rect CenteredFloatingRectForWindow(
        WindowID id,
        const XWindowAttributes& attrs,
        Monitor& monitor,
        ManagedWindow* parent = nullptr
    );

    // Shared by UpdateFloatingResize()/EndFloatingResize(): recomputes
    // `window`'s rect from m_resizeStartRect/m_resizeStartCursor/
    // m_resizeFromLeft/m_resizeFromTop (set once in
    // BeginFloatingResize()) and the current cursor position, then
    // clamps it - first to `window`'s own effective minimum size
    // (its declared MinWidth()/MinHeight(), floored by
    // general.min_tile_width/height same as TryTile()), then to
    // `monitor`'s WorkArea() - without ever moving the anchored
    // edge(s) in the process.
    Rect ResizedFloatingRect(
        ManagedWindow* window,
        const Point& cursor,
        Monitor& monitor
    ) const;

    // Re-centers/clamps a floating (or fullscreen-while-floating)
    // window's rect from one monitor's coordinate space into
    // another's, keeping it at the same *relative* position and size
    // where that still fits (a window docked to a corner stays
    // docked to the analogous corner) rather than always recentering
    // outright - used by MoveWindowToMonitor() and by
    // RelocateOrphanedFloatingWindows() after a monitor disconnects
    // out from under a window's old absolute coordinates.
    Rect RelocateRectToMonitor(
        const Rect& rect,
        const Rect& fromArea,
        const Rect& toArea
    ) const;

    // Part of "relocate affected windows safely" (see the class doc
    // and MonitorManager::Detect()'s removal callback): after any
    // monitor topology change, a floating or fullscreen-while-was-
    // floating window whose rect no longer overlaps *any* currently
    // connected monitor (its old monitor is simply gone) is
    // re-homed onto whichever monitor now shows its workspace, or
    // Primary() if that workspace isn't visible anywhere either.
    // Tiled windows need no such fixup - their tree's ratios already
    // adapt to whatever monitor ends up laying them out, exactly like
    // any other background workspace (see BSPTree::Insert()'s
    // comment).
    void RelocateOrphanedFloatingWindows();

    // Called once after MonitorManager::Detect() reports the monitor
    // *set* changed shape (see MonitorManager::Detect()'s return
    // value) - refreshes work areas, rebuilds per-monitor bars (see
    // RebuildBars()), relocates anything orphaned by a disconnected
    // monitor, and re-arranges. Also the handler wired up as
    // MonitorManager::SetBeforeMonitorRemovedCallback(), for anything
    // that specifically needs to run *before* a Monitor object is
    // actually destroyed (currently nothing does - the orphan sweep
    // below runs after the fact and RebuildBars() itself handles
    // tearing down that monitor's bar - but the hook stays available
    // for whatever "relocate affected windows safely" grows to mean later).
    void HandleMonitorTopologyChanged();

    unsigned long ParseColor(const std::string& key, const std::string& fallback) const;

    // Every `windowrule=` line whose selector matches this window,
    // collapsed into one effect - see WindowRule.h.
    WindowRuleEffect ResolveWindowRules(
        const WindowIdentity& window) const;

    // Everything a rule can select on, read off a managed window.
    static WindowIdentity RuleIdentityOf(
        const ManagedWindow& window);

    // Re-reads WM_CLASS, WM_WINDOW_ROLE and _NET_WM_WINDOW_TYPE from X11
    // into the managed window. Called when the client changes one of
    // them (HandlePropertyNotify) and right before the chooser is
    // handed the focused window's identity, so a rule is never written
    // for what the window said when it first appeared if it has said
    // something else since. It never re-applies rules to a window that
    // is already open - rules are decided once, when a window is
    // first managed.
    void RefreshWindowIdentity(
        ManagedWindow& window);

    // One log line saying which `windowrule=` lines matched a window
    // being managed (least specific first), and - separately - which
    // rules written for the same application did NOT match it (a role
    // or type mismatch is the usual reason), so "my rule isn't being
    // applied" can be answered from the log. Silent for a window no
    // rule is written for.
    void LogWindowRuleMatches(
        const ManagedWindow& window) const;

    // Re-raises the Launcher/Notepad above whatever Arrange() (or a
    // manual Raise() elsewhere, e.g. the Scratchpad or a Swap drag)
    // just put on top of it. Without this, a window that opens - or
    // any window that goes floating/fullscreen/dragged - while either
    // is up would silently end up stacked *above* it, even though
    // input focus (and the ability to type into it) correctly stayed
    // on the modal the entire time; the two falling out of sync like
    // that is exactly what made it look "stuck behind" the new window.
    // A no-op when neither is open.
    bool ProtectPointerFocusFrom(ManagedWindow* window);
    void RaiseModalWindows();

    void Restack();
    ManagedWindow* FocusTarget(ManagedWindow* requested);
    void ReconcileFocus();
    void SetTransientParent(ManagedWindow* window, WindowID parent);
    void ApplyState(ManagedWindow* window, const std::vector<Atom>& states, bool initial = false);
    void ChangeState(ManagedWindow* window, long action, Atom first, Atom second = None);
    void CancelInteraction(ManagedWindow* window);
    std::vector<WindowID> m_stack; // visible clients, bottom to top

    std::string DumpClientsJson() const;
    std::string DumpMonitorsJson() const;
    std::string DumpActiveWindowJson() const;

private:

    XConnection& m_connection;
    PlacementStrategies m_placement;
    Config& m_config;
    std::string m_configPath;

    XAtoms m_atoms;
    CursorManager m_cursor;

    // Loaded from every `windowrule=` line in the config, refreshed by
    // both Initialize() and ReloadConfig() - see WindowRule.h.
    std::vector<WindowRule> m_windowRules;

    // One autostart process. Workspace zero means no explicit destination.
    // `pid` is whatever Process::Spawn() actually returned for it -
    // the `/bin/sh -c` process's own pid, not the launched program's
    // (see Process::Spawn()'s comment for why those two are normally
    // different pids). Manage() matches a newly-mapped window's own
    // _NET_WM_PID against it via Process::IsDescendantOf(), walking
    // back up through that shell and any launcher script the program
    // re-forks through on top of it. `expiry` bounds how long that
    // match stays live, so a window the same long-running process
    // opens much later in the session, well past anything "startup"
    // actually means, is never still being redirected by a config line
    // about launching it in the first place.
    struct PendingWorkspaceAutostart
    {
        long pid = -1;
        int workspace = 0;
        std::chrono::steady_clock::time_point expiry;
        bool minimized = false;
    };

    std::unordered_set<WindowID> m_startupMinimized;
    std::vector<PendingWorkspaceAutostart> m_pendingWorkspaceAutostarts;

    // The invisible window WindowManager::Initialize() creates via
    // XConnection::InitializeEwmhSupport() to advertise EWMH support -
    // see that method's comment for why tools like flameshot check it.
    // Kohiko never touches it again after startup, but keeps it around
    // for the lifetime of the connection rather than letting it dangle.
    int m_publishedDesktop = -1;

    WindowRepository m_repository;
    WorkspaceManager m_workspaces;
    MonitorManager m_monitors;
    LayoutEngine m_layout;
    Scratchpad m_scratchpad;
    SessionStore m_session;

    // IDs of windows that already existed when Kohiko started and have
    // a saved session record that hasn't been applied yet - the only
    // windows Session Restore may touch. See ConsumeSessionRecord().
    std::unordered_set<WindowID> m_sessionRestoreIds;

    KeyboardManager m_keyboard;
    MouseManager m_mouse;
    EventDispatcher m_dispatcher;

    IPCServer m_ipc;

    // One per connected monitor, keyed by Monitor* so a monitor that
    // merely changes geometry keeps the same Bar object (Monitor*
    // itself stays stable across that - see MonitorManager::Detect())
    // rather than flickering through a destroy/recreate. Built/torn
    // down by RebuildBars().
    std::map<Monitor*, std::unique_ptr<Bar>> m_bars;
    std::optional<Config> m_panelConfig;
    PanelMetrics m_panelMetrics;
    PanelKeyboard m_panelKeyboard;
    Atom m_keyboardRulesAtom = None;
    struct KeyboardGroupRestore
    {
        std::vector<KeyboardLayout> layouts;
        unsigned group;
        std::chrono::steady_clock::time_point expires;
    };
    std::optional<KeyboardGroupRestore> m_keyboardGroupRestore;
    SystemTray m_tray;
    Launcher m_launcher;
    Notepad m_notepad;
    EmojiPicker m_emojiPicker;
    PowerMenu m_powerMenu;
    LockScreen m_lockScreen;

    // Owns every currently-showing toast (see NotificationCenter.h) -
    // deliberately not keyed per-monitor the way m_bars is: unlike the
    // bar (always present, one per monitor, for the monitor's entire
    // lifetime), notifications are rare, short-lived, and created on
    // demand against whichever monitor Post() names, so one shared
    // instance covering every monitor is simpler and exactly as
    // correct.
    NotificationCenter m_notifications;
    NotificationServer m_notificationServer;

    IdleWatcher m_idleWatcher;
    ScreenSaverInhibitor m_sleepInhibitor;
    AppDirWatcher m_appDirWatcher;
    SessionLockBridge m_sessionLockBridge;
    WallpaperManager m_wallpaperManager;
    Animator m_animator;

    bool m_running = true;

    // Last real pointer position we saw via EnterNotify, so we can
    // tell a genuine mouse-entered-this-window crossing apart from a
    // *window* moving to sit under an unmoved pointer (which X11 also
    // reports as EnterNotify, and would otherwise steal focus every
    // time a layout change happens to land a different window under
    // wherever the cursor happens to be resting).
    int m_lastPointerX = -1;
    int m_lastPointerY = -1;

    // Whichever window is currently being followed by the cursor
    // during a Super+LMB Swap drag (nullptr the rest of the time).
    // Arrange() skips repositioning this one window so an unrelated
    // relayout mid-drag can't yank it back to its old tiled slot out
    // from under the cursor.
    unsigned long m_raiseCounter = 0;
    unsigned long m_focusCounter = 0;

    ManagedWindow* m_activeDragWindow = nullptr;
    ManagedWindow* m_dragHoverTarget = nullptr;
    int m_dragOffsetX = 0;
    int m_dragOffsetY = 0;
    int m_dragStartMonitor = 0;
    Rect m_dragCurrentRect;

    // Whichever floating window is currently being resized by a
    // Super+RMB drag (nullptr the rest of the time) - kept entirely
    // separate from m_activeDragWindow since a resize never touches
    // the BSP tree the way a Swap drag does, and the two gestures
    // never overlap in practice (MouseManager only ever has one drag
    // in flight at once) but there's no reason to conflate their state.
    ManagedWindow* m_activeResizeWindow = nullptr;

    // The window's own geometry at the moment the resize began - every
    // UpdateFloatingResize() computes the new rect from this fixed
    // starting point and the total cursor delta since then, rather
    // than accumulating small per-motion deltas, so the result can
    // never drift from what the cursor actually did.
    Rect m_resizeStartRect;
    Point m_resizeStartCursor;

    // Which edge(s) of m_resizeStartRect the cursor grabbed nearest to
    // - decided once in BeginFloatingResize() from where inside the
    // window the press landed, and fixed for the rest of that drag.
    // Growing "from the left" moves x and shrinks width in step (the
    // right edge stays put); growing "from the right" only changes
    // width (the left edge stays put) - and the same for top/bottom
    // against height.
    bool m_resizeFromLeft = false;
    bool m_resizeFromTop = false;

    // Whatever was focused right before the Launcher/Notepad opened,
    // so closing either one gives focus back rather than leaving
    // whatever the mouse happens to be over focused instead.
    WindowID m_focusBeforeModal = 0;

    // Notepad move/resize drag state (reuses m_resizeStartRect/Cursor/FromLeft/FromTop).
    bool m_notepadDragging = false;
    bool m_notepadResizing = false;

    // Emoji Picker move drag, focus return & targeted global Escape grab state.
    bool m_emojiDragging = false;
    WindowID m_focusBeforeEmoji = 0;
    int m_emojiDragOffsetX = 0;
    int m_emojiDragOffsetY = 0;
    bool m_emojiEscapeGrabbed = false;
    unsigned int m_emojiEscapeKeycode = 0;
    bool m_suppressEscapeUntilRelease = false;

};

}
