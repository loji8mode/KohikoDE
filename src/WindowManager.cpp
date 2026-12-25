#include "WindowManager.h"
#include "Applications.h"
#include <X11/Xatom.h>
#include <X11/XKBlib.h>

#include "Command.h"
#include "Config.h"
#include "DesktopEntry.h"
#include "IpcPath.h"
#include "Json.h"
#include "Logger.h"
#include "LockRecovery.h"
#include "ManagedWindow.h"
#include "MonitorRule.h"
#include "Process.h"
#include "Utils.h"
#include "WindowPlacementNotice.h"
#include "XConnection.h"
#include "Xdg.h"

#include <X11/Xatom.h>
#include <X11/Xutil.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <sstream>

namespace Kohiko
{

WindowManager::WindowManager(
    XConnection& connection,
    Config& config,
    std::string configPath)
    :
    m_connection(connection),
    m_config(config),
    m_configPath(std::move(configPath)),
    m_atoms(connection),
    m_cursor(connection),
    m_repository(),
    m_workspaces(config.GetInt("workspace.count", 10)),
    m_monitors(connection, m_workspaces),
    m_layout(),
    m_scratchpad(),
    m_keyboard(connection, *this),
    m_mouse(connection, *this),
    m_dispatcher(*this, m_keyboard, m_mouse),
    m_ipc(),
    m_launcher(connection),
    m_notepad(connection),
    m_emojiPicker(connection),
    m_powerMenu(connection),
    m_lockScreen(connection),
    m_animator()
{
}

void WindowManager::Initialize()
{
    m_placement.Select(ReadMode(m_config));
    Logger::Info(std::string("Window management mode ") + ModeName(m_placement.Mode()));
    m_atoms.Initialize();
    m_cursor.Initialize();

    // m_session already loaded its file in its own constructor (well
    // before this point), so this is safe to wire up before the first
    // Detect() call below - which is exactly when it's first needed,
    // for that call's own "new output, no rule matched it" fallback.
    // See SetSessionWorkspaceLookup()'s comment.
    m_monitors.SetSessionWorkspaceLookup(
        [this](const std::string& monitorName)
        {
            return m_session.LastWorkspaceForMonitor(monitorName);
        });

    // Loads `monitor=` rules, turns on XRandR hotplug reporting (when
    // available), and runs the first Detect() - every Monitor exists
    // and has an ActiveWorkspace() assigned by the time this returns.
    m_monitors.Initialize(m_config);

    // Gives WindowManager one last look at a Monitor object right
    // before Detect() actually destroys it (a physical unplug, or a
    // resolution change XRandR reports as a full output replacement) -
    // see HandleMonitorTopologyChanged()/RelocateOrphanedFloatingWindows()
    // for what "relocate affected windows safely" means here.
    m_monitors.SetBeforeMonitorRemovedCallback(
        [](Monitor&)
        {
            // Nothing needs the about-to-be-destroyed Monitor object
            // itself - Workspace objects (and therefore every window
            // on them, tiled or floating) live in WorkspaceManager
            // independently of any Monitor and are completely
            // unaffected by one disappearing; they simply stop being
            // displayed anywhere until some monitor switches back to
            // them, exactly like backgrounding a workspace normally
            // works. The one thing that *does* need fixing up -
            // floating/fullscreen windows whose absolute geometry no
            // longer overlaps any surviving monitor - is handled
            // uniformly afterwards, once the final surviving monitor
            // set is known, by HandleMonitorTopologyChanged() (called
            // right after every Detect() that changed anything -
            // see HandleMonitorEvent()) rather than per-monitor here.
        });

    // Creates one Bar per connected monitor and shows them; the system
    // tray pointer gets attached to whichever one is Primary()'s right
    // away too (safe even before m_tray.Initialize() below actually
    // creates its window - AttachSystemTray() just stores the pointer,
    // nothing dereferences it until the first real Redraw()).
    RebuildBars();
    ConfigurePanel(m_config);

    // Advertise EWMH support - _NET_SUPPORTED/_NET_SUPPORTING_WM_CHECK
    // let tools that check for a compliant window manager (flameshot's
    // screenshot overlay among them) trust _NET_CLIENT_LIST and
    // _NET_ACTIVE_WINDOW, which Manage()/Unmanage()/Focus() below keep
    // current from here on.
    m_connection.InitializeEwmhSupport(m_atoms, "kohiko");
    m_connection.SetCardinal(m_connection.Root(), m_atoms.NET_NUMBER_OF_DESKTOPS, m_workspaces.Count());
    PublishCurrentDesktop();

    if (Bar* primaryBar = BarFor(m_monitors.Primary()))
        m_tray.Initialize(m_connection, primaryBar->WindowId());

    m_launcher.Configure(m_config, m_monitors.Primary().Geometry());
    m_notepad.Configure(m_config, m_monitors.Primary().Geometry());
    m_emojiPicker.Configure(m_config);
    m_emojiPicker.SetOnCloseRequest([this]() { CloseEmojiPicker(); });
    m_emojiPicker.SetOnFocusRequest([this]()
    {
        if (m_emojiPicker.IsOpen() && !m_lockScreen.IsLocked())
        {
            m_emojiPicker.SetKeyboardFocused(true);
            m_connection.SetInputFocus(m_emojiPicker.WindowId());
        }
    });
    m_emojiPicker.SetOnCopied([this](const std::string& text,
                                     const std::string& label,
                                     int category,
                                     std::shared_ptr<cairo_surface_t> badge)
    {
        if (m_lockScreen.IsLocked() || !m_notificationServer.Allows("name:kohiko"))
            return;
        constexpr std::uint32_t kEmojiCopyNotificationId = 0x80000001u;
        const bool isKaomoji = category == static_cast<int>(EmojiCategory::Kaomoji);
        const std::string title = isKaomoji ? text : (label.empty() ? text : label);
        const std::string icon = isKaomoji ? "edit-copy" : "dialog-information";
        m_notifications.Post(
            "Copied to clipboard",
            FocusedMonitor().Geometry(),
            std::chrono::milliseconds(1500),
            title,
            icon,
            std::move(badge),
            kEmojiCopyNotificationId);
    });
    m_powerMenu.Configure(m_config);
    m_lockScreen.Configure(m_config);
    InitializeNotificationCenter();
    m_connection.SetRootMarker(kKohikoToastRelay, 1);
    m_notificationServer.Start(m_notifications, [this] { return FocusedMonitor().Geometry(); });
    m_idleWatcher.Initialize(m_connection.GetDisplay());
    m_sleepInhibitor.Initialize();
    m_appDirWatcher.Initialize();
    m_sessionLockBridge.Initialize();

    // Every monitor already exists with its geometry/starting
    // workspace assigned by this point (m_monitors.Initialize() ran
    // earlier in this same function), so the very first render
    // already has everything ResolveFor() needs - no separate
    // "initial paint" special case beyond just calling this once,
    // here, the same way every later re-render (workspace switch,
    // topology change, config reload - see those call sites) does.
    m_wallpaperManager.Configure(m_config);
    m_wallpaperManager.ApplyToRoot(m_connection, m_monitors);

    // Relays LockScreen's own state to logind's SetLockedHint() -
    // fires for every trigger (keybind, kohikoctl, suspend/startup
    // config, or an external session-lock request below), since they
    // all funnel through LockScreen::Lock()/Unlock() already. See
    // SessionLockBridge.h. Also maintains LockRecovery's own crash
    // marker here, for the same reason and via the same single
    // funnel - see LockRecovery.h.
    m_lockScreen.SetLockStateChangedCallback(
        [this](bool locked)
        {
            if (locked)
            {
                m_notifications.SetLocked(true);
                CloseEmojiPicker();
                CloseLauncher(false);
                m_notepad.FlushSave();
                CloseNotepad();
                m_powerMenu.Close();
            }
            else
            {
                std::vector<Rect> outputs;
                for (const auto& monitor : m_monitors.All())
                    outputs.push_back(monitor->Geometry());
                m_notifications.SetLocked(false, FocusedMonitor().Geometry(), outputs);
                m_wallpaperManager.ApplyToRoot(m_connection, m_monitors, /*forceRerender=*/false, /*refreshRoot=*/true);
                if (FocusFollowsMouse())
                    UpdateFocusedMonitorFromPointer(m_connection.QueryPointer());
                FocusNextAvailableOn(FocusedMonitor(), true);
            }
            m_sessionLockBridge.NotifyLocked(locked);

            if (locked)
                LockRecovery::NoteLocked();
            else
                LockRecovery::NoteUnlocked();
        });

    // The other direction: `loginctl lock-session`/an equivalent
    // external request reaches Kohiko's own real lock screen, exactly
    // like every other way of locking it - never a second/duplicate
    // lock screen, never a separate authentication path. See
    // SessionLockBridge.h.
    m_sessionLockBridge.SetLockRequestedCallback(
        [this]()
        {
            LockSession();
        });

    // Suspend integration without needing a DBus/logind sleep-signal
    // dependency: Kohiko itself is what spawns the suspend command
    // (see PowerMenu), so it locks the screen *before* issuing it
    // rather than trying to detect the resume afterward. Since
    // suspend just freezes the whole machine - X server, this
    // process, and every active grab included - and resumes it
    // exactly as it was, "lock right before suspending" and "lock
    // screen is already there the instant it wakes back up" end up
    // being the same thing, with no separate wake-detection code
    // needed at all. Whether this actually locks is governed by
    // lockscreen.after - see LockScreenAutoOnSuspend()'s own comment.
    m_powerMenu.SetSuspendCallback(
        [this]()
        {
            if (LockScreenAutoOnSuspend())
                LockSession();
        });

    // LockRecovery::WasLockedAtLastExit() covers a case config alone
    // can't: the *previous* Kohiko process ended - crashed, was
    // killed, or lost power - without ever unlocking. Confirmed live:
    // without this, that resumes into a completely exposed desktop,
    // no lock screen anywhere, nothing on screen to say anything went
    // wrong. See LockRecovery.h. Checked first, but order doesn't
    // actually matter - Lock() is a safe no-op if already locked, so
    // it makes no difference which of this or the config-driven check
    // just below actually does the locking when both apply.
    if (LockRecovery::WasLockedAtLastExit())
    {
        Logger::Info("the screen was locked when the previous session ended unexpectedly - locking again");
        LockSession();
    }

    // lockscreen.after=always additionally locks once right here, at
    // startup - covering a freshly started or just-restarted session
    // the same way "suspend"/"always" already cover a resume. A no-op
    // for an account with no password configured, same as every other
    // call to Lock() - see its own comment.
    if (LockScreenAutoOnStartup())
        LockSession();

    m_windowRules = LoadWindowRules(m_config);

    m_keyboard.Configure(m_config);
    m_mouse.Configure(m_config);

     m_fileManager =
    m_config.GetString(
        "launcher.file_manager",
        "default");

    m_ipc.Start(
        IpcSocketPath(),
        [this](const std::string& request)
        {
            return HandleIpcCommand(request);
        });

    // Keyboard layouts are applied via setxkbmap (real XKB groups),
    // not anything Kohiko's own KeyboardManager tracks - that's what
    // makes typing in any listed language work in every window, not
    // just ones Kohiko manages, and it's why Super+H/J/K/L etc. never
    // needed special-casing for non-English layouts in the first
    // place: KeyboardManager grabs by physical keycode (see its class
    // comment), and a keycode means the same physical key no matter
    // which XKB group is currently active.
    ApplyKeyboardLayouts();

    // Adopt whatever a previous window manager (or no window manager
    // at all) left mapped, before autostart adds anything new - see
    // AdoptExistingWindows()'s own comment for why this needs
    // m_windowRules/monitors/bars already set up, which by this point
    // in Initialize() they are.
    AdoptExistingWindows();

    // Autostart programs launch exactly once here, after the bar/tray/
    // launcher above are already up, so anything they immediately try
    // to dock (a tray icon, a notification) has somewhere to land.
    RunAutostart();

    RefreshMonitorWorkAreas();
    Arrange();

    // Nothing has generated a MotionNotify/EnterNotify yet at this
    // point, so m_monitors.Focused() is still whatever Detect() fell
    // back to (Primary()) - which is wrong whenever the pointer
    // already happens to be sitting over a *different* monitor when
    // Kohiko starts. An empty monitor especially has nothing on it to
    // move over or enter, so without this, that monitor would stay
    // "unfocused" - unable to receive a keybind-launched window, etc,
    // even though it's exactly where the pointer already is - until
    // the pointer physically moves. Querying it directly here instead
    // of waiting for an event fixes that for the actual, common case
    // of "start Kohiko while the pointer is already on a monitor
    // that's still empty." Also reconciles *window* focus the same
    // way: AdoptExistingWindows() above focuses each surviving window
    // in turn as it re-manages them (same as any freshly opened
    // window), so whichever one happened to be last in the root's own
    // child z-order is what ends up focused - not whatever the pointer
    // is actually resting over, and not necessarily whatever was
    // focused before Kohiko last exited either, since nothing records
    // that. See SyncFocusToPointer()'s own comment.
    SyncFocusToPointer();
}

const SessionWindowState* WindowManager::ConsumeSessionRecord(WindowID id)
{
    // SessionStore matches on the raw X11 window ID, and X11 recycles
    // them: a client that reconnects gets the same resource-id range
    // back, and so - verified, the same program launched three times in
    // a row got window 0x200001 every time - the same window ID. The
    // saved records are keyed by IDs from the PREVIOUS run, so without
    // this a brand-new, unrelated window that merely landed on a
    // recycled ID would inherit some dead window's workspace, floating
    // and fullscreen state - and, with session.restore_priority=session,
    // even override its window rules.
    //
    // A saved record is therefore only meaningful for a window that was
    // already alive when Kohiko started (AdoptExistingWindows() notes
    // exactly those), and only for the first time Manage() looks at it.
    if (m_sessionRestoreIds.erase(id) == 0)
        return nullptr;

    return m_session.Find(id);
}

void WindowManager::AdoptExistingWindows()
{
    // Direct children of the root, bottom-to-top - exactly what a
    // previous window manager (or a bare X session with none at all)
    // left mapped. Manage() itself already re-checks override-redirect,
    // dock-type, and Kohiko's own bar/launcher/notepad windows - the
    // one thing specific to *this* path is map_state: a normal
    // MapRequest never fires for a window that isn't trying to become
    // visible, but a blind scan of root's children can turn up
    // withdrawn/iconified ones too, and those get nothing from being
    // pulled into the tiling layout right now.
    for (::Window child : m_connection.QueryChildren(m_connection.Root()))
    {
        XWindowAttributes attrs{};

        if (!m_connection.GetWindowAttributes(child, attrs))
            continue;

        if (attrs.override_redirect)
            continue;

        // A window sitting on a workspace that wasn't the active one
        // when Kohiko last exited is unmapped at the X level too -
        // that's Kohiko's own doing (see Arrange()), not the client
        // withdrawing - so a saved Session Restore record for it
        // means it should be adopted right alongside every genuinely
        // viewable window. Only a window with *neither* a saved
        // record nor a viewable map_state gets skipped here, which is
        // exactly "avoid managing... [things not meant to be managed]"
        // for the plain (no previous Kohiko session at all) adoption
        // case this otherwise is.
        bool hasSessionRecord = m_session.Find(child) != nullptr;

        if (attrs.map_state != IsViewable && !hasSessionRecord)
            continue;

        // Session Restore applies to exactly these windows: ones that
        // already existed when Kohiko started. See ConsumeSessionRecord().
        if (hasSessionRecord)
            m_sessionRestoreIds.insert(child);

        Manage(child, false, true);
    }
}

void WindowManager::Shutdown()
{
    CloseEmojiPicker();
    m_notepad.FlushSave();
    m_session.Save(m_repository.All(), m_monitors, m_workspaces);

    m_ipc.Stop();
    m_connection.SetRootMarker(kKohikoToastRelay, 0);
    m_tray.Shutdown();

    for (auto& [monitor, bar] : m_bars)
        bar->Hide();

    // Unconditionally, regardless of whether still locked at this
    // exact moment - this is a *clean* exit, so there's no crash for
    // the next startup to recover from. Without this, deliberately
    // quitting while locked would leave the marker behind, and the
    // next, entirely fresh login would come up pre-locked for no
    // reason. See LockRecovery.h.
    LockRecovery::NoteUnlocked();
}

bool WindowManager::IsRunning() const
{
    return m_running;
}

EventDispatcher& WindowManager::Dispatcher()
{
    return m_dispatcher;
}

IPCServer& WindowManager::Ipc()
{
    return m_ipc;
}

ScreenSaverInhibitor& WindowManager::SleepInhibitor()
{
    return m_sleepInhibitor;
}

AppDirWatcher& WindowManager::AppWatcher()
{
    return m_appDirWatcher;
}

void WindowManager::HandleAppDirChanged()
{
    if (m_appDirWatcher.Poll())
        m_launcher.ReloadDesktopEntries(false);
}

SessionLockBridge& WindowManager::LockBridge()
{
    return m_sessionLockBridge;
}

WallpaperManager& WindowManager::Wallpaper()
{
    return m_wallpaperManager;
}

void WindowManager::HandleWallpaperFileChanged()
{
    // forceRerender=true: Poll() having reported a real change means
    // the *file's contents* changed, not necessarily which path/mode
    // ResolveFor() returns for any monitor (typically neither did,
    // since this is the same file at the same path) - ApplyToRoot()'s
    // own "skip if nothing resolved differently" fast path (0.20.6)
    // would otherwise see an unchanged path/mode/geometry and
    // incorrectly treat an actual on-disk edit as nothing to do. See
    // ApplyToRoot()'s own comment.
    if (m_wallpaperManager.Poll())
    {
        m_wallpaperManager.ApplyToRoot(m_connection, m_monitors, /*forceRerender=*/true);
        if (m_lockScreen.IsLocked()) m_lockScreen.Reposition(m_monitors, m_wallpaperManager);
    }
}

void WindowManager::Tick()
{
    if (m_animator.Active())
        m_animator.Step(m_connection);

    if (m_launcher.IsOpen())
        m_launcher.Blink();

    if (m_notepad.IsOpen())
        m_notepad.Blink();

    m_lockScreen.Tick();
    CheckIdleTimeoutLock();
    CheckSleepInhibition();

    UpdatePanelStatus();
}

std::optional<std::chrono::steady_clock::time_point> WindowManager::NextXEmbedDeadline() const
{
    std::optional<std::chrono::steady_clock::time_point> earliest;

    for (const PendingXEmbedWindow& pending : m_pendingXEmbedWindows)
    {
        if (!earliest || pending.deadline < *earliest)
            earliest = pending.deadline;
    }

    return earliest;
}

void WindowManager::CheckPendingXEmbedWindows()
{
    if (m_pendingXEmbedWindows.empty())
        return;

    std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();

    // Collect the ids to force-manage first, erasing every entry
    // that's either resolved (docked) or timed out from the pending
    // list in one pass, *then* call Manage() on whatever's left over -
    // Manage() only ever adds to m_pendingXEmbedWindows, never removes
    // from it, so there's no reentrancy hazard in calling it once this
    // loop is done looking at the vector, but doing so *during* the
    // loop (invalidating iterators into the same vector Manage() might
    // otherwise touch) would be asking for trouble for no benefit.
    std::vector<PendingXEmbedWindow> toManage;

    for (auto it = m_pendingXEmbedWindows.begin(); it != m_pendingXEmbedWindows.end(); )
    {
        // Belt-and-suspenders alongside HandleClientMessage()'s own
        // immediate cleanup on a successful dock - see that function's
        // comment for why both exist rather than relying on just one.
        if (m_tray.IsDocked(it->id))
        {
            it = m_pendingXEmbedWindows.erase(it);
            continue;
        }

        if (now < it->deadline)
        {
            ++it;
            continue;
        }

        toManage.push_back(*it);
        it = m_pendingXEmbedWindows.erase(it);
    }

    for (const auto& pending : toManage)
    {
        const auto id = pending.id;
        // The window may have been destroyed in the interval between
        // being marked pending and this deadline - HandleDestroyNotify
        // already removes it from m_pendingXEmbedWindows when that
        // happens, so reaching here with a since-destroyed id should
        // be impossible, but GetWindowAttributes()'s own bool return
        // is a cheap, direct liveness check to lean on rather than
        // trust that invariant blindly - the same defensive style
        // Manage() already uses it with for override-redirect.
        XWindowAttributes attrs{};
        if (m_connection.GetWindowAttributes(id, attrs))
            Manage(id, true, pending.adopted);
    }
}

void WindowManager::PublishCurrentDesktop()
{
    const int desktop = FocusedWorkspaceId() - 1;
    if (desktop == m_publishedDesktop)
        return;
    m_publishedDesktop = desktop;
    m_connection.SetCardinal(m_connection.Root(), m_atoms.NET_CURRENT_DESKTOP, desktop);
}

void WindowManager::AssignWindowWorkspace(ManagedWindow* window, int id)
{
    window->SetWorkspace(id);
    m_connection.SetCardinal(window->Id(), m_atoms.NET_WM_DESKTOP, id - 1);
}

std::optional<std::chrono::steady_clock::time_point> WindowManager::NextModalDeadline() const
{
    return m_notepad.NextSaveDeadline();
}

void WindowManager::ServiceModalDeadlines(std::chrono::steady_clock::time_point now)
{
    if (auto saveAt = m_notepad.NextSaveDeadline(); saveAt && now >= *saveAt)
        m_notepad.FlushSave();
}

void WindowManager::LockSession()
{
    if (m_lockScreen.IsLocked())
        return;
    CloseEmojiPicker();
    m_notepad.FlushSave();
    for (const auto& [monitor, bar] : m_bars)
        bar->Hover({-1, -1});
    m_lockScreen.Lock(m_monitors, m_wallpaperManager);
}

void WindowManager::CheckIdleTimeoutLock()
{
    // Same full opt-out lockscreen.after=never already gives the
    // manual lock command - see LockScreenManualAllowed()'s own
    // comment. Already-locked is its own quick exit rather than an
    // error: this runs roughly once a second the entire time Kohiko
    // is up (see Tick()), so "still idle, still locked" is by far the
    // most common case once idle-timeout locking has actually fired.
    if (!m_idleWatcher.Available() || m_lockScreen.IsLocked() || !LockScreenManualAllowed())
        return;

    int minutes = m_config.GetInt("lockscreen.idle_timeout_minutes", 0);

    if (minutes <= 0)
        return;

    if (m_idleWatcher.IdleTime(m_connection.GetDisplay()) >= std::chrono::minutes(minutes))
        LockSession();
}

bool WindowManager::IsAnyVisibleWindowFullscreen() const
{
    for (ManagedWindow* window : m_repository.All())
        if (window->IsFullscreen() && !window->Hints().minimized && IsWorkspaceVisible(window->Workspace()))
            return true;

    return false;
}

void WindowManager::CheckSleepInhibition()
{
    if (!m_config.GetBool("general.inhibit_sleep_during_playback", true))
        return;

    bool shouldInhibit = m_sleepInhibitor.AnyActiveInhibit() || IsAnyVisibleWindowFullscreen();

    if (!shouldInhibit)
        return;

    // Simply keeps telling the X server "activity just happened" -
    // this is exactly what actual keyboard/mouse input would do, so
    // it resets the exact same idle counter DPMS's own power-down
    // timers are driven by, without ever touching DPMS's
    // configuration (enabled/disabled, or its timeouts) at all. The
    // instant shouldInhibit above goes back to false - the video
    // stops, the fullscreen window closes, every Inhibit() cookie is
    // released - this function simply stops being called, and
    // whatever idle time has genuinely elapsed since resumes counting
    // completely normally toward the display's real timeout.
    XResetScreenSaver(m_connection.GetDisplay());
}

bool WindowManager::HasActiveAnimation() const
{
    return m_animator.Active();
}

void WindowManager::ShowPopupNotification(const std::string& text)
{
    if (m_notificationServer.Allows("name:kohiko"))
        m_notifications.Post(text, FocusedMonitor().Geometry());
}

void WindowManager::InitializeNotificationCenter()
{
    // Same palette PowerMenu::Configure() already uses (see that
    // function's own comment) - "visually integrated with Kohiko", per
    // the spec, means reading as the same visual family as the rest of
    // the window manager's own UI, not introducing a second one.
    UiTheme theme = UiTheme::From(m_config);

    m_notifications.Initialize(
        m_connection.GetDisplay(),
        m_connection.Screen(),
        m_connection.Root(),
        NativeFont(m_config),
        theme);
    m_notificationServer.Configure(NotificationPreferences::From(m_config), {});
}

// --- X11 event handlers -----------------------------------------------------

void WindowManager::HandleMapRequest(const XMapRequestEvent& event)
{
    if (auto* window = m_repository.Get(event.window))
    {
        if (window->Hints().minimized)
            ChangeState(window, 0, m_atoms.NET_WM_STATE_HIDDEN);
        return;
    }
    Manage(event.window);
}

void WindowManager::HandleConfigureRequest(const XConfigureRequestEvent& event)
{
    ManagedWindow* window = m_repository.Get(event.window);

    if (!window || (window->IsFloating() && !window->Expanded()))
    {
        // Start from whatever this window's geometry actually is right
        // now (falling back to the request itself if it isn't managed
        // yet) and only overwrite the fields this particular request
        // actually asked to change - a client resizing without moving,
        // say, shouldn't have its untouched x/y treated as "0,0" just
        // because CWX/CWY weren't set this time.
        Rect requested =
            window
                ? window->Geometry()
                : Rect{event.x, event.y, static_cast<int>(event.width), static_cast<int>(event.height)};

        if (event.value_mask & CWX)      requested.x      = event.x;
        if (event.value_mask & CWY)      requested.y      = event.y;
        if (event.value_mask & CWWidth)  requested.width  = event.width;
        if (event.value_mask & CWHeight) requested.height = event.height;

        // Geometry Rule: a floating client's own ConfigureRequest is
        // honoured - that's what makes it "floating" - but never at
        // the cost of letting it place itself off-screen. Clamped
        // right here, before it ever reaches X11, exactly like every
        // other geometry-then-apply site in this file - against its
        // own monitor, not always Primary(), so a floating window on
        // a secondary monitor can't be resized/moved out past *that*
        // monitor's edge just because Primary() happens to be bigger.
        Monitor* owner = window ? MonitorShowing(window->Workspace()) : nullptr;
        Monitor& monitorRef = owner ? *owner : FocusedMonitor();
        const Rect& monitor = monitorRef.Geometry();
        int borderWidth = window ? window->BorderWidth() : static_cast<int>(event.border_width);
        Rect clamped = requested.ClampedTo(monitor, borderWidth);

        XWindowChanges changes{};
        changes.x = clamped.x;
        changes.y = clamped.y;
        changes.width = clamped.width;
        changes.height = clamped.height;
        changes.border_width = event.border_width;
        changes.sibling = event.above;
        changes.stack_mode = event.detail;

        if (!window)
            m_connection.ConfigureWindowRaw(event.window, changes, static_cast<unsigned int>(event.value_mask));
        else if (clamped != window->Geometry())
        {
            // A toolkit's CWStackMode must not bypass the shared ordering.
            window->SetGeometry(clamped);
            window->SetFloatingGeometry(clamped);
            m_connection.MoveResizeWindow(window->Id(), clamped);
            Restack();
        }
        else
            m_connection.SendConfigureNotify(event.window, clamped, window->DisplayBorder());
        return;
    }

    // Tiled: we own the geometry - acknowledge with what it actually
    // is so the client doesn't sit waiting for a reply.
    const Rect& actual = window->Geometry();
    m_connection.SendConfigureNotify(event.window, actual, window->DisplayBorder());
    if (window->Expanded() || window->IsFullscreen())
        return;

    // A client that just asked for something *other* than what it's
    // actually getting - TLauncher re-asserting its own preferred size
    // mid-session is the reliable reproducer, e.g. right after its
    // "restart to finish updating" flow swaps in a smaller splash/
    // loading layout and tries to shrink to fit it - may well have
    // already speculatively repainted itself at the size it asked for,
    // before this refusal ever reaches it. Nothing about the window's
    // real geometry changed here, so the server has no reason to
    // generate an Expose on its own - without one, whatever the client
    // already drew over its old content just sits there, orphaned in a
    // corner of the real (unchanged, still fully tiled) window, which
    // is exactly the "opens crooked" look. Only forcing this when the
    // request actually asked for something different keeps it free for
    // a well-behaved client that only ever confirms the size it
    // already has.
    bool askedForSomethingElse =
        ((event.value_mask & CWX)      && event.x      != actual.x) ||
        ((event.value_mask & CWY)      && event.y      != actual.y) ||
        ((event.value_mask & CWWidth)  && event.width  != actual.width) ||
        ((event.value_mask & CWHeight) && event.height != actual.height);

    if (!askedForSomethingElse)
        return;

    m_connection.ClearArea(event.window);

    // Window Misbehavior Detection: a ConfigureRequest conflict on its
    // own isn't proof of anything - a client resizing itself once as
    // part of normal startup is completely ordinary. What actually
    // indicates a client fighting its tiled geometry is this
    // happening *repeatedly* in the same tile (repeated resize
    // attempts / a ConfigureRequest loop), which is exactly what
    // TilingMisbehaviorCount() accumulates - reset back to zero every
    // time this window is freshly tiled (TryTile()) or the fallback
    // below actually fires, so it only ever measures how the window
    // is behaving in its *current* placement.
    if (!window->IsTiled())
        return; // fullscreen/scratchpad ConfigureRequest handling is unrelated to tiling fit

    window->RegisterTilingMisbehavior();

    int threshold = m_config.GetInt("general.tiling_misbehavior_threshold", 3);

    if (threshold > 0 && window->TilingMisbehaviorCount() >= threshold)
        ApplyTilingMisbehaviorFallback(window);
}

void WindowManager::HandleUnmapNotify(const XUnmapEvent& event)
{
    ManagedWindow* window = m_repository.Get(event.window);

    if (!window)
        return;

    if (!event.send_event && window->ConsumeIgnoredUnmap())
        return;

    m_connection.ClearClientDesktopProperties(m_atoms, event.window);
    Unmanage(event.window);
}

void WindowManager::HandleDestroyNotify(const XDestroyWindowEvent& event)
{
    if (m_repository.Contains(event.window))
        Unmanage(event.window);

    // The window is gone, so its X11 ID is free to be handed to some
    // unrelated future window - make sure a restore candidate can't
    // outlive it. See ConsumeSessionRecord().
    m_sessionRestoreIds.erase(event.window);

    // A window can be destroyed while still only provisionally
    // pending a dock (see Manage()'s own comment on
    // m_pendingXEmbedWindows) - never having reached m_repository at
    // all, so the check above alone wouldn't catch it. Without this,
    // a destroyed-before-timeout window's now-stale id would sit in
    // the pending list until its deadline, then fail
    // GetWindowAttributes()'s liveness check in
    // CheckPendingXEmbedWindows() and get silently dropped anyway -
    // harmless today, but only because that liveness check exists as
    // a second line of defense; cleaning up here, at the actual
    // source event, is the more direct fix.
    std::erase_if(m_pendingXEmbedWindows,
        [&event](const PendingXEmbedWindow& pending) { return pending.id == event.window; });

    const bool trayIcon = m_tray.IsDocked(event.window);
    m_tray.HandleWindowDestroyed(event.window);
    if (trayIcon) UpdatePanelStatus();
}

void WindowManager::HandleEnterNotify(const XCrossingEvent& event)
{
    if (m_lockScreen.IsLocked() || event.detail == NotifyInferior)
        return;

    bool pointerActuallyMoved =
        (event.x_root != m_lastPointerX || event.y_root != m_lastPointerY);

    m_lastPointerX = event.x_root;
    m_lastPointerY = event.y_root;

    // Rearranging the tiled layout can put a different window under an
    // unmoved cursor, which X11 *also* reports as EnterNotify - as can
    // starting/ending a pointer grab (e.g. MouseManager's Super+drag).
    // Only treat this as "the user moved the mouse here" if it's a
    // normal crossing and the coordinates actually changed.
    if (event.mode != NotifyNormal || !pointerActuallyMoved)
        return;

    // Multi-monitor: the pointer crossing into *any* window (even one
    // on the same monitor) is as good a signal as the ambient
    // MotionNotify tracking in HandlePointerMotion() is for bare
    // desktop - update here too so a crossing between two monitors is
    // noticed the instant it happens, not on the next bit of ambient
    // motion over background.
    UpdateFocusedMonitorFromPointer(Point(event.x_root, event.y_root));

    // The Launcher/Notepad/PowerMenu hold input focus - a background
    // window happening to be under the pointer must not steal it back.
    if (ActiveModalWindow() != None)
        return;

    if (!FocusFollowsMouse())
        return;

    ManagedWindow* window = m_repository.Get(event.window);

    if (window && !window->Focused())
        Focus(event.window);
}

void WindowManager::HandlePointerMotion(const XMotionEvent& event)
{
    if (m_lockScreen.IsLocked())
        return;

    m_lastPointerX = event.x_root;
    m_lastPointerY = event.y_root;

    // Purely the "gliding over bare desktop between two monitors"
    // case - see the class comment and XConnection::
    // BecomeWindowManager(). Crossing into an actual window is already
    // covered by HandleEnterNotify() above; this just fills the one
    // gap that leaves (a single root window spans every monitor, so
    // there's no window-boundary crossing to catch mid-glide).
    UpdateFocusedMonitorFromPointer(Point(event.x_root, event.y_root));
}

void WindowManager::UpdateFocusedMonitorFromPointer(const Point& pointer)
{
    if (m_lockScreen.IsLocked() || ActiveModalWindow() != None)
        return;

    Monitor* under = m_monitors.Containing(pointer);

    // No monitor claims this exact point (can happen transiently
    // mid-hotplug, or right at a pixel just past every monitor's
    // edge) - nothing sane to do, leave focus exactly where it was.
    if (!under || under == m_monitors.Focused())
        return;

    FocusMonitor(*under);
}

bool WindowManager::FocusFollowsMouse() const
{
    return m_config.GetBool("general.focus_follows_mouse", true);
}

WindowID WindowManager::ActiveModalWindow() const
{
    if (m_emojiPicker.IsOpen() && m_emojiPicker.HasKeyboardFocus())
        return m_emojiPicker.WindowId();
    if (m_launcher.IsOpen())
        return m_launcher.WindowId();
    if (m_notepad.IsOpen())
        return m_notepad.WindowId();
    if (m_powerMenu.IsOpen())
        return m_powerMenu.WindowId();
    return None;
}

ManagedWindow* WindowManager::PointerFocusTarget(Monitor* requiredMonitor, Point* pointerOut)
{
    ::Window child = None;
    const Point pointer = m_connection.QueryPointer(&child);
    if (pointerOut)
        *pointerOut = pointer;

    ManagedWindow* candidate = FocusTarget(m_repository.Get(child));
    if (!candidate)
        return nullptr;

    if (requiredMonitor)
    {
        if (candidate->IsScratchpad())
            return candidate->Monitor() == requiredMonitor->Id() ? candidate : nullptr;
        Workspace* active = requiredMonitor->ActiveWorkspace();
        return (active && candidate->Workspace() == active->Id()) ? candidate : nullptr;
    }

    return candidate;
}

void WindowManager::SyncFocusToPointer()
{
    if (m_lockScreen.IsLocked())
        return;

    Point pointer{};
    ManagedWindow* window = FocusFollowsMouse()
        ? PointerFocusTarget(nullptr, &pointer)
        : nullptr;
    if (!FocusFollowsMouse())
        pointer = m_connection.QueryPointer();

    m_lastPointerX = pointer.x;
    m_lastPointerY = pointer.y;

    if (ActiveModalWindow() != None)
        return;

    // Same reasoning as HandlePointerMotion()/HandleEnterNotify() -
    // keeps *monitor* focus honest too, in case this is called (session
    // restore, in particular) before anything else ever has been.
    UpdateFocusedMonitorFromPointer(pointer);

    if (!FocusFollowsMouse())
        return;

    if (window && !window->Focused())
        Focus(window->Id(), false);
}

bool WindowManager::ProtectPointerFocusFrom(ManagedWindow* window)
{
    if (!window || window->FocusSerial() || window->Parent() || window->Hints().modal ||
        !FocusFollowsMouse())
        return false;

    auto* under = PointerFocusTarget();
    return under && under != window;
}

void WindowManager::HandleFocusIn(const XFocusChangeEvent& event)
{
    if (event.mode != NotifyNormal || m_lockScreen.IsLocked())
        return;
    if (WindowID modal = ActiveModalWindow(); modal != None)
    {
        if (event.window != modal && m_connection.CurrentFocus() == event.window)
            m_connection.SetInputFocus(modal);
        return;
    }
    auto* client = m_repository.Get(event.window);
    if (!client || client->Focused())
        return;
    // Ignore queued FocusIn events superseded by our own more recent
    // request. Never bounce focus between clients on stale notifications.
    if (m_connection.CurrentFocus() != event.window)
        return;
    if (ProtectPointerFocusFrom(client))
    {
        if (auto* previous = FocusTarget(m_repository.Focused()))
            Focus(previous->Id(), false);
        else
            SyncFocusToPointer();
    }
    else if (auto* target = FocusTarget(client))
        Focus(target->Id());
    else
        FocusNextAvailable();
}

void WindowManager::HandlePropertyNotify(const XPropertyEvent& event)
{
    if (event.window == m_connection.Root() &&
        m_wallpaperManager.HandleRootPropertyNotify(m_connection, m_monitors, event))
        return;

    // The identity a window rule selects on is read when the window is
    // first managed. A client that sets or changes it afterwards (rare,
    // but legal) would otherwise leave Kohiko holding the old value
    // forever - and the chooser would then write a rule for a window
    // that no longer exists in that form.
    if (event.atom == XA_WM_HINTS)
    {
        if (auto* window = m_repository.Get(event.window))
        {
            auto* hints = XGetWMHints(m_connection.GetDisplay(), event.window);
            window->SetUrgent(hints && (hints->flags & XUrgencyHint));
            if (hints) XFree(hints);
            UpdateAllBars();
        }
        return;
    }
    if (event.atom == m_atoms.NET_WM_STATE || event.atom == XA_WM_TRANSIENT_FOR)
    {
        auto* window = m_repository.Get(event.window);
        if (!window)
            return;
        if (event.atom == XA_WM_TRANSIENT_FOR)
        {
            WindowID parent = None;
            m_connection.GetTransientFor(event.window, parent);
            SetTransientParent(window, parent);
            Restack();
            ReconcileFocus();
        }
        else
        {
            auto states = m_connection.ReadStates(m_atoms, window->Id());
            if (std::find(states.begin(), states.end(), m_atoms.NET_WM_STATE_FULLSCREEN) != states.end() &&
                ResolveWindowRules(RuleIdentityOf(*window)).denyFullscreen)
            {
                std::erase(states, m_atoms.NET_WM_STATE_FULLSCREEN);
                m_connection.WriteStates(m_atoms, window->Id(), states);
            }
            ApplyState(window, states);
        }
        return;
    }

    if (event.atom == XA_WM_CLASS ||
        event.atom == m_atoms.WM_WINDOW_ROLE ||
        event.atom == m_atoms.NET_WM_WINDOW_TYPE)
    {
        if (ManagedWindow* window = m_repository.Get(event.window))
            RefreshWindowIdentity(*window);

        return;
    }

    if (event.atom != m_atoms.NET_WM_NAME && event.atom != XA_WM_NAME)
        return;

    ManagedWindow* window = m_repository.Get(event.window);

    if (!window)
        return;

    window->SetTitle(m_connection.GetWindowTitle(event.window, m_atoms));

    if (window->Focused())
        UpdateAllBars();
}

void WindowManager::HandleButtonPressOnClient(const XButtonEvent& event)
{
    if (m_lockScreen.IsLocked())
        return;

    // Clicking a background window while the Launcher/Notepad is open
    // reads as "I'm done with this" - dismiss it first (as a cancel,
    // not a run) rather than leaving it visually open but no longer
    // able to receive the typing it needs focus for.
    if (m_launcher.IsOpen())
        CloseLauncher(false);

    if (m_notepad.IsOpen())
        CloseNotepad();

    if (m_emojiPicker.IsOpen())
        m_emojiPicker.SetKeyboardFocused(false);

    if (m_powerMenu.IsOpen())
        ClosePowerMenu();

    if (auto* client = m_repository.Get(event.window))
    {
        Focus(event.window);
        if (!client->Focused())
        {
            m_connection.DiscardPointerPress();
            return;
        }
    }

    m_connection.AllowReplayPointer();
}

void WindowManager::HandleExpose(const XExposeEvent& event)
{
    if (event.count != 0)
        return;

    if (Bar* bar = BarWindowMatching(event.window))
        // forceFullRepaint=true: an Expose event means some region of
        // this window was just uncovered, and X11 makes no guarantee
        // about what's left there - Redraw()'s own state comparison
        // only knows whether the bar's *logical* state changed, not
        // whether the window's actual pixels are still trustworthy,
        // so relying on it here specifically would leave whatever was
        // exposed (most of the bar, if nothing else happened to change
        // at the same moment) stale or blank. See Redraw()'s own
        // comment.
        bar->Redraw(/*forceFullRepaint=*/true);
    else if (event.window == m_launcher.WindowId())
        m_launcher.HandleExpose();
    else if (event.window == m_notepad.WindowId())
        m_notepad.HandleExpose();
    else if (event.window == m_emojiPicker.WindowId())
        m_emojiPicker.HandleExpose();
    else if (event.window == m_powerMenu.WindowId())
        m_powerMenu.HandleExpose();
    else if (event.window == m_lockScreen.WindowId())
        m_lockScreen.HandleExpose();
    else if (m_notifications.OwnsWindow(event.window))
        m_notifications.HandleExpose(event.window);
}

void WindowManager::HandleClientMessage(const XClientMessageEvent& event)
{
    if (::Window dockedIcon = m_tray.HandleClientMessage(event))
    {
        // The window might already be sitting in a BSP tile if
        // Manage()'s own timeout fallback (CheckPendingXEmbedWindows())
        // gave up on it before this (in this scenario, unusually slow)
        // dock request finally arrived - DockIcon() (already run, by
        // the time HandleClientMessage() above returns) reparents and
        // maps unconditionally, regardless of any of that, so cleaning
        // up whatever tiling state might exist is this function's job.
        // Unmanage() only ever touches Kohiko's own bookkeeping (the
        // BSP slot, the repository entry, focus) - never anything
        // through X11 on the window itself - so calling it here, after
        // DockIcon() has already reparented the same window elsewhere,
        // is safe: there's nothing in Unmanage() that assumes the
        // window is still where it was.
        if (m_repository.Contains(dockedIcon))
        {
            m_connection.ClearClientDesktopProperties(m_atoms, dockedIcon);
            Unmanage(dockedIcon);
        }

        // No longer a candidate for the timeout fallback either, if it
        // was one - redundant with CheckPendingXEmbedWindows()'s own
        // m_tray.IsDocked() check (belt-and-suspenders, see that
        // function's comment), but doing it here too means a
        // just-docked icon can't sit forgotten in the pending list for
        // up to a second doing nothing before that sweep notices.
        std::erase_if(m_pendingXEmbedWindows,
            [dockedIcon](const PendingXEmbedWindow& pending) { return pending.id == dockedIcon; });
        UpdatePanelStatus();
    }

    auto* window = m_repository.Get(event.window);
    if (!window || event.format != 32)
        return;
    if (event.message_type == m_atoms.NET_WM_STATE)
        ChangeState(window, event.data.l[0], event.data.l[1], event.data.l[2]);
    else if (event.message_type == m_atoms.WM_CHANGE_STATE && event.data.l[0] == IconicState)
        ChangeState(window, 1, m_atoms.NET_WM_STATE_HIDDEN);
    else if (event.message_type == m_atoms.NET_ACTIVE_WINDOW)
    {
        if (m_lockScreen.IsLocked())
            return;
        // Toolkits can send a timestamped application request as soon
        // as their first window maps. Keep the same pointer policy as
        // Manage(), while allowing explicit pager activation.
        if (event.data.l[0] != 2 && ProtectPointerFocusFrom(window))
            return;
        if (window->Hints().minimized)
            ChangeState(window, 0, m_atoms.NET_WM_STATE_HIDDEN);
        if (!IsWorkspaceVisible(window->Workspace()))
            SwitchWorkspace(window->Workspace());
        Focus(window->Id());
    }
}

bool WindowManager::IsMonitorEvent(const XEvent& event) const
{
    return m_monitors.IsRandrEvent(event);
}

void WindowManager::HandleMonitorEvent(const XEvent& event)
{
    if (m_lockScreen.IsLocked())
        m_lockScreen.ResizeCover();

    // Re-enumerates outputs and reconciles the monitor list - see
    // MonitorManager::Detect(). Always followed by
    // HandleMonitorTopologyChanged() below, whether or not the
    // monitor *set* actually changed shape: a plain resolution/
    // rotation change on an already-known output still needs work
    // areas recomputed and everything re-Arrange()d against the new
    // geometry, even though no monitor was actually added or removed.
    m_monitors.HandleXEvent(event);

    Logger::Info(
        "monitor layout changed (" +
        std::to_string(m_monitors.All().size()) +
        " connected) - re-arranging");

    HandleMonitorTopologyChanged();
    PublishCurrentDesktop();
}

bool WindowManager::HandleModalKeyPress(const XKeyEvent& event)
{
    // Checked before anything else: while locked, nothing else in
    // this chain - launcher, notepad, power menu, global hotkeys via
    // KeyboardManager - should be reachable at all. In practice the
    // active XGrabKeyboard LockScreen::Lock() takes already routes
    // every KeyPress event's window to the lock screen regardless
    // (see its own header comment), but this check is what actually
    // stops Kohiko's own hotkey matching from running on it, not the
    // grab itself.
    if (m_lockScreen.IsLocked())
    {
        m_lockScreen.HandleKeyPress(event);
        return true;
    }

    const KeySym rawSym = XLookupKeysym(const_cast<XKeyEvent*>(&event), 0);
    if (m_emojiPicker.IsOpen())
    {
        if (rawSym == XK_Escape)
        {
            m_suppressEscapeUntilRelease = true;
            m_emojiEscapeKeycode = event.keycode;
            CloseEmojiPicker();
            return true;
        }
        if (m_emojiPicker.HasKeyboardFocus())
        {
            if (m_keyboard.IsGlobalShortcut(event))
                return false;
            m_emojiPicker.HandleKeyPress(event);
            return true;
        }
    }
    if (m_suppressEscapeUntilRelease && event.keycode == m_emojiEscapeKeycode)
        return true;

    if (m_launcher.IsOpen())
    {
        // A key the user bound to a global shortcut (SUPER+3 -> workspace
        // 3, ...) is not text for the Launcher: the X server only
        // delivers it to Kohiko because it was grabbed on the root
        // window, and handing it to the Launcher as well used to type
        // the digit into the search box instead of switching. Anything
        // that is not a configured shortcut - plain digits, letters,
        // Shift+letters, Enter, Escape, arrows - is still the Launcher's.
        if (m_keyboard.IsGlobalShortcut(event))
            return false;

        switch (m_launcher.HandleKeyPress(event))
        {
            case LauncherResult::Confirmed: CloseLauncher(true);  break;
            case LauncherResult::Cancelled: CloseLauncher(false); break;
            case LauncherResult::Editing:                         break;
        }

        return true;
    }

    if (m_notepad.IsOpen())
    {
        if (m_keyboard.IsGlobalShortcut(event))
            return false;

        if (m_notepad.HandleKeyPress(event) == NotepadResult::Closed)
            CloseNotepad();

        return true;
    }

    if (m_powerMenu.IsOpen())
    {
        if (m_powerMenu.HandleKeyPress(event))
            ClosePowerMenu();

        return true;
    }

    return false;
}

bool WindowManager::IsManaged(WindowID id) const
{
    return m_repository.Contains(id);
}

// --- lockscreen.after ---------------------------------------------------------

bool WindowManager::LockScreenManualAllowed() const
{
    return Utils::Lower(m_config.GetString("lockscreen.after", "suspend")) != "never";
}

bool WindowManager::LockScreenAutoOnSuspend() const
{
    std::string mode = Utils::Lower(m_config.GetString("lockscreen.after", "suspend"));
    return mode == "suspend" || mode == "always";
}

bool WindowManager::LockScreenAutoOnStartup() const
{
    return Utils::Lower(m_config.GetString("lockscreen.after", "suspend")) == "always";
}

// --- Command execution -------------------------------------------------------

void WindowManager::Execute(const Command& command)
{
    switch (command.type)
    {
        case CommandType::Exec:
        {
            std::string resolved = m_config.GetString("exec." + command.stringArg);
            Process::Spawn(resolved.empty() ? command.stringArg : resolved, m_connection.DisplayName());
            break;
        }

        case CommandType::Close:            CloseFocused();                        break;
        case CommandType::ToggleFloating:   ToggleFloating();                      break;
        case CommandType::ToggleMaximize:
            if (auto* w = m_repository.Focused(); w && !w->IsFullscreen())
                ChangeState(w, w->Maximized() ? 0 : 1, m_atoms.NET_WM_STATE_MAXIMIZED_VERT,
                            m_atoms.NET_WM_STATE_MAXIMIZED_HORZ);
            break;
        case CommandType::ToggleFullscreen: ToggleFullscreen();                    break;
        case CommandType::ScratchpadToggle: ToggleScratchpadForFocused();          break;
        case CommandType::Workspace:        SwitchWorkspace(command.intArg);       break;
        case CommandType::MoveToWorkspace:  MoveFocusedToWorkspace(command.intArg);break;
        case CommandType::FocusDirection:   FocusDirection(command.directionArg);  break;
        case CommandType::MoveDirection:    MoveFocusedDirection(command.directionArg); break;
        case CommandType::FocusCycle:       FocusCycle(command.intArg);            break;
        case CommandType::Rotate:           RotateFocused();                       break;
        case CommandType::Flip:             FlipFocused();                         break;
        case CommandType::FocusMonitor:     FocusMonitorCommand(command.stringArg);      break;
        case CommandType::MoveToMonitor:    MoveFocusedToMonitorCommand(command.stringArg); break;
        case CommandType::Reload:           ReloadConfig();                        break;
        case CommandType::Quit:             m_running = false;                     break;
        case CommandType::LauncherToggle:   ToggleLauncher();                      break;
        case CommandType::NotepadToggle:    ToggleNotepad();                       break;
        case CommandType::EmojiToggle:      OpenEmojiPicker();                     break;
        case CommandType::ChooseWindow:     ChooseWindowRuleForFocused(command.stringArg); break;
        case CommandType::Lock:

            if (LockScreenManualAllowed())
                LockSession();

            break;

        case CommandType::LauncherReload:
            m_launcher.ReloadDesktopEntries();
            m_launcher.HandleExpose();
            break;

        case CommandType::NoCommand:
        default:
            break;
    }
}

// --- MouseManager-facing API -------------------------------------------------

void WindowManager::SwapWindows(ManagedWindow* first, ManagedWindow* second)
{
    if (!first || !second)
        return;

    const Rect before = first->Geometry();
    m_workspaces.Get(first->Workspace()).Tree().Swap(first, second);

    Arrange();

    // Only the user-selected tile voted. Automatic nudges call the tree directly.
    if (auto* monitor = m_monitors.Find(first->Monitor()); monitor && !first->Expanded())
    {
        if (first->Role().empty() && !first->Parent())
            m_placement.Active().TileMoved(WindowRule::AppKeyFor(first->ClassName(), first->InstanceName()),
                                           first->Id(), first->Geometry(), monitor->WorkArea(), first->BorderWidth());
        auto choices = WindowPreferences::Position(first->Geometry(), monitor->WorkArea(), first->BorderWidth(), true);
        if (first->Geometry().CenterX() == before.CenterX()) choices.erase("tile-x");
        if (first->Geometry().CenterY() == before.CenterY()) choices.erase("tile-y");
        m_placement.Observe(*first, choices);
    }
}

void WindowManager::ResizeWindow(ManagedWindow* window, int dx, int dy)
{
    if (!window)
        return;

    m_workspaces.Get(window->Workspace()).Tree().Resize(window, dx, dy);

    Arrange();
}

void WindowManager::SetResizingCursor(bool resizing)
{
    m_cursor.SetResizing(resizing);
}

void WindowManager::BeginSwapDrag(ManagedWindow* window, const Point& cursor)
{
    if (!window || !window->IsTiled() || window->Expanded())
        return;

    m_activeDragWindow = window;
    m_dragHoverTarget = nullptr;

    const Rect& geometry = window->Geometry();
    m_dragOffsetX = cursor.x - geometry.x;
    m_dragOffsetY = cursor.y - geometry.y;
    m_dragCurrentRect = geometry;

    Restack();
    m_cursor.SetDragging(true);
}

void WindowManager::UpdateSwapDrag(ManagedWindow* window, const Point& cursor)
{
    if (!window || window != m_activeDragWindow)
        return;

    // The window "breaks off and moves with the cursor" - only its
    // position changes, and only on screen; nothing else in the tree
    // is touched until the button is released.
    m_dragCurrentRect.x = cursor.x - m_dragOffsetX;
    m_dragCurrentRect.y = cursor.y - m_dragOffsetY;

    m_connection.MoveWindowTo(window->Id(), m_dragCurrentRect.x, m_dragCurrentRect.y);

    // Highlight whichever tiled window the cursor is currently over,
    // so - per the doc's "safety feedback loop" - it's clear exactly
    // what will be swapped with before that's committed by releasing
    // the button.
    ManagedWindow* hovered = m_workspaces.Get(window->Workspace()).Tree().HitTest(cursor);

    if (hovered == window)
        hovered = nullptr;

    if (hovered == m_dragHoverTarget)
        return;

    if (m_dragHoverTarget)
        RefreshBorderColor(m_dragHoverTarget);

    m_dragHoverTarget = hovered;

    if (m_dragHoverTarget && m_dragHoverTarget->BorderWidth() > 0)
        m_connection.SetBorderColor(m_dragHoverTarget->Id(), ParseColor("general.border_color_active", "0x89b4fa"));
}

void WindowManager::EndSwapDrag(ManagedWindow* window, const Point& cursor)
{
    if (!window || window != m_activeDragWindow)
        return;

    m_cursor.SetDragging(false);

    if (m_dragHoverTarget)
        RefreshBorderColor(m_dragHoverTarget);

    ManagedWindow* target = m_workspaces.Get(window->Workspace()).Tree().HitTest(cursor);

    if (target == window)
        target = nullptr;

    Rect fromRect = m_dragCurrentRect;

    // m_dragCurrentRect tracks the cursor with a fixed grab-offset for
    // the whole drag (UpdateSwapDrag()'s own comment) - correct and
    // expected for that purpose, but it can legitimately extend
    // partially off-screen (grab a window away from its own left edge,
    // drag far enough left, and the carried rect's own left edge goes
    // negative - harmless while actually dragging, since nothing
    // renders past the screen edge regardless). Wrong as an
    // animation's *starting* rect, though, in either branch below: the
    // clipped, off-screen portion isn't "there" for the tween to
    // visibly grow out of, so its early frames render noticeably
    // smaller than they should - and in the swap case, since `target`
    // is sliding in from the opposite direction at the very same time,
    // the two can visibly fail to meet in the middle, briefly exposing
    // wallpaper neither one actually covers yet. Confirmed live under
    // Xvfb - a rapid burst of screenshots right after a drop caught
    // exactly this: the dragged window's visible edge cut off well
    // short of the screen edge, a gap of bare wallpaper where neither
    // window had caught up to yet. Clamping to the drop monitor's own
    // work area is the fully on-screen animation start this was always
    // meant to be.
    Monitor* dropMonitor = m_monitors.Containing(cursor);
    Monitor& animMonitor = dropMonitor ? *dropMonitor : FocusedMonitor();
    fromRect = fromRect.ClampedTo(animMonitor.WorkArea(), window->BorderWidth());

    // Clear the drag state *before* SwapWindows()/Arrange() run below,
    // so Arrange() is free to reposition this window like any other
    // tiled one again.
    m_activeDragWindow = nullptr;
    m_dragHoverTarget = nullptr;

    constexpr int kSwapAnimationMs = 160;

    if (target)
    {
        Rect targetFromRect = target->Geometry();

        // Arrange() (called inside SwapWindows()) immediately snaps
        // both windows to their new final rects - the two Animator
        // calls below then replay that transition visually, from
        // wherever each window actually was, instead of it happening
        // as an instant jump.
        SwapWindows(window, target);

        m_animator.Start(window, fromRect, window->Geometry(), kSwapAnimationMs);
        m_animator.Start(target, targetFromRect, target->Geometry(), kSwapAnimationMs);

        // The two windows just traded places, but the cursor stayed
        // exactly where it was released - see SyncFocusToPointer()'s
        // own comment. Whichever of the two now actually sits under
        // `cursor` (almost always `target`, since that's where this
        // drag was dropped, but not necessarily - a deeply nested
        // swap can move more of the tree around than just these two
        // rects) is what ends up focused, not whichever one happened
        // to hold focus before the drag started.
        SyncFocusToPointer();
    }
    else
    {
        // No valid drop target - snap back to exactly where it was.
        // The tree assignment was never touched during the drag, so
        // window->Geometry() still holds the original tiled rect.
        //
        Restack();
        m_animator.Start(window, fromRect, window->Geometry(), kSwapAnimationMs);
    }
}

void WindowManager::BeginFloatingDrag(ManagedWindow* window, const Point& cursor)
{
    if (!window || !window->IsFloating())
        return;

    m_dragStartMonitor = window->Monitor();
    m_activeDragWindow = window;

    const Rect& geometry = window->Geometry();
    m_dragOffsetX = cursor.x - geometry.x;
    m_dragOffsetY = cursor.y - geometry.y;
    m_dragCurrentRect = geometry;

    Restack();
    m_cursor.SetDragging(true);
}

void WindowManager::UpdateFloatingDrag(ManagedWindow* window, const Point& cursor)
{
    if (!window || window != m_activeDragWindow)
        return;

    // Follows the cursor 1:1, same as a Swap drag - just never swaps
    // anything, since there's no tile to trade places with.
    m_dragCurrentRect.x = cursor.x - m_dragOffsetX;
    m_dragCurrentRect.y = cursor.y - m_dragOffsetY;

    m_connection.MoveWindowTo(window->Id(), m_dragCurrentRect.x, m_dragCurrentRect.y);
    window->SetGeometry(m_dragCurrentRect);
    Restack();

    // Requirement 3: live monitor crossing. Whichever monitor the
    // window's center currently sits over becomes its home immediately,
    // not just once the drag ends - "drag across the boundary, it
    // belongs to the new monitor" - purely bookkeeping (workspace
    // membership) here, deliberately leaving its on-screen position
    // exactly where the cursor put it; EndFloatingDrag() is what
    // finally clamps/re-homes the geometry itself once the button is
    // released.
    Point center(m_dragCurrentRect.CenterX(), m_dragCurrentRect.CenterY());
    Monitor* under = m_monitors.Containing(center);

    if (!under || !under->ActiveWorkspace() || under->Id() == window->Monitor())
        return;

    int newWorkspaceId = under->ActiveWorkspace()->Id();

    if (window->Workspace() != newWorkspaceId)
        AssignWindowWorkspace(window, newWorkspaceId);

    window->SetMonitor(under->Id());

    // Keeps everything else consistent (bar workspace indicators,
    // `kohikoctl clients`/`monitors`, any tiled windows on the
    // source/destination workspaces reflowing to account for one
    // gaining/losing a floating window - which doesn't actually change
    // their layout, since floating windows never participate in the
    // BSP tree, but keeps Visible()'s bookkeeping honest either way)
    // without moving this window's own geometry - it's exempted from
    // ArrangeMonitor()'s positioning while m_activeDragWindow, same as
    // during a Swap drag.
    Arrange();
}

void WindowManager::EndFloatingDrag(ManagedWindow* window, const Point& cursor)
{
    if (!window || window != m_activeDragWindow)
        return;

    m_cursor.SetDragging(false);

    m_dragCurrentRect.x = cursor.x - m_dragOffsetX;
    m_dragCurrentRect.y = cursor.y - m_dragOffsetY;

    Point center(m_dragCurrentRect.CenterX(), m_dragCurrentRect.CenterY());
    Monitor* landedOn = m_monitors.Containing(center);
    Monitor& finalMonitor = landedOn ? *landedOn : FocusedMonitor();

    // Final clamp against whichever monitor it's actually landing on -
    // releasing right at (or past) an edge can't leave it partially or
    // fully off every monitor.
    Rect finalRect = m_dragCurrentRect.ClampedTo(finalMonitor.WorkArea(), window->BorderWidth());

    if (finalRect != window->FloatingGeometry())
    {
        auto choices = WindowPreferences::Position(finalRect, finalMonitor.WorkArea(), window->BorderWidth(), false);
        if (m_dragStartMonitor != finalMonitor.Id() && m_monitors.All().size() > 1)
            choices["monitor"] = finalMonitor.Name();
        m_placement.Observe(*window, choices);
    }
    window->SetGeometry(finalRect);
    window->SetFloatingGeometry(finalRect);
    window->SetMonitor(finalMonitor.Id());

    if (finalMonitor.ActiveWorkspace())
        AssignWindowWorkspace(window, finalMonitor.ActiveWorkspace()->Id());

    m_activeDragWindow = nullptr;

    Arrange();
    if (window->Focused() && &finalMonitor != &FocusedMonitor())
    {
        m_monitors.SetFocused(&finalMonitor);
        PublishCurrentDesktop();
    }
    SyncFocusToPointer();
}

void WindowManager::BeginFloatingResize(ManagedWindow* window, const Point& cursor)
{
    if (!window || !window->IsFloating())
        return;

    m_activeResizeWindow = window;
    m_resizeStartRect = window->Geometry();
    m_resizeStartCursor = cursor;

    // Whichever half of the window (horizontally and vertically) the
    // cursor grabbed decides which edge(s) move for the rest of this
    // drag - grabbing the left half resizes from the left, the right
    // half from the right, and a corner does both axes at once, the
    // same convention as dragging a border on any other floating WM.
    Point center(m_resizeStartRect.CenterX(), m_resizeStartRect.CenterY());
    m_resizeFromLeft = cursor.x < center.x;
    m_resizeFromTop  = cursor.y < center.y;

    Restack();
}

void WindowManager::UpdateFloatingResize(ManagedWindow* window, const Point& cursor)
{
    if (!window || window != m_activeResizeWindow)
        return;

    Monitor* shownOn = MonitorShowing(window->Workspace());
    Monitor& monitor = shownOn ? *shownOn : FocusedMonitor();

    Rect rect = ResizedFloatingRect(window, cursor, monitor);

    m_connection.MoveResizeWindow(window->Id(), rect);
    window->SetGeometry(rect);
    Restack();
}

void WindowManager::EndFloatingResize(ManagedWindow* window, const Point& cursor)
{
    if (!window || window != m_activeResizeWindow)
        return;

    Monitor* shownOn = MonitorShowing(window->Workspace());
    Monitor& monitor = shownOn ? *shownOn : FocusedMonitor();

    Rect rect = ResizedFloatingRect(window, cursor, monitor);

    rect = m_connection.ConstrainSize(window->Id(), rect, monitor.WorkArea(), window->BorderWidth());
    if (m_resizeFromLeft) rect.x = m_resizeStartRect.Right() - rect.width;
    if (m_resizeFromTop) rect.y = m_resizeStartRect.Bottom() - rect.height;
    rect = rect.ClampedTo(monitor.WorkArea(), window->BorderWidth());

    m_connection.MoveResizeWindow(window->Id(), rect);
    window->SetGeometry(rect);
    window->SetFloatingGeometry(rect);
    if ((cursor.x != m_resizeStartCursor.x || cursor.y != m_resizeStartCursor.y) &&
        (rect.width != m_resizeStartRect.width || rect.height != m_resizeStartRect.height))
    {
        auto size = WindowPreferences::Dimensions(rect);
        m_placement.Observe(*window, {{"size", size}, {"dimensions", size}});
    }

    m_activeResizeWindow = nullptr;

    Arrange();
    SyncFocusToPointer();
}

// --- IPCServer-facing API ---------------------------------------------------

std::string WindowManager::HandleIpcCommand(const std::string& request)
{
    std::istringstream stream(request);

    std::string verb;
    stream >> verb;
    verb = Utils::Lower(verb);

    if (verb == "dispatch")
    {
        std::string rest;
        std::getline(stream, rest);
        Execute(Command::Parse(Utils::Trim(rest)));
        return "ok";
    }

    // See ShowPopupNotification()'s own comment - `kohikoctl notify
    // "Headphones connected"` is the reusable native-notification
    // mechanism's own live-verification/exercise path, the same way
    // "dispatch" above is Command::Parse()'s.
    if (verb == "notify" || verb == "notify-audio")
    {
        std::string rest;
        std::getline(stream, rest);
        if (verb == "notify")
            ShowPopupNotification(Utils::Trim(rest));
        else if (m_notificationServer.Allows("name:audio"))
        {
            const auto override = m_notificationServer.TimeoutOverride();
            m_notifications.Post(NotificationText(Utils::Trim(rest), 384), FocusedMonitor().Geometry(),
                override ? std::chrono::milliseconds(override) : NotificationLayout::kDefaultLifetime,
                "Audio", "audio-volume-high");
        }
        return "ok";
    }

    if (verb == "clients")
        return DumpClientsJson();

    if (verb == "preferences")
        return m_placement.Command(request);

    if (verb == "mode")
        return ModeName(m_placement.Mode());

    if (verb == "monitors")
        return DumpMonitorsJson();

    if (verb == "activewindow")
        return DumpActiveWindowJson();

    // Read-only: what the Launcher is showing right now (open, query,
    // selection, position) and which workspace the user is on.
    if (verb == "launcher")
        return DumpLauncherJson();

    if (verb == "notepad")
        return DumpNotepadJson();

    if (verb == "emoji")
        return DumpEmojiJson();

    if (verb == "tree")
    {
        int id = 0;
        stream >> id;

        if (id < 1 || id > m_workspaces.Count())
            id = FocusedWorkspaceId();

        return m_workspaces.Get(id).Tree().Serialize();
    }

    if (verb == "reload")
    {
        ReloadConfig();
        return "ok";
    }

    if (verb == "reloadbindings")
    {
        Config next;
        if (!next.Load(m_configPath)) return "error: cannot load keyboard bindings";
        m_keyboard.Configure(next);
        if (m_emojiEscapeGrabbed)
            SetEmojiEscapeGrab(true);
        XSync(m_connection.GetDisplay(), False);
        return "ok";
    }

    if (verb == "reloadnotifications")
    {
        Config next;
        if (!next.Load(m_configPath)) return "error: cannot load notification preferences";
        m_notificationServer.Configure(NotificationPreferences::From(next), {});
        return "ok";
    }

    if (verb == "notificationstatus")
        return m_notificationServer.ProviderStatus();

    if (verb == "notificationpreview")
    {
        if (m_lockScreen.IsLocked()) return "error: the session is locked";
        DesktopNotification preview{"Kohiko Settings", "Notification preview",
            "This is how desktop notifications appear with your current theme.", {}, {},
            {{"dismiss", "Dismiss"}}};
        m_notifications.PostDesktop(0, std::move(preview), FocusedMonitor().Geometry(),
                                   std::chrono::seconds(8));
        return "ok";
    }

    if (verb == "restorestartup")
    {
        if (m_lockScreen.IsLocked()) return "error: the session is locked";
        auto windows = std::move(m_startupMinimized);
        m_startupMinimized.clear();
        int restored = 0;
        for (auto id : windows)
            if (auto* window = m_repository.Get(id); window && window->Hints().minimized)
            {
                ChangeState(window, 0, m_atoms.NET_WM_STATE_HIDDEN);
                ++restored;
            }
        return restored ? "Restored " + std::to_string(restored) + " startup windows." : "No minimized startup windows.";
    }

    if (verb == "reloadpanel")
    {
        Config next;
        if (!next.Load(m_configPath)) return "error: cannot load panel preferences";
        ConfigurePanel(next);
        return "ok";
    }

    if (verb == "reloadsearch")
    {
        Config next;
        if (!next.Load(m_configPath)) return "error: cannot load search preferences";
        m_launcher.ConfigureSearch(SearchPaths::From(next));
        return "ok";
    }

    if (verb == "reloadlauncher")
    {
        m_launcher.ReloadDesktopEntries();
        m_launcher.HandleExpose();
        return "ok";
    }

    if (verb == "quit")
    {
        m_running = false;
        return "ok";
    }

    return "error: unknown command";
}

// --- internals ----------------------------------------------------------------

void WindowManager::Manage(WindowID id, bool skipXEmbedCheck, bool adopted)
{
    if (m_repository.Contains(id))
        return;

    // Never manage Kohiko's own utility windows. They're all created
    // override_redirect (so X never even offers them to us as a
    // MapRequest in the first place), but checking their IDs here too
    // is cheap, explicit insurance that Super+Q - or anything else
    // that walks m_repository - can *never* end up targeting the bar,
    // the launcher, or the notepad, no matter what changes elsewhere.
    // That guarantee is what "the panel should never close this
    // combination" means in practice: CloseFocused() only ever acts on
    // m_repository.Focused(), and this is what keeps that set free of
    // Kohiko's own popups by construction, not by convention.
    if (BarWindowMatching(id) || id == m_launcher.WindowId() || id == m_notepad.WindowId() || id == m_emojiPicker.WindowId() || id == m_powerMenu.WindowId() || id == m_lockScreen.WindowId() || m_notifications.OwnsWindow(id))
        return;

    XWindowAttributes attrs{};

    if (m_connection.GetWindowAttributes(id, attrs) && attrs.override_redirect)
        return;

    // Some other panel/taskbar (not Kohiko's own Bar) declaring
    // _NET_WM_WINDOW_TYPE_DOCK - most set override-redirect too and
    // never reach here at all, but that's a convention, not something
    // EWMH requires, so this is the one check that reliably catches
    // the rest. Matters most for AdoptExistingWindows() at startup
    // (a leftover panel from before Kohiko started is exactly the
    // "docks/panels" case that path has to leave alone), but applies
    // here rather than only there so a dock mapped *after* startup is
    // never swallowed into the tiling layout either.
    if (m_connection.IsDockWindowType(id, m_atoms))
        return;

    // See XConnection::IsXEmbedWindow()'s own comment for why this
    // has to be checked here, this early, rather than cleaned up
    // after the fact once SystemTray reparents the window away: by
    // then it would already have a BSP slot, a taskbar entry, and
    // focus eligibility it was never supposed to get, all rendering
    // nothing once the window's actual content moves into the tray a
    // moment later. Not calling XMapWindow here matters just as much
    // as not calling m_repository.Add(): SystemTray::DockIcon() maps
    // this window itself, after reparenting it, as the last step of
    // the XEmbed handshake - mapping it here first would show it,
    // full-sized, in whatever tile it would have landed in, for
    // however many milliseconds pass until the dock request is
    // processed.
    //
    // That's a genuine, if purely cosmetic, reason to check the
    // property at all - but the property alone is *not* proof a dock
    // request is actually coming. _XEMBED_INFO is a general X11
    // embedding protocol, not something exclusively used for system
    // tray icons (a Qt/GTK application can use it for other embedding
    // purposes entirely unrelated to a tray), and even a genuine tray
    // icon's SYSTEM_TRAY_REQUEST_DOCK ClientMessage is a *separate*,
    // asynchronous event from this MapRequest - nothing guarantees it
    // ever arrives (no tray host running, a client that sets the
    // property without following through, or simply a race). Treating
    // the property as permanent proof, the way this check used to,
    // meant any window meeting only that one condition was silently
    // never mapped - not "shown as a tray icon", genuinely invisible
    // forever - confirmed directly, not assumed: an otherwise-plain
    // top-level window carrying only this one property, built as a
    // deliberately minimal reproduction (tests/live/x11_test_client.cpp),
    // stayed at its original creation geometry under a real Kohiko WM
    // in a live Xvfb session while an identical window without the
    // property was correctly tiled full-screen. See CHANGELOG.md's
    // 0.20.4 entry for the rest of the investigation, including why
    // outright removing this check - not just loosening it - would
    // reintroduce that same cosmetic flash for every genuine tray icon
    // instead.
    //
    // So the property is only ever a *provisional* reason to hold off
    // mapping now, not a permanent one: skipXEmbedCheck (true only
    // when CheckPendingXEmbedWindows() below re-invokes this after a
    // real dock request never arrived in time) is what actually keeps
    // this fast path from becoming the same permanent trap again.
    if (!skipXEmbedCheck && m_connection.IsXEmbedWindow(id, m_atoms))
    {
        bool alreadyPending = std::any_of(m_pendingXEmbedWindows.begin(), m_pendingXEmbedWindows.end(),
            [id](const PendingXEmbedWindow& pending) { return pending.id == id; });

        if (!alreadyPending)
        {
            // How long a window carrying _XEMBED_INFO is held back in
            // case a SYSTEM_TRAY_REQUEST_DOCK for it is about to
            // arrive. Measured, not guessed (see CHANGELOG.md 0.22.0):
            //
            //   - A client that docks *before* mapping (Kohiko's own
            //     TrayIconClient, GTK's GtkStatusIcon - both observed)
            //     has its dock request delivered ahead of any
            //     MapRequest on this connection, so it never reaches
            //     this branch at all; Qt's tray icon is
            //     override-redirect and doesn't either.
            //   - A client that maps first and docks right after
            //     (tests/live/x11_test_client --send-dock-request) is
            //     one X round trip apart: well under a millisecond.
            //   - But EVERY Qt top-level window carries _XEMBED_INFO
            //     (a real FeatherPad main window does), and none of
            //     those will ever dock - so whatever this value is,
            //     every Qt application's first appearance waits that
            //     long. The old 2 s (checked only at ~1 Hz, so
            //     really 2-3 s) was the whole "window appears after a
            //     couple of seconds" delay.
            //
            // 100 ms leaves two orders of magnitude of scheduling
            // headroom over the measured dock gap, and is below what
            // anyone perceives next to an application's own startup.
            // If a pathologically slow client docks later than this
            // anyway, HandleClientMessage() already unmanages the
            // already-tiled window and docks it - a brief cosmetic
            // flash, never a lost icon.
            static constexpr auto kXEmbedDockGrace = std::chrono::milliseconds(100);
            m_pendingXEmbedWindows.push_back({ id, std::chrono::steady_clock::now() + kXEmbedDockGrace, adopted });
        }

        return;
    }

    ManagedWindow* window = m_repository.Add(id);
    m_connection.SelectInputFor(id, EnterWindowMask | PropertyChangeMask | FocusChangeMask);

    window->SetTitle(m_connection.GetWindowTitle(id, m_atoms));

    std::string className;
    std::string instanceName;
    m_connection.GetWindowClass(id, className, instanceName);
    window->SetClassName(className);
    window->SetInstanceName(instanceName);
    window->SetRole(m_connection.GetWindowRole(id, m_atoms));
    window->SetWindowType(m_connection.ReadManagedWindowTypeName(id, m_atoms));
    window->SetPid(m_connection.GetWindowPid(id, m_atoms));

    // Provisional - a `windowrule=workspace:N` match or a transient's
    // parent (both resolved below, once we know them) can override
    // this; a plain top-level window keeps it as-is, landing on
    // whichever monitor/workspace the user was actually looking at
    // when they opened it.
    AssignWindowWorkspace(window, FocusedWorkspaceId());
    window->SetMonitor(FocusedMonitor().Id());
    window->SetBorderWidth(m_config.GetInt("general.border_size", 2));

    // Needed before TryTile() below - a client (TLauncher's real UI is
    // the reliable reproducer) that declares a minimum size larger
    // than the tile it ends up in will still get force-resized into
    // that tile regardless (MoveResizeWindow isn't bound by the hint -
    // only *interactive* resizing agents are expected to respect it),
    // and unlike a client that's small enough to just look cramped,
    // one whose layout can't actually fit below its own stated minimum
    // clips content outright - parts of the GUI become genuinely
    // inaccessible rather than just tight. TryTile()'s capacity check
    // needs this so it can recognise "no, this one specifically needs
    // more room than that" instead of only ever checking against the
    // one-size-fits-all general.min_tile_width/height.
    int minWidth = 0;
    int minHeight = 0;
    m_connection.GetMinSize(id, minWidth, minHeight);
    window->SetMinSize(minWidth, minHeight);

    if (auto* wmHints = XGetWMHints(m_connection.GetDisplay(), id))
    {
        window->SetUrgent(wmHints->flags & XUrgencyHint);
        XFree(wmHints);
    }

    // Plain (no Super) click-to-focus: sync-grabbed so we always get
    // first refusal, then replayed so the client still sees the click.
    for (unsigned int variant : m_connection.LockVariants(0))
        m_connection.GrabButtonOnWindow(id, Button1, variant);

    WindowID transientOwner = 0;
    bool isTransient = m_connection.GetTransientFor(id, transientOwner);
    bool isFloatingType = m_connection.IsFloatingWindowType(id, m_atoms);

    // The managed window `id` is WM_TRANSIENT_FOR, if the hint
    // resolves to one - nullptr for a plain top-level window, for a
    // hint pointing at the root/an unmanaged window, and for a hint
    // that hasn't been set at all. Everything below that talks about
    // "the parent" means this, not the raw transientOwner id.
    SetTransientParent(window, isTransient ? transientOwner : None);
    ManagedWindow* parent = m_repository.Get(window->Parent());

    WindowRuleEffect rules = ResolveWindowRules(RuleIdentityOf(*window));
    LogWindowRuleMatches(*window);

    // Whether a `workspace<N>=` autostart line (RunAutostart()) was
    // the thing that launched this window's process in the first
    // place - resolved here, before it's needed below, since (like
    // the windowrule above) which workspace this window even competes
    // for tiling room on depends on it.
    bool startupMinimized = false;
    const auto startup = StartupWorkspace(window->Pid(), startupMinimized);
    startupMinimized = startupMinimized && !adopted && !isTransient && !isFloatingType;

    // Session Restore: a record here means this window already existed
    // when Kohiko started - and had its state saved - the last time
    // Kohiko ran. It is only ever offered to such a window, and only
    // once (see ConsumeSessionRecord() for why the bare X11 Window ID
    // is NOT enough to identify a window created later).
    // `sessionPriority` reflects session.restore_priority
    // (config/session, default config) and is reused below for the
    // float/tile decision too.
    const SessionWindowState* session = ConsumeSessionRecord(id);
    bool sessionPriority = Utils::Lower(m_config.GetString("session.restore_priority", "config")) == "session";

    const PlacementRequest request{
        WindowRule::AppKeyFor(className, instanceName), rules, m_workspaces.Count(),
        session ? session->workspace : 0, startup.value_or(0), parent ? parent->Workspace() : 0,
        sessionPriority, !adopted && !startup && !isTransient && !isFloatingType,
        WindowPreferences::Key(*window),
        window->Role().empty() && !isTransient && !isFloatingType
    };
    if (int target = m_placement.Active().Workspace(request))
        AssignWindowWorkspace(window, target);
    else if (request.opportunity && m_monitors.All().size() > 1)
    {
        auto preferred = m_placement.Prediction(request.key, "monitor");
        if (auto* output = m_monitors.FindByName(preferred); output && output->ActiveWorkspace())
            AssignWindowWorkspace(window, output->ActiveWorkspace()->Id());
    }

    // Window Placement: a transient/dialog always follows its parent's
    // *monitor*, not just its workspace - if the parent's workspace is
    // currently visible somewhere, that monitor is where this window
    // belongs too, full stop, regardless of which monitor is focused
    // right now. Everything else (a plain top-level window, or a
    // `windowrule=workspace:N` window whose forced workspace happens
    // to already be visible on some other monitor) follows the same
    // "wherever that workspace actually is right now" rule; only a
    // window landing on a workspace nothing is currently showing falls
    // back to FocusedMonitor() - there's no "correct" monitor for a
    // window that isn't visible anywhere yet, so the one the user is
    // actually looking at is the least surprising choice.
    Monitor* shownOn = MonitorShowing(window->Workspace());

    // Only reached when nothing is currently showing this window's
    // workspace at all - if some monitor already is, that's always
    // the right answer regardless of session state (see comment
    // above). A saved output name that isn't connected right now
    // (or wasn't saved at all) just falls through to FocusedMonitor()
    // exactly as before session restore existed.
    Monitor* sessionMonitor =
        (!shownOn && session && !session->monitorName.empty())
            ? m_monitors.FindByName(session->monitorName)
            : nullptr;

    Monitor& targetMonitor = shownOn ? *shownOn : (sessionMonitor ? *sessionMonitor : FocusedMonitor());
    window->SetMonitor(targetMonitor.Id());

    // `windowrule=tile` is an explicit "no matter what this
    // application's own hints say, force it into the tiling layout"
    // override - a Java/Swing launcher that insists on floating at its
    // own fixed size (and fights the layout it's given) is the
    // motivating example. It skips the transient/dialog auto-float
    // path below entirely and falls straight through to the same
    // TryTile() every ordinary window goes through - which, unlike a
    // ConfigureRequest a client might send afterward asking to be its
    // "own size" again, Kohiko simply never honours for a tiled window
    // (see HandleConfigureRequest): once tiled, it stays exactly the
    // size Kohiko's layout says, strictly, for good.
    //
    // Absent that override, every dialog/utility/splash/toolbar/popup
    // window type and every window with a WM_TRANSIENT_FOR set at all
    // floats - only a plain window with none of those (EWMH's
    // definition of NORMAL) ever reaches TryTile() below, so only
    // NORMAL windows ever enter the BSP tree.
    // `windowrule=tile`/`=float` are explicit per-window overrides;
    // session.restore_priority decides whether they or a saved
    // session state win when both exist and disagree - see this
    // function's session/sessionPriority comment above. Absent either
    // opinion, a plain window falls back to the client-type heuristics
    // (dialog/transient/etc.) exactly as before session restore
    // existed.
    bool configHasFloatOpinion = rules.forceFloat || rules.forceTile;
    bool configWantsFloat = !rules.forceTile && rules.forceFloat;
    bool sessionHasFloatOpinion = session != nullptr;

    bool wantsFloat;

    if (sessionPriority && sessionHasFloatOpinion)
        wantsFloat = session->floating;
    else if (configHasFloatOpinion)
        wantsFloat = configWantsFloat;
    else if (sessionHasFloatOpinion)
        wantsFloat = session->floating;
    else
    {
        const auto mode = adopted ? std::string{} : m_placement.Prediction(request.key, "mode");
        wantsFloat = isTransient || mode == "floating" || (mode.empty() && isFloatingType);
    }

    bool sessionPositionRestored = false;

    if (wantsFloat)
    {
        window->SetState(WindowState::Floating);

        // A saved floating geometry (real width/height, not the
        // struct's zero-initialized default) takes precedence over
        // re-centering it from scratch - restoring "where it actually
        // was" is the whole point of session restore for a floating
        // window. Falls back to the usual centered placement for a
        // window with no saved geometry (nothing in session, or one
        // whose class/type just started floating for the first time).
        bool sessionGeometry =
            session && session->floatingGeometry.width > 0 && session->floatingGeometry.height > 0;

        Rect geometry = sessionGeometry
            ? session->floatingGeometry
            : CenteredFloatingRectForWindow(id, attrs, targetMonitor, parent);

        // An explicit `horizontal:`/`vertical:` rule decides where a
        // floating window sits; a restored session geometry is the
        // exact rectangle it had when Kohiko last exited, which is
        // strictly more precise, so it is left alone.
        if (!sessionGeometry)
            geometry = PreferredFloat(window, geometry, targetMonitor, rules);
        else
            geometry = geometry.ClampedTo(targetMonitor.WorkArea(), window->BorderWidth());

        window->SetGeometry(geometry);
        window->SetFloatingGeometry(geometry);

        m_connection.MoveResizeWindow(id, geometry);
        m_connection.SetBorderWidth(id, window->BorderWidth());
    }
    else if ((sessionPositionRestored = TryRestoreSessionPosition(window, session, targetMonitor)) ||
             TryTile(window, window->Workspace(), targetMonitor))
    {
        // Tiled on the current workspace - either restored to its
        // exact previous BSP position (see TryRestoreSessionPosition())
        // or, far more often, freshly placed by the common case.
    }
    else
    {
        int currentWorkspace = window->Workspace();
        int alternate = FindWorkspaceWithRoom(window, currentWorkspace, targetMonitor);

        if (alternate != 0 && TryTile(window, alternate, targetMonitor))
        {
            Logger::Info(
                "Workspace " + std::to_string(currentWorkspace) +
                " has no room for another tile without dropping below the "
                "configured minimum size - opened window " +
                std::to_string(static_cast<unsigned long>(id)) +
                " on workspace " + std::to_string(alternate) + " instead.");
        }
        else
        {
            // Every workspace's tiling layout is genuinely full (down
            // to minWidth x minHeight everywhere) - what happens next
            // is governed by general.tiling_misbehavior_fallback, the
            // same knob ApplyTilingMisbehaviorFallback() uses. It's
            // really the same question either way - "this window can't
            // have fixed tiled geometry right now, where does it go
            // instead?" - just asked at open time here rather than
            // after the fact.
            std::string fallback = Utils::Lower(m_config.GetString("general.tiling_misbehavior_fallback", "floating"));

            bool placed = false;

            if (fallback == "new_workspace")
            {
                int target = FindWorkspaceWithFewestWindows(currentWorkspace);

                if (target != 0 && target != currentWorkspace)
                {
                    AssignWindowWorkspace(window, target);
                    placed = TryTile(window, target, targetMonitor);

                    if (placed)
                    {
                        Logger::Info(
                            "No workspace has room for another tile without "
                            "dropping below the configured minimum size - moved "
                            "window " + std::to_string(static_cast<unsigned long>(id)) +
                            " to workspace " + std::to_string(target) +
                            " (fewest windows) instead.");
                    }
                    else
                    {
                        AssignWindowWorkspace(window, currentWorkspace);
                    }
                }
            }

            if (!placed)
            {
                // Either the fallback is "floating", or "new_workspace"
                // genuinely had nowhere better to go either - what
                // actually guarantees "no window ever goes beyond the
                // screen, or gets forced into an undersized tile" is
                // floating it instead.
                window->SetState(WindowState::Floating);

                Rect geometry = CenteredFloatingRectForWindow(id, attrs, targetMonitor, parent);
                window->SetGeometry(geometry);
                window->SetFloatingGeometry(geometry);

                m_connection.MoveResizeWindow(id, geometry);
                m_connection.SetBorderWidth(id, window->BorderWidth());

                Logger::Warning(
                    "No workspace has room for another tile without dropping "
                    "below the configured minimum size - opened window " +
                    std::to_string(static_cast<unsigned long>(id)) + " floating instead.");
            }
        }
    }

    if (window->IsTiled() && !sessionPositionRestored)
    {
        int count = m_workspaces.Get(window->Workspace()).Tree().Count();
        auto directions = m_placement.Active().TileDirections(request, count);
        if (count >= 2 && !adopted)
            ApplyRelativeSlot(window, request, targetMonitor);
        ApplyTileDirections(window, directions);
    }

    // A client's own EWMH fullscreen request, made before it was ever
    // mapped (some toolkits set _NET_WM_STATE directly instead of
    // sending a ClientMessage, since the message form is only
    // meaningful for an already-mapped window - see
    // HandleClientMessage() for that path) and `windowrule=fullscreen`
    // (flameshot's screenshot overlay - which needs to genuinely cover
    // the whole screen to work at all, not open at some fraction of it
    // - is the motivating example for both) mean the same thing here:
    // this window should already be fullscreen the instant it appears,
    // not tiled/floating-sized for one frame first. A saved session
    // fullscreen state means the same thing for a restored window.
    // `nofullscreen` wins over all three if a rule says this class
    // should never be allowed real fullscreen at all - there's no
    // real "priority" question here the way there is for
    // workspace/float above, since none of these three sources ever
    // actively says "must not be fullscreen" on their own; only
    // denyFullscreen does.
    auto states = m_connection.ReadStates(m_atoms, id);
    const auto original = states;
    if (startupMinimized && std::find(states.begin(), states.end(), m_atoms.NET_WM_STATE_HIDDEN) == states.end())
        states.push_back(m_atoms.NET_WM_STATE_HIDDEN);
    if (startupMinimized) m_startupMinimized.insert(id);
    if (rules.denyFullscreen)
        std::erase(states, m_atoms.NET_WM_STATE_FULLSCREEN);
    else if ((rules.forceFullscreen || (session && session->fullscreen)) &&
             std::find(states.begin(), states.end(), m_atoms.NET_WM_STATE_FULLSCREEN) == states.end())
        states.push_back(m_atoms.NET_WM_STATE_FULLSCREEN);
    if (states != original)
        m_connection.WriteStates(m_atoms, id, states);
    ApplyState(window, states, true);

    // A transient/dialog child was pinned to its parent's workspace
    // (and, via targetMonitor above, its parent's monitor) already -
    // Window Placement's "transient/dialog windows must always follow
    // their parent monitor". What's left is making sure it's actually
    // *visible*: if the parent's workspace is already showing on some
    // monitor (the common case - the parent has to be visible for a
    // dialog to even make sense), just move focus there so the new
    // dialog gets keyboard input without touching what any other
    // monitor is showing; only a parent sitting on a background
    // workspace nobody's displaying needs that workspace actually
    // switched onto the focused monitor to bring both it and the new
    // dialog into view. Deliberately gated on `parent` (not just
    // "landed on a background workspace" in general) - an ordinary
    // `windowrule=workspace:N` window with no parent is *supposed* to
    // open quietly in the background without yanking focus away from
    // whatever the user is doing (see the comment on that rule in
    // ResolveWindowRules's caller above); only a transient explicitly
    // follows its parent into view.
    if (parent && !IsWorkspaceVisible(window->Workspace()))
        SwitchWorkspaceOnMonitor(FocusedMonitor(), window->Workspace());

    // A window the fallback above redistributed onto a *different*
    // (background) workspace must stay unmapped and unfocused, exactly
    // like every other window living on a workspace nothing is
    // currently displaying - Arrange() unmaps it below regardless
    // (see its comment), and it gets its chance at focus once some
    // monitor actually switches to that workspace. Mapping/focusing it
    // here regardless of visibility would show a window nobody asked
    // to see right now and steal focus from whatever *is* currently on
    // screen.
    if (startupMinimized) Arrange();
    else if (IsWorkspaceVisible(window->Workspace()))
    {
        // Resize into its real tile slot *before* mapping, not after.
        // A client (Java/Swing apps like TLauncher are the reliable
        // reproducer, but it's not Java-specific) that gets mapped at
        // its own small requested size and is then immediately
        // resized larger can end up with its content stuck in the
        // corner corresponding to that original size - the newly
        // exposed area never gets painted, because the resize raced
        // the client's own realization instead of being the size it
        // was realized at in the first place. Configuring geometry on
        // a not-yet-mapped window is perfectly legal (and is exactly
        // what the floating branch above, and every other
        // geometry-then-Map site in this file, already does) - Arrange()
        // just needs to run before MapWindow() here too.
        Arrange();

        // Preserve the WM surfaces that collect keyboard input.
        if (WindowID modal = ActiveModalWindow(); modal != None)
        {
            m_connection.SetInputFocus(modal);
        }
        else if (!m_lockScreen.IsLocked())
        {
            if (adopted || isTransient || window->Hints().modal || !FocusFollowsMouse())
            {
                Focus(id, false);
            }
            else
            {
                // Mapping and rearranging can change the root child under
                // a stationary pointer. Query after the X11 map/restack,
                // and leave keyboard focus alone over the panel or desktop.
                Point pointer{};
                auto* under = PointerFocusTarget(nullptr, &pointer);
                m_lastPointerX = pointer.x;
                m_lastPointerY = pointer.y;
                if (under)
                {
                    if (!under->Focused())
                        Focus(under->Id(), false);
                }
                else if (!m_repository.Focused() && window->Monitor() == FocusedMonitor().Id())
                {
                    Focus(id, false);
                }
            }
        }
        if (!window->Focused())
            RefreshBorderColor(window);
    }
    else
    {
        Arrange();

        // A plain top-level window (no `parent` - a transient always
        // gets pulled into view above instead, see the block just
        // above) landing on a workspace nothing is currently showing
        // is deliberate, existing behaviour, not a bug: a
        // `workspace<N>=` autostart line or a `windowrule=workspace:N`
        // is explicitly meant
        // to open its target quietly in the background rather than
        // yanking focus away from whatever the user is doing (see the
        // Window Placement comment above). But "quiet" isn't supposed
        // to mean "invisible": from the user's side this looks
        // identical to the application simply failing to open at all
        // - confirmed directly, reproducing this exact config shape
        // (an app named in the same `workspace<N>=` line as another
        // one already known to hit this): the process is alive, a
        // real window exists, and it's perfectly normal once you
        // happen to switch to workspace N, but nothing on screen ever
        // says so. A transient's implicit "make this visible" already
        // solves this for dialogs; a one-line notification on
        // whichever monitor the user is actually looking at is the
        // equivalent for everything else - cheap, undismissable
        // silence is the actual defect here, not the placement
        // decision itself.
        std::string appName = WindowRule::AppKeyFor(window->ClassName(), window->InstanceName());

        ShowNotificationOnMonitor(
            FocusedMonitor(),
            WindowPlacementNotice::BackgroundPlacementText(appName, window->Workspace()));
    }

    RefreshClientList();
}

void WindowManager::Unmanage(WindowID id)
{
    if (m_focusBeforeEmoji == id)
        m_focusBeforeEmoji = 0;

    m_startupMinimized.erase(id);
    ManagedWindow* window = m_repository.Get(id);

    if (!window)
        return;

    CancelInteraction(window);
    for (auto* child : m_repository.All())
        if (child->Parent() == id)
            child->SetParent(None);
    m_placement.Forget(id);
    bool wasFocused = window->Focused();
    int workspace = window->Workspace();

    if (window->OccupiesTreeSlot())
    {
        Monitor* shownOn = MonitorShowing(workspace);
        Monitor& referenceMonitor = shownOn ? *shownOn : FocusedMonitor();

        int innerGap = m_config.GetInt("general.inner_gap", 6);
        int outerGap = m_config.GetInt("general.outer_gap", 8);
        Rect tilingArea = TilingArea(referenceMonitor).Shrunk(outerGap);

        m_workspaces.Get(workspace).Tree().Remove(window, tilingArea, innerGap);
    }

    m_scratchpad.Forget(id);
    m_repository.Remove(id);

    RefreshClientList();

    Arrange();
    if (wasFocused)
        FocusNextAvailable();
}

void WindowManager::RefreshClientList()
{
    std::vector<::Window> ids;
    ids.reserve(m_repository.All().size());

    for (ManagedWindow* window : m_repository.All())
        ids.push_back(window->Id());

    m_connection.SetClientList(m_atoms, ids);
}

void WindowManager::Focus(WindowID id, bool record)
{
    if (m_lockScreen.IsLocked())
        return;
    auto* window = FocusTarget(m_repository.Get(id));
    if (!window)
        return;
    if (!window->IsScratchpad())
        if (auto* monitor = MonitorShowing(window->Workspace()))
        {
            m_monitors.SetFocused(monitor);
            PublishCurrentDesktop();
        }
    if (record && window->Id() == id)
    {
        window->SetRaiseSerial(++m_raiseCounter);
        if (window->IsFloating() || window->Expanded() || window->IsFullscreen())
            Restack();
    }
    auto* previous = m_repository.Focused();
    if (previous != window)
    {
        m_repository.ClearFocus();
        window->SetFocused(true);
        window->SetFocusSerial(++m_focusCounter);
        m_workspaces.Get(window->Workspace()).Tree().Focus(window);
        m_connection.SetActiveWindow(m_atoms, window->Id());
        if (previous)
            RefreshBorderColor(previous);
        RefreshBorderColor(window);
        UpdateAllBars();
    }
    if (ActiveModalWindow() == None)
        m_connection.SetInputFocus(window->Id());
}

void WindowManager::FocusNextAvailable()
{
    FocusNextAvailableOn(FocusedMonitor());
}

void WindowManager::FocusNextAvailableOn(Monitor& monitor, bool restoreHistory)
{
    if (m_lockScreen.IsLocked() || &monitor != &FocusedMonitor())
        return;

    if (FocusFollowsMouse())
    {
        Point pointer{};
        ManagedWindow* under = PointerFocusTarget(&monitor, &pointer);
        m_lastPointerX = pointer.x;
        m_lastPointerY = pointer.y;
        if (under)
        {
            Focus(under->Id(), false);
            return;
        }
    }

    Workspace* workspace = monitor.ActiveWorkspace();
    auto visible = workspace ? m_repository.Visible(workspace->Id()) : std::vector<ManagedWindow*>{};

    if (!visible.empty())
    {
        auto* latest = *std::max_element(visible.begin(), visible.end(), [restoreHistory](auto* a, auto* b) {
            if (restoreHistory && a->FocusSerial() != b->FocusSerial())
                return a->FocusSerial() < b->FocusSerial();
            return a->RaiseSerial() < b->RaiseSerial();
        });
        Focus(latest->Id(), false);
        return;
    }

    // Same reasoning as FocusMonitor()'s identical check: a shown
    // scratchpad window doesn't count as "visible" for this workspace
    // (WindowRepository::Visible() excludes it on purpose), but it can
    // still be the only thing actually on screen for this monitor -
    // e.g. the window underneath it just closed - and shouldn't lose
    // real X focus just because Visible() came back empty.
    if (m_scratchpad.HasWindow() && m_scratchpad.IsVisible())
    {
        ManagedWindow* scratch = m_repository.Get(m_scratchpad.Window());

        if (scratch && scratch->Monitor() == monitor.Id())
        {
            Focus(scratch->Id(), false);
            return;
        }
    }

    ClearClientFocus();
    UpdateAllBars();
}

void WindowManager::ClearClientFocus()
{
    auto* previous = m_repository.Focused();
    m_repository.ClearFocus();
    if (!m_launcher.IsOpen() && !m_notepad.IsOpen() && !m_powerMenu.IsOpen() && !m_lockScreen.IsLocked())
        m_connection.SetInputFocus(m_connection.Root());
    m_connection.SetActiveWindow(m_atoms, None);
    if (previous)
        RefreshBorderColor(previous);
}

void WindowManager::Arrange()
{
    RefreshMonitorWorkAreas();

    // The set of workspace ids visible *somewhere* right now - one
    // per monitor (MonitorManager guarantees no two monitors ever
    // share an ActiveWorkspace(), so this is also each monitor's
    // workspace exactly once). Everything below - which windows get
    // unmapped, which get laid out - is driven off this, not any
    // single "current" id.
    std::vector<int> visibleWorkspaceIds;

    for (const auto& monitor : m_monitors.All())
        if (monitor->ActiveWorkspace())
            visibleWorkspaceIds.push_back(monitor->ActiveWorkspace()->Id());

    auto isVisible = [&](int workspaceId)
    {
        return std::find(visibleWorkspaceIds.begin(), visibleWorkspaceIds.end(), workspaceId)
            != visibleWorkspaceIds.end();
    };

    // Unmap anything that isn't on a currently-visible workspace.
    // Centralising this here - rather than every call site that
    // changes what should be visible (a workspace switch, a window
    // moving to another workspace/monitor, a hotplug, ...) separately
    // remembering to unmap what it just hid - is what makes those
    // call sites safe to write as "mutate state, then call Arrange()"
    // without having to reason about mapping themselves; see
    // ArrangeMonitor() below for the mirror-image "map/position
    // whatever should be visible" half.
    //
    // Only touches windows X still actually reports as mapped -
    // repeating XUnmapWindow() on one that's already unmapped is a
    // silent no-op that generates no UnmapNotify, so it would never
    // get paired back off by ConsumeIgnoredUnmap() and the ignore
    // count kept below would just grow forever, eventually causing a
    // *real* future close to be wrongly swallowed as "just Kohiko
    // hiding it" instead of "the client actually went away".
    for (ManagedWindow* window : m_repository.All())
    {
        if (window->IsScratchpad())
            continue;

        if (isVisible(window->Workspace()) && !window->Hints().minimized)
            continue;
        CancelInteraction(window);

        XWindowAttributes attrs{};

        if (m_connection.GetWindowAttributes(window->Id(), attrs) && attrs.map_state == IsUnmapped)
            continue;

        window->IgnoreNextUnmap();
        m_connection.UnmapWindow(window->Id());
    }

    for (const auto& monitor : m_monitors.All())
        ArrangeMonitor(*monitor);

    Restack();
    ReconcileFocus();
    UpdateAllBars();
    m_connection.Flush();
}

void WindowManager::ArrangeMonitor(Monitor& monitor)
{
    Workspace* workspace = monitor.ActiveWorkspace();

    if (!workspace)
        return;

    Rect tilingArea = TilingArea(monitor);

    LayoutEngine::Params params;
    params.innerGap     = m_config.GetInt("general.inner_gap", 6);
    params.outerGap     = m_config.GetInt("general.outer_gap", 6);
    params.borderWidth  = m_config.GetInt("general.border_size", 2);
    params.smartGaps    = m_config.GetBool("general.smart_gaps", true);
    params.smartBorders  = m_config.GetBool("general.smart_borders", true);

    if (!workspace->Tree().Empty())
        m_layout.Apply(workspace->Tree().Root(), tilingArea, params);

    for (ManagedWindow* window : m_repository.Visible(workspace->Id()))
    {
        window->SetMonitor(monitor.Id());
        if (window == m_activeDragWindow || window == m_activeResizeWindow)
            continue;
        m_animator.Cancel(window);
        // The BSP pass always computes the normal leaf. For a float the
        // equivalent source is its saved rect, never last frame's overlay.
        Rect rect = window->IsFloating()
            ? window->FloatingGeometry().ClampedTo(tilingArea, window->BorderWidth())
            : window->Geometry();
        if (window->Hints().horizontal)
        {
            rect.x = tilingArea.x;
            rect.width = tilingArea.width;
        }
        if (window->Hints().vertical)
        {
            rect.y = tilingArea.y;
            rect.height = tilingArea.height;
        }
        if (window->IsFullscreen())
            rect = monitor.Geometry();
        window->SetGeometry(rect);
        m_connection.SetBorderWidth(window->Id(), window->DisplayBorder());
        m_connection.MoveResizeWindow(window->Id(), rect);
        m_connection.MapWindow(window->Id());
    }
}

void WindowManager::RefreshMonitorWorkAreas()
{
    // Every monitor hosts its own bar now (see RebuildBars()), so every
    // one reserves space for it - unlike the single-global-bar days,
    // there's no "only Primary() loses space to it" special case left.
    // Kept as its own pass (rather than folded into ArrangeMonitor())
    // so TryTile()/CenteredFloatingRect()/FindWorkspaceWithRoom() can
    // all read a monitor's WorkArea() directly without needing to
    // know the bar even exists.
    int barHeight = m_config.GetInt("general.bar_height", 26);

    for (const auto& monitor : m_monitors.All())
    {
        Rect area = monitor->Geometry();

        area.y += barHeight;
        area.height -= barHeight;

        monitor->SetWorkArea(area);
    }
}

Rect WindowManager::TilingArea(Monitor& monitor)
{
    return monitor.WorkArea();
}

void WindowManager::RefreshWorkspaceGeometry(int workspaceId, Monitor& referenceMonitor)
{
    Workspace& workspace = m_workspaces.Get(workspaceId);

    if (workspace.Tree().Empty())
        return;

    LayoutEngine::Params params;
    params.innerGap     = m_config.GetInt("general.inner_gap", 6);
    params.outerGap     = m_config.GetInt("general.outer_gap", 8);
    params.borderWidth  = m_config.GetInt("general.border_size", 2);
    params.smartGaps    = m_config.GetBool("general.smart_gaps", true);
    params.smartBorders = m_config.GetBool("general.smart_borders", true);

    // Same computation ArrangeMonitor() would do for a workspace that
    // actually is some monitor's ActiveWorkspace() right now - just
    // without the X11 MoveResizeWindow/MapWindow side that only makes
    // sense for whatever's actually on screen right now.
    m_layout.Apply(workspace.Tree().Root(), TilingArea(referenceMonitor), params);
}

void WindowManager::SwitchWorkspace(int id)
{
    SwitchWorkspaceOnMonitor(FocusedMonitor(), id);
}

void WindowManager::SwitchWorkspaceOnMonitor(Monitor& monitor, int id)
{
    if (id < 1 || id > m_workspaces.Count())
        return;

    Workspace* current = monitor.ActiveWorkspace();

    if (current && current->Id() == id)
        return; // already showing it - nothing to do

    // Workspace conflicts: switching workspace on one monitor must
    // NOT affect other monitors, and a workspace already visible
    // somewhere else is never swapped, stolen, or silently
    // reassigned - i3-style, the request is simply rejected outright,
    // with a notification on the *requesting* monitor's own bar so
    // it's obvious why nothing happened.
    if (Monitor* other = MonitorShowing(id))
    {
        ShowNotificationOnMonitor(
            monitor,
            "Workspace " + std::to_string(id) + " is already visible on monitor " +
                std::to_string(other->Id()));

        return;
    }

    auto* previous = m_repository.Focused();
    const bool restoreFocus = &monitor == &FocusedMonitor() && (!previous || !previous->IsScratchpad());
    if (restoreFocus && previous)
    {
        // Queue FocusOut and the EWMH reset ahead of the unmap. A client
        // sees the focus departure before X11 has to revert its focus.
        ClearClientFocus();
        m_connection.Flush();
    }
    const auto pointer = m_connection.QueryPointer();
    m_lastPointerX = pointer.x;
    m_lastPointerY = pointer.y;
    monitor.SetWorkspace(&m_workspaces.Get(id));

    // The wallpaper for this monitor may now be different (see
    // wallpaper.workspace= in WallpaperManager.h) - re-resolve and
    // redraw it before Arrange() below, not after, so there's no
    // visible flash of the previous workspace's wallpaper showing
    // through the gaps for even one frame while windows are still
    // being retiled.
    m_wallpaperManager.ApplyToRoot(m_connection, m_monitors);

    // Arrange() is what actually unmaps whatever either monitor was
    // just showing and maps/positions whatever it's showing now - see
    // its comment. Every window that was ever tiled onto `id` while it
    // sat in the background already has fresh cached geometry (from
    // RefreshWorkspaceGeometry(), called by TryTile() for exactly this
    // reason), so there's no "resize immediately after mapping"
    // flicker to worry about here the way a brand new window opening
    // has to guard against in Manage().
    Arrange();

    if (restoreFocus)
    {
        FocusNextAvailableOn(monitor, true);
        ReconcileModalsAfterWorkspaceChange();
    }
    PublishCurrentDesktop();
}

void WindowManager::ShowNotificationOnMonitor(Monitor& monitor, const std::string& text)
{
    if (Bar* bar = BarFor(monitor))
    {
        bar->ShowNotification(text);
        bar->Redraw();
    }

    Logger::Info(text);
}

Monitor& WindowManager::FocusedMonitor() const
{
    Monitor* focused = m_monitors.Focused();

    return focused ? *focused : m_monitors.Primary();
}

int WindowManager::FocusedWorkspaceId() const
{
    Workspace* workspace = FocusedMonitor().ActiveWorkspace();

    return workspace ? workspace->Id() : 1;
}

Monitor* WindowManager::MonitorShowing(int workspaceId) const
{
    for (const auto& monitor : m_monitors.All())
        if (monitor->ActiveWorkspace() && monitor->ActiveWorkspace()->Id() == workspaceId)
            return monitor.get();

    return nullptr;
}

bool WindowManager::IsWorkspaceVisible(int workspaceId) const
{
    return MonitorShowing(workspaceId) != nullptr;
}

void WindowManager::FocusMonitor(Monitor& monitor)
{
    m_monitors.SetFocused(&monitor);
    PublishCurrentDesktop();
    FocusNextAvailableOn(monitor, true);
}

void WindowManager::FocusMonitorCommand(const std::string& arg)
{
    Monitor* target = nullptr;

    if (arg == "left")       target = m_monitors.Neighbor(FocusedMonitor(), Direction::Left);
    else if (arg == "right") target = m_monitors.Neighbor(FocusedMonitor(), Direction::Right);
    else if (arg == "up")    target = m_monitors.Neighbor(FocusedMonitor(), Direction::Up);
    else if (arg == "down")  target = m_monitors.Neighbor(FocusedMonitor(), Direction::Down);
    else
    {
        try
        {
            target = m_monitors.ByIndex(std::stoi(arg));
        }
        catch (...)
        {
            target = nullptr;
        }
    }

    if (!target || target == &FocusedMonitor())
        return;

    if (FocusFollowsMouse())
    {
        const Rect& geometry = target->Geometry();
        const int targetX = geometry.x + geometry.width / 2;
        const int targetY = geometry.y + geometry.height / 2;

        m_connection.WarpPointer(targetX, targetY);
        m_lastPointerX = targetX;
        m_lastPointerY = targetY;
    }

    FocusMonitor(*target);
}

void WindowManager::MoveFocusedToWorkspace(int id)
{
    ManagedWindow* window = m_repository.Focused();

    if (!window || id == window->Workspace() || id < 1 || id > m_workspaces.Count())
        return;

    int oldWorkspaceId = window->Workspace();

    if (window->Role().empty() && !window->Parent())
        m_placement.Active().WorkspaceMoved(WindowRule::AppKeyFor(window->ClassName(), window->InstanceName()),
                                           window->Id(), id);
    m_placement.Observe(*window, {{"workspace", std::to_string(id)}});

    // Whichever monitor is currently showing the destination workspace
    // is what TryTile()'s capacity math (and the floating fallback's
    // CenteredFloatingRect()) should be sized against - falling back
    // to FocusedMonitor() only for a purely background destination
    // nothing is displaying right now (see TryTile()'s comment on why
    // that's a fine best-effort guess either way).
    Monitor* shownOn = MonitorShowing(id);
    Monitor& referenceMonitor = shownOn ? *shownOn : FocusedMonitor();

    bool wasTiled = window->IsTiled();
    bool wasFullscreenTile =
        window->IsFullscreen() && window->PreviousState() == WindowState::Tiled;

    if (wasTiled || wasFullscreenTile)
    {
        // Deliberately the *old* workspace's own reference monitor,
        // not `referenceMonitor` above (that one is `id`'s destination
        // - right for the TryTile() call below, wrong for what
        // survivor(s) left behind on `oldWorkspaceId` are about to
        // occupy).
        Monitor* oldShownOn = MonitorShowing(oldWorkspaceId);
        Monitor& oldReferenceMonitor = oldShownOn ? *oldShownOn : FocusedMonitor();

        int innerGap = m_config.GetInt("general.inner_gap", 6);
        int outerGap = m_config.GetInt("general.outer_gap", 8);
        Rect oldTilingArea = TilingArea(oldReferenceMonitor).Shrunk(outerGap);

        m_workspaces.Get(oldWorkspaceId).Tree().Remove(window, oldTilingArea, innerGap);
    }

    AssignWindowWorkspace(window, id);

    if (wasTiled && !TryTile(window, id, referenceMonitor))
    {
        // TryTile() only fails the capacity check, so the window isn't
        // in any tree right now - land it floating instead of forcing
        // an undersized tile. Explicit user intent ("move THIS window
        // to workspace `id`") still wins: it lands on workspace `id`,
        // just not tiled there.
        window->SetState(WindowState::Floating);

        Rect geometry = window->FloatingGeometry();

        if (geometry.width <= 0 || geometry.height <= 0)
            geometry = CenteredFloatingRect(referenceMonitor, 0.5f, 0.5f);

        window->SetGeometry(geometry);
        window->SetFloatingGeometry(geometry);

        Logger::Warning(
            "Workspace " + std::to_string(id) +
            " has no room for another tile without dropping below the "
            "configured minimum size - moved window " +
            std::to_string(static_cast<unsigned long>(window->Id())) +
            " there floating instead.");
    }
    else if (wasFullscreenTile)
    {
        // A window mid-fullscreen (Telegram's media viewer, a video
        // player, ...) should stay fullscreen right through a move to
        // another workspace, exactly as if it had just stayed put -
        // nothing above touched State() for this branch. All that's
        // still needed is a freshly reserved tiled slot on the *new*
        // workspace for it to restore into whenever it eventually
        // un-fullscreens, the same one TryTile() would hand a window
        // that opened there directly (see OccupiesTreeSlot()'s
        // comment for why this can't just reuse the old workspace's
        // now-removed leaf).
        if (TryTile(window, id, referenceMonitor))
        {
            // TryTile() always sets Tiled - it's still genuinely
            // fullscreen right now, so put that straight back.
            window->SetState(WindowState::Fullscreen);
        }
        else
        {
            // No room even for a restore slot on the target workspace -
            // the graceful fallback is exactly what un-fullscreening
            // onto an already-full workspace does elsewhere: land
            // floating instead, whenever it does eventually un-fullscreen.
            window->SetPreviousState(WindowState::Floating);
            window->SetFloatingGeometry(CenteredFloatingRect(referenceMonitor, 0.5f, 0.5f));
        }
    }

    // A window that was already floating (neither branch above ran)
    // keeps its FloatingGeometry() as-is when moved onto a background
    // workspace - there's no "correct" monitor to place it on until
    // something actually shows that workspace (RelocateOrphanedFloatingWindows()
    // is the general safety net for a rect that ends up nowhere real).
    // But if `id` is already visible on some *other* monitor right
    // now, the window is about to actually appear there immediately -
    // re-home its absolute coordinates into that monitor's space, the
    // same way MoveWindowToMonitor() does for an explicit monitor move,
    // so it doesn't just vanish off both screens.
    if (!wasTiled && !wasFullscreenTile && shownOn && shownOn != &FocusedMonitor())
    {
        Rect relocated = RelocateRectToMonitor(window->FloatingGeometry(), FocusedMonitor().WorkArea(), shownOn->WorkArea());
        window->SetGeometry(relocated);
        window->SetFloatingGeometry(relocated);
    }

    // No manual unmap here - Arrange() unmaps anything that ends up on
    // a workspace nothing is currently showing, and just as happily
    // maps it straight onto its new tile if `id` turns out to already
    // be visible on another monitor (moving a window *between* two
    // monitors that are both on screen right now is exactly the case
    // the old single-monitor "always unmap unconditionally" version of
    // this function could never actually hit).
    Arrange();
    FocusNextAvailable();
}

void WindowManager::MoveFocusedToMonitorCommand(const std::string& arg)
{
    ManagedWindow* window = m_repository.Focused();

    if (!window)
        return;

    Monitor* target = nullptr;

    if (arg == "left")       target = m_monitors.Neighbor(FocusedMonitor(), Direction::Left);
    else if (arg == "right") target = m_monitors.Neighbor(FocusedMonitor(), Direction::Right);
    else if (arg == "up")    target = m_monitors.Neighbor(FocusedMonitor(), Direction::Up);
    else if (arg == "down")  target = m_monitors.Neighbor(FocusedMonitor(), Direction::Down);
    else
    {
        try
        {
            target = m_monitors.ByIndex(std::stoi(arg));
        }
        catch (...)
        {
            target = nullptr;
        }
    }

    if (!target || target == &FocusedMonitor())
        return;

    MoveWindowToMonitor(window, *target);
    if (target->ActiveWorkspace() && window->Workspace() == target->ActiveWorkspace()->Id())
        m_placement.Observe(*window, {{"monitor", target->Name()}});
}

void WindowManager::MoveWindowToMonitor(ManagedWindow* window, Monitor& target)
{
    if (!window)
        return;

    Workspace* targetWorkspace = target.ActiveWorkspace();

    if (!targetWorkspace || window->Workspace() == targetWorkspace->Id())
        return;

    Monitor* sourceMonitor = MonitorShowing(window->Workspace());

    int oldWorkspaceId = window->Workspace();
    int targetWorkspaceId = targetWorkspace->Id();

    bool wasTiled = window->IsTiled();
    bool wasFullscreenTile =
        window->IsFullscreen() && window->PreviousState() == WindowState::Tiled;
    bool wasFullscreenFloat =
        window->IsFullscreen() && window->PreviousState() == WindowState::Floating;

    if (wasTiled || wasFullscreenTile)
    {
        Monitor& oldReferenceMonitor = sourceMonitor ? *sourceMonitor : FocusedMonitor();

        int innerGap = m_config.GetInt("general.inner_gap", 6);
        int outerGap = m_config.GetInt("general.outer_gap", 8);
        Rect oldTilingArea = TilingArea(oldReferenceMonitor).Shrunk(outerGap);

        m_workspaces.Get(oldWorkspaceId).Tree().Remove(window, oldTilingArea, innerGap);
    }

    AssignWindowWorkspace(window, targetWorkspaceId);
    window->SetMonitor(target.Id());

    if (wasTiled || wasFullscreenTile)
    {
        if (TryTile(window, targetWorkspaceId, target))
        {
            if (wasFullscreenTile)
                window->SetState(WindowState::Fullscreen);
        }
        else
        {
            // Moving Windows: "preserve floating state if floating" -
            // there's no floating state to preserve here (it was
            // tiled), but the same principle applies in spirit: a
            // window that can't keep the property it had (a real tile
            // slot) on the destination monitor still has to land
            // *somewhere* sane rather than fail the move outright, so
            // it floats there instead - exactly TryTile()'s own
            // capacity-exceeded fallback, just reached via a monitor
            // move instead of a fresh open.
            window->SetState(wasFullscreenTile ? WindowState::Fullscreen : WindowState::Floating);

            if (wasFullscreenTile)
                window->SetPreviousState(WindowState::Floating);

            Rect geometry = CenteredFloatingRect(target, 0.5f, 0.5f);
            window->SetGeometry(geometry);
            window->SetFloatingGeometry(geometry);
        }
    }
    else if (window->IsFloating() || wasFullscreenFloat)
    {
        // Moving Windows: "preserve floating state if floating" - kept
        // floating, but re-homed from the source monitor's coordinate
        // space into the destination's, at the same *relative*
        // position/size where that still fits, rather than always
        // recentering outright (a window docked to a corner stays
        // docked to the analogous corner) - see
        // RelocateRectToMonitor()'s comment.
        Rect fromArea = sourceMonitor ? sourceMonitor->WorkArea() : target.WorkArea();
        Rect relocated = RelocateRectToMonitor(window->FloatingGeometry(), fromArea, target.WorkArea());

        window->SetGeometry(relocated);
        window->SetFloatingGeometry(relocated);
    }
    // else: doesn't occupy a tree slot and isn't floating (e.g. a
    // scratchpad window, which ToggleScratchpadForFocused() handles
    // entirely on its own) - workspace/monitor bookkeeping only above
    // is all that's needed.

    // No manual unmap here - see the matching comment in
    // MoveFocusedToWorkspace(): Arrange() unmaps/maps everything based
    // on which workspaces are visible *after* the move, which for a
    // monitor move is unconditionally true for the destination (it's
    // that monitor's own ActiveWorkspace() by construction) and
    // depends on the source's own remaining state for the source.
    Arrange();

    // Focus stays on the source monitor (refocusing whatever's left
    // there, exactly like closing/moving-to-workspace a focused window
    // already does) rather than following the window across - matches
    // i3/bspwm's "move container to output" convention of not stealing
    // focus onto the destination just because something was thrown
    // over to it.
    if (sourceMonitor)
        FocusNextAvailableOn(*sourceMonitor);
}

void WindowManager::ToggleFloating()
{
    ManagedWindow* window = m_repository.Focused();

    if (!window || window->IsFullscreen())
        return;
    if (window->Expanded())
        ChangeState(window, 0, m_atoms.NET_WM_STATE_MAXIMIZED_VERT, m_atoms.NET_WM_STATE_MAXIMIZED_HORZ);

    const bool wasTiled = window->IsTiled();
    if (window->IsScratchpad())
    {
        // Release it from the scratchpad slot into an ordinary
        // floating window on the focused monitor's current workspace.
        m_scratchpad.Forget(window->Id());
        window->SetFloatingGeometry(window->Geometry());
        AssignWindowWorkspace(window, FocusedWorkspaceId());
        window->SetMonitor(FocusedMonitor().Id());
        window->SetState(WindowState::Floating);
    }
    else if (window->IsTiled())
    {
        Monitor* shownOn = MonitorShowing(window->Workspace());
        Monitor& referenceMonitor = shownOn ? *shownOn : FocusedMonitor();

        int innerGap = m_config.GetInt("general.inner_gap", 6);
        int outerGap = m_config.GetInt("general.outer_gap", 8);
        Rect tilingArea = TilingArea(referenceMonitor).Shrunk(outerGap);

        m_workspaces.Get(window->Workspace()).Tree().Remove(window, tilingArea, innerGap);

        Rect geometry = window->FloatingGeometry();

        if (geometry.width <= 0 || geometry.height <= 0)
            geometry = PreferredFloat(window, CenteredFloatingRect(referenceMonitor, 0.5f, 0.5f),
                                      referenceMonitor, ResolveWindowRules(RuleIdentityOf(*window)));

        window->SetGeometry(geometry);
        window->SetFloatingGeometry(geometry);
        window->SetState(WindowState::Floating);
    }
    else if (window->IsFloating())
    {
        window->SetFloatingGeometry(window->Geometry());

        Monitor* shownOn = MonitorShowing(window->Workspace());
        Monitor& referenceMonitor = shownOn ? *shownOn : FocusedMonitor();

        if (!TryTile(window, window->Workspace(), referenceMonitor))
        {
            // No room to tile it right now (bug #4's capacity check) -
            // simplest safe behaviour is to just leave it floating
            // rather than forcing an undersized tile; the user can
            // try again once something else closes.
            Logger::Warning(
                "Workspace " + std::to_string(window->Workspace()) +
                " has no room for another tile right now - window " +
                std::to_string(static_cast<unsigned long>(window->Id())) +
                " stays floating.");
        }
    }

    if (wasTiled != window->IsTiled())
        m_placement.Observe(*window, {{"mode", window->IsTiled() ? "tiled" : "floating"}});
    Arrange();
}

void WindowManager::ToggleFullscreen()
{
    ChangeState(m_repository.Focused(), 2, m_atoms.NET_WM_STATE_FULLSCREEN);
}

void WindowManager::ToggleScratchpadForFocused()
{
    if (!m_scratchpad.HasWindow())
    {
        ManagedWindow* window = m_repository.Focused();

        if (!window || window->IsScratchpad())
            return;

        if (window->OccupiesTreeSlot())
        {
            Monitor* shownOn = MonitorShowing(window->Workspace());
            Monitor& referenceMonitor = shownOn ? *shownOn : FocusedMonitor();

            int innerGap = m_config.GetInt("general.inner_gap", 6);
            int outerGap = m_config.GetInt("general.outer_gap", 8);
            Rect tilingArea = TilingArea(referenceMonitor).Shrunk(outerGap);

            m_workspaces.Get(window->Workspace()).Tree().Remove(window, tilingArea, innerGap);
        }

        window->SetPreviousState(window->State());
        window->SetState(WindowState::Scratchpad);
        m_connection.SetCardinal(window->Id(), m_atoms.NET_WM_DESKTOP, 0xffffffffUL);

        m_scratchpad.Assign(window->Id());

        window->IgnoreNextUnmap();
        m_connection.UnmapWindow(window->Id());

        Arrange();
        FocusNextAvailable();
        return;
    }

    bool nowVisible = m_scratchpad.Toggle();
    ManagedWindow* window = m_repository.Get(m_scratchpad.Window());

    if (!window)
        return;

    if (nowVisible)
    {
        float widthFraction  = m_config.GetPercent("scratchpad.width",  0.7f);
        float heightFraction = m_config.GetPercent("scratchpad.height", 0.7f);

        // The scratchpad is global - reachable from any workspace on
        // any monitor - so unlike an ordinary floating window it has
        // no "own" monitor to remember between toggles; it simply
        // reappears whichever monitor the user is actually on right
        // now, every time.
        Monitor& monitor = FocusedMonitor();

        Rect geometry = CenteredFloatingRect(monitor, widthFraction, heightFraction);
        window->SetGeometry(geometry);
        window->SetMonitor(monitor.Id());

        m_connection.MoveResizeWindow(window->Id(), geometry);
        m_connection.SetBorderWidth(window->Id(), window->BorderWidth());
        m_connection.MapWindow(window->Id());
        Restack();

        Focus(window->Id());
        UpdateAllBars();
    }
    else
    {
        window->IgnoreNextUnmap();
        m_connection.UnmapWindow(window->Id());

        Restack();
        if (window->Focused())
            FocusNextAvailable();

        UpdateAllBars();
    }
}

void WindowManager::CloseFocused()
{
    ManagedWindow* window = m_repository.Focused();

    if (!window)
        return;

    m_connection.CloseWindow(window->Id(), m_atoms);
}

void WindowManager::FocusDirection(Direction direction)
{
    ManagedWindow* window = m_repository.Focused();

    if (!window || !window->IsTiled() || window->Expanded())
        return;

    ManagedWindow* neighbor =
        m_workspaces.Get(window->Workspace()).Tree().FindNeighbor(window, direction);

    if (neighbor)
        Focus(neighbor->Id());
}

void WindowManager::MoveFocusedDirection(Direction direction)
{
    ManagedWindow* window = m_repository.Focused();

    if (!window || !window->IsTiled() || window->Expanded())
        return;

    ManagedWindow* neighbor =
        m_workspaces.Get(window->Workspace()).Tree().FindNeighbor(window, direction);

    if (neighbor)
        SwapWindows(window, neighbor);
}

void WindowManager::FocusCycle(int step)
{
    Workspace* workspace = FocusedMonitor().ActiveWorkspace();

    if (!workspace)
        return;

    auto visible = m_repository.Visible(workspace->Id());

    if (visible.empty())
        return;

    ManagedWindow* current = m_repository.Focused();

    auto it = std::find(visible.begin(), visible.end(), current);

    int index = (it != visible.end())
        ? static_cast<int>(std::distance(visible.begin(), it))
        : 0;

    int count = static_cast<int>(visible.size());
    int next = ((index + step) % count + count) % count;

    Focus(visible[static_cast<std::size_t>(next)]->Id());
}

void WindowManager::RotateFocused()
{
    ManagedWindow* window = m_repository.Focused();

    if (!window || !window->IsTiled() || window->Expanded())
        return;

    m_workspaces.Get(window->Workspace()).Tree().Rotate(window);
    Arrange();

    // Rotating one split can shift every other tile sharing that
    // split's ancestor chain - see SyncFocusToPointer()'s own comment.
    SyncFocusToPointer();
}

void WindowManager::FlipFocused()
{
    ManagedWindow* window = m_repository.Focused();

    if (!window || !window->IsTiled() || window->Expanded())
        return;

    m_workspaces.Get(window->Workspace()).Tree().Flip(window);
    Arrange();
    SyncFocusToPointer();
}

void WindowManager::ReloadConfig()
{
    Config next;
    if (!next.Load(m_configPath))
    {
        Logger::Warning("Could not reload " + m_configPath);
        return;
    }
    const bool modeOnly = m_config.OnlyModeChanged(next);
    const bool keyboardChanged = next.GetString("keyboard.layouts") != m_config.GetString("keyboard.layouts") ||
        next.GetString("keyboard.variants") != m_config.GetString("keyboard.variants") ||
        next.GetString("keyboard.layout_toggle") != m_config.GetString("keyboard.layout_toggle");
    m_config = std::move(next);
    m_placement.Select(ReadMode(m_config));
    if (modeOnly)
    {
        if (m_launcher.FileSearch() != m_config.GetBool("launcher.file_search", true))
            m_launcher.ConfigureSearch(SearchPaths::From(m_config));
        return; // No regrabs, restack or mutation of the live window graph.
    }

    m_keyboard.Configure(m_config);
    if (m_emojiEscapeGrabbed)
        SetEmojiEscapeGrab(true);
    m_mouse.Configure(m_config);
    m_launcher.Configure(m_config, MonitorForModal().Geometry());
    m_notepad.Configure(m_config, MonitorForModal().Geometry());
    m_emojiPicker.Configure(m_config);

    m_windowRules = LoadWindowRules(m_config);
    m_monitors.SetRules(LoadMonitorRules(m_config));

    m_wallpaperManager.Configure(m_config);
    m_wallpaperManager.ApplyToRoot(m_connection, m_monitors);
    if (m_lockScreen.IsLocked()) m_lockScreen.Reposition(m_monitors, m_wallpaperManager);

    InitializeNotificationCenter();

    m_fileManager =
        m_config.GetString(
            "launcher.file_manager",
            "default");

    if (keyboardChanged) ApplyKeyboardLayouts();
    ConfigurePanel(m_config);
    m_powerMenu.Configure(m_config);
    RefreshMonitorWorkAreas();

    Arrange();
}

void WindowManager::ApplyKeyboardLayouts()
{
    m_keyboardGroupRestore.reset();
    auto groups = ParseKeyboardLayouts(m_config.GetString("keyboard.layouts", "us"),
                                       m_config.GetString("keyboard.variants"));
    if (groups.empty()) return;
    if (groups.size() > XkbNumKbdGroups || std::any_of(groups.begin(), groups.end(), [](const auto& group)
        {
            return !ValidKeyboardToken(group.layout) || (!group.variant.empty() && !ValidKeyboardToken(group.variant));
        }))
    {
        Logger::Warning("Keyboard layouts were kept because the requested layout list is invalid");
        return;
    }

    auto* display = m_connection.GetDisplay();
    auto current = ReadKeyboardRules(display);
    XkbStateRec state{};
    if (XkbGetState(display, XkbUseCoreKbd, &state) == Success && state.group < current.layouts.size())
    {
        auto match = std::find(groups.begin(), groups.end(), current.layouts[state.group]);
        if (match != groups.end())
        {
            m_keyboardRulesAtom = XInternAtom(display, "_XKB_RULES_NAMES", False);
            m_keyboardGroupRestore = KeyboardGroupRestore{
                groups, static_cast<unsigned>(match - groups.begin()),
                std::chrono::steady_clock::now() + std::chrono::seconds(3)};
        }
    }
    const auto args = KeyboardMapArguments(current, groups,
        m_config.GetString("keyboard.layout_toggle", "grp:alt_shift_toggle"));
    if (Process::SpawnArgs(args, m_connection.DisplayName()) < 0)
    {
        m_keyboardGroupRestore.reset();
        Logger::Warning("Could not start setxkbmap. Keyboard layouts were kept");
    }
}

void WindowManager::RunAutostart()
{
    // Autostart is a property of the login SESSION, not of this
    // process. kohiko-session restarts kohiko after a crash inside the
    // same X session - with every autostarted application still
    // running - and an unconditional RunAutostart() here would launch
    // the whole list a second time on top of them (the apps' windows
    // are adopted by AdoptExistingWindows() just before, which is
    // Session Restore's job, not a reason to start them again). So the
    // first start in a session launches things and leaves a marker on
    // the root window - which belongs to the X server and so outlives
    // this process but not the session - and later starts leave the
    // already-running programs alone.
    //
    // The marker holds a token for the *login* (logind's
    // XDG_SESSION_ID when there is one), so a display manager that
    // reuses one X server across logins still launches autostart for
    // the next user rather than mistaking it for a restart.
    static constexpr const char* kAutostartMarker = "_KOHIKO_AUTOSTART_DONE";

    unsigned long sessionToken = 1;

    if (const char* sessionId = std::getenv("XDG_SESSION_ID"); sessionId && *sessionId)
    {
        sessionToken = 2166136261u; // FNV-1a, 32-bit

        for (const char* c = sessionId; *c; ++c)
        {
            sessionToken ^= static_cast<unsigned char>(*c);
            sessionToken *= 16777619u;
            sessionToken &= 0xffffffffu;
        }

        sessionToken |= 2; // never collides with the "no session id" token (1)
    }

    if (m_connection.RootMarkerEquals(kAutostartMarker, sessionToken))
    {
        Logger::Info(
            "autostart already ran in this login session (Kohiko was restarted) - "
            "not launching the startup programs again");
        return;
    }

    m_connection.SetRootMarker(kAutostartMarker, sessionToken);

    // Everything that can ask for a program to be started, gathered
    // into one plan so no program is launched twice just because two
    // mechanisms mention it - see AutostartPlan.h for the rules.
    AutostartInputs inputs;

    inputs.programs = Utils::SplitWhitespace(m_config.GetString("auto_start_programs"));
    inputs.xdgEntries = CollectXdgAutostartEntries();
    for (const auto& line : m_config.GetAll("autostart.entry"))
    {
        auto entry = ParseStartupEntry(line);
        if (!entry || entry->workspace > m_workspaces.Count())
        {
            Logger::Warning("Skipped an invalid startup entry or unavailable workspace");
            continue;
        }
        auto executable = entry->desktop ? Applications::InspectStartup(entry->target).executable : std::string{};
        inputs.managed.push_back({std::move(*entry), std::move(executable)});
    }

    // `workspace<N>=` is autostart with a target workspace attached -
    // e.g.
    //
    //   workspace1=zen-browser
    //   workspace2=discord telegram-desktop
    //   workspace3=steam
    //
    // Every program listed launches exactly like `auto_start_programs`
    // (space-separated, through `/bin/sh -c`) - the only difference is
    // that whichever window(s) it opens land on workspace N once they
    // actually show up, however long that takes (Steam and friends are
    // never instant), instead of wherever happened to be focused at the
    // moment Kohiko itself started.
    for (int workspaceId = 1; workspaceId <= m_workspaces.Count(); ++workspaceId)
    {
        std::string key = "workspace" + std::to_string(workspaceId);

        for (const std::string& program : Utils::SplitWhitespace(m_config.GetString(key)))
            inputs.workspacePrograms.emplace_back(workspaceId, program);
    }

    AutostartPlan plan = PlanAutostart(inputs);

    for (const AutostartSkipped& skipped : plan.skipped)
    {
        std::string name = skipped.item.source == AutostartItem::Source::Xdg
            ? "XDG autostart entry " + skipped.item.desktopId + " (" + skipped.item.command + ")"
            : "auto_start_programs entry " + skipped.item.command;

        Logger::Info("not launching " + name + " - " + skipped.reason);
    }

    // A window is only ever eligible for a workspace<N>= placement for
    // a bounded time after its process launches - long enough to cover
    // a genuinely slow starter, not so long that the same process
    // opening some unrelated window an hour into the session gets
    // silently redirected too.
    static constexpr auto kWorkspaceAutostartWindow = std::chrono::seconds(60);

    std::chrono::steady_clock::time_point expiry =
        std::chrono::steady_clock::now() + kWorkspaceAutostartWindow;

    for (const AutostartItem& item : plan.launch)
    {
        const auto& display = m_connection.DisplayName();
        std::vector<long> pids;
        bool minimized = item.mode == StartupMode::Minimized;
        if (item.source == AutostartItem::Source::Xdg)
            pids.push_back(Process::SpawnArgs({"kohiko-open", "--autostart", item.desktopId + ".desktop"}, display));
        else if (item.desktopId.empty())
            pids.push_back(Process::Spawn(item.command, display));
        else
        {
            const auto support = Applications::InspectStartup(item.desktopId);
            if (item.mode == StartupMode::Tray)
            {
                if (support.trayExecutable.empty())
                    Logger::Warning("No supported tray startup for " + item.desktopId);
                else
                    pids.push_back(Process::SpawnArgs({support.trayExecutable}, display));
            }
            else if (support.canTrackProcess && (item.workspace || minimized))
            {
                try { pids = Applications::LaunchStartupProcess(item.desktopId, display); }
                catch (const std::exception& error) { Logger::Warning(error.what()); }
            }
            else
            {
                if (minimized) Logger::Warning("Process tracking unavailable for " + item.desktopId + ". Starting normally");
                minimized = false;
                pids.push_back(Process::SpawnArgs({"kohiko-open", "--launch", item.desktopId}, display));
            }
        }
        for (auto pid : pids)
            if (pid > 0) m_pendingWorkspaceAutostarts.push_back({pid, item.workspace, expiry, minimized});
    }
}

std::vector<std::pair<std::string, std::string>> WindowManager::CollectXdgAutostartEntries()
{
    std::vector<std::pair<std::string, std::string>> entries;

    // Desktop IDs already resolved by a higher-priority directory -
    // once a given basename has been decided (launch it, or explicitly
    // don't), a same-named file further down the list is a system
    // fallback the user/admin has already overridden and must be
    // ignored outright, not merged with or fallen back to. See
    // Xdg::AutostartDirs()'s comment for why the list is ordered this
    // way in the first place.
    std::vector<std::string> seenIds;

    for (const std::filesystem::path& dir : Xdg::AutostartDirs())
    {
        std::error_code ec;

        if (!std::filesystem::is_directory(dir, ec))
            continue; // no autostart entries here - e.g. no ~/.config/autostart at all, which is normal

        std::filesystem::directory_iterator it(dir, ec);
        std::filesystem::directory_iterator end;

        for (; !ec && it != end; it.increment(ec))
        {
            const std::filesystem::path& path = it->path();

            if (path.extension() != ".desktop")
                continue;

            std::string desktopId = path.stem().string();

            if (std::find(seenIds.begin(), seenIds.end(), desktopId) != seenIds.end())
                continue;

            seenIds.push_back(desktopId);

            std::optional<DesktopEntry> entry = ParseDesktopFile(path, 0);

            if (entry && ShouldAutostart(*entry))
                entries.emplace_back(desktopId, entry->exec);
        }
    }

    return entries;
}

std::optional<int> WindowManager::StartupWorkspace(long pid, bool& minimized) const
{
    if (pid <= 0)
        return std::nullopt;
    const auto now = std::chrono::steady_clock::now();
    for (const auto& pending : m_pendingWorkspaceAutostarts)
    {
        if (now < pending.expiry &&
            (pending.pid == pid || Process::IsDescendantOf(pid, static_cast<pid_t>(pending.pid))))
        {
            minimized = pending.minimized;
            return pending.workspace;
        }
    }
    return std::nullopt;
}

Monitor& WindowManager::MonitorForModal() const
{
    Monitor* monitor =
        m_monitors.Containing(m_connection.QueryPointer());

    if (!monitor)
        monitor = m_monitors.Focused();

    if (!monitor)
        monitor = &m_monitors.Primary();

    return *monitor;
}

void WindowManager::ChooseWindowRuleForFocused(const std::string& scope)
{
    ManagedWindow* focused = m_repository.Focused();

    if (!focused)
        return;

    // The rule is written for what this window says it is RIGHT NOW,
    // read from X11 - not what it said when it was first managed.
    RefreshWindowIdentity(*focused);

    std::string appKey = WindowRule::AppKeyFor(focused->ClassName(), focused->InstanceName());

    if (appKey.empty())
    {
        Logger::Warning("choose_window: the focused window sets neither WM_CLASS class nor instance, so no window rule can match it");
        return;
    }

    // Which windows of the application the dialog's rule covers.
    // `app` / `role` / `type` / `role+type` open the dialog on exactly
    // that kind (the whole application, or the focused window's
    // WM_WINDOW_ROLE / window type): the way one application's
    // differently-behaving windows (a browser and its Picture-in-Picture
    // overlay) get independent rules. A scope the focused window cannot
    // satisfy is refused instead of quietly falling back to the whole
    // application.
    std::string scopeArg;

    // No argument: the dialog opens on the kind of rule that already
    // applies to this window (see ChooseWindowModel::BuildScopeChoices)
    // and lets the person pick between "All windows" and this window's
    // role/type in the dialog itself. An explicit scope opens it on
    // exactly that one.
    if (scope == "app")
    {
        scopeArg = " --scope app";
    }
    else if (scope == "role" || scope == "type" || scope == "role+type")
    {
        if ((scope == "role" || scope == "role+type") && focused->Role().empty())
        {
            Logger::Warning("choose_window " + scope + ": the focused window has no WM_WINDOW_ROLE, so a rule cannot be scoped to it");
            return;
        }

        if ((scope == "type" || scope == "role+type") && focused->WindowType().empty())
        {
            Logger::Warning("choose_window " + scope + ": the focused window declares no _NET_WM_WINDOW_TYPE, so a rule cannot be scoped to it");
            return;
        }

        scopeArg = " --scope " + scope;
    }
    else if (!scope.empty())
    {
        Logger::Warning("choose_window: unknown scope \"" + scope + "\" (use app, role, type or role+type)");
        return;
    }

    // The dialog is a separate process (see ChooseWindowDialog.h) -
    // this only hands it the identity of the window to write a rule
    // for. Everything goes through ShellQuote(): a title is arbitrary
    // text from another program and must never reach /bin/sh as code.
    std::string command =
        "kohiko-choose-window --parent " + std::to_string(focused->Id()) +
        " --app " + Utils::ShellQuote(appKey) +
        " --class " + Utils::ShellQuote(focused->ClassName()) +
        " --instance " + Utils::ShellQuote(focused->InstanceName()) +
        " --title " + Utils::ShellQuote(focused->Title()) +
        " --role " + Utils::ShellQuote(focused->Role()) +
        " --type " + Utils::ShellQuote(focused->WindowType()) +
        scopeArg;

    Process::Spawn(command, m_connection.DisplayName());
}

void WindowManager::ToggleLauncher()
{
    if (m_lockScreen.IsLocked())
        return;
    if (m_launcher.IsOpen())
    {
        CloseLauncher(false);
        return;
    }

    if (m_notepad.IsOpen())
        CloseNotepad();

    ManagedWindow* focused = m_repository.Focused();
    m_focusBeforeModal = focused ? focused->Id() : 0;

    m_launcher.Reposition(MonitorForModal().Geometry());
    m_launcher.Open();
    m_connection.SetInputFocus(m_launcher.WindowId());
}

void WindowManager::CloseLauncher(bool run)
{
    if (!m_launcher.IsOpen())
        return;

    // Enter was accepted: capture exactly what is selected RIGHT NOW as
    // an immutable value, once, before anything else can change the
    // Launcher's page, query or selection. Everything after this line
    // works on `request`, never on the Launcher.
    LaunchRequest request;

    if (run)
        request = m_launcher.TakeLaunchRequest();

    m_launcher.Close();
    RestoreFocusAfterModal();

    if (run)
        SubmitLaunch(request);
}

void WindowManager::SubmitLaunch(const LaunchRequest& request)
{
    namespace fs = std::filesystem;

    switch (request.kind)
    {
        case LaunchRequest::Kind::OpenFolder:
        {
            std::string folder = fs::path(request.path).parent_path().string();

            if (m_fileManager.empty() || m_fileManager == "xdg-open" || m_fileManager == "default")
                Process::SpawnArgs({"kohiko-open", "--", folder}, m_connection.DisplayName());
            else
                Process::SpawnWithPath(m_fileManager, folder, m_connection.DisplayName());
            break;
        }
        case LaunchRequest::Kind::Application:
            Process::SpawnArgs({"kohiko-open", "--launch", request.command + ".desktop"}, m_connection.DisplayName());
            break;
        case LaunchRequest::Kind::Uri:
            Process::SpawnArgs({"kohiko-open", "--", request.command}, m_connection.DisplayName());
            break;

        case LaunchRequest::Kind::Command:
            // The workspace this application's window opens on is NOT
            // decided here. It is decided when the window asks to be
            // mapped (Manage(): the workspace the focused monitor shows
            // at that moment - the user's latest context, however long
            // the application took to start - unless an explicit
            // Window Rule names one). Nothing about the Launcher's own
            // workspace is recorded, so there is nothing that can go stale.
            Process::Spawn(
                request.command,
                m_connection.DisplayName());
            break;

        case LaunchRequest::Kind::Nothing:
            break;
    }
}

void WindowManager::ToggleNotepad()
{
    if (m_lockScreen.IsLocked())
        return;
    if (m_notepad.IsOpen())
    {
        CloseNotepad();
        return;
    }

    if (m_launcher.IsOpen())
        CloseLauncher(false);

    ManagedWindow* focused = m_repository.Focused();
    m_focusBeforeModal = focused ? focused->Id() : 0;

    std::vector<std::pair<std::string, Rect>> areas;
    for (const auto& mon : m_monitors.All())
        areas.emplace_back(mon->Name(), mon->WorkArea());
    Monitor& fallback = MonitorForModal();
    m_notepad.EnsureVisible(areas, fallback.Name(), fallback.WorkArea());
    m_notepad.Open();
    RaiseModalWindows();
    UpdateAllBars();
    m_connection.SetInputFocus(m_notepad.WindowId());
}

void WindowManager::CloseNotepad()
{
    if (!m_notepad.IsOpen())
        return;

    m_notepadDragging = false;
    m_notepadResizing = false;
    m_notepad.Close();
    UpdateAllBars();

    RestoreFocusAfterModal();
}

void WindowManager::SetEmojiEscapeGrab(bool grabbed)
{
    Display* d = m_connection.GetDisplay();
    if (!d) return;
    unsigned int escCode = m_connection.KeysymToKeycode(XK_Escape);
    if (!escCode) return;
    if (grabbed)
    {
        m_connection.GrabKey(escCode, AnyModifier);
        m_emojiEscapeGrabbed = true;
        m_emojiEscapeKeycode = escCode;
    }
    else if (m_emojiEscapeGrabbed)
    {
        m_connection.UngrabKey(m_emojiEscapeKeycode, AnyModifier);
        m_emojiEscapeGrabbed = false;
        m_keyboard.RegrabKey(escCode);
    }
}

void WindowManager::OpenEmojiPicker()
{
    if (m_lockScreen.IsLocked() || m_suppressEscapeUntilRelease)
        return;
    if (m_emojiPicker.IsOpen())
    {
        m_emojiPicker.Raise();
        m_emojiPicker.SetKeyboardFocused(true);
        m_connection.SetInputFocus(m_emojiPicker.WindowId());
        return;
    }
    ManagedWindow* focused = m_repository.Focused();
    m_focusBeforeEmoji = focused ? focused->Id() : 0;

    std::vector<std::pair<std::string, Rect>> areas;
    for (const auto& mon : m_monitors.All())
        areas.emplace_back(mon->Name(), mon->WorkArea());
    Monitor& fallback = MonitorForModal();
    m_emojiPicker.EnsureVisible(areas, fallback.Name(), fallback.WorkArea());
    m_emojiPicker.Open();
    if (m_emojiPicker.IsOpen())
    {
        SetEmojiEscapeGrab(true);
        RaiseModalWindows();
        m_connection.SetInputFocus(m_emojiPicker.WindowId());
    }
}

void WindowManager::CloseEmojiPicker()
{
    if (!m_emojiPicker.IsOpen())
        return;
    m_mouse.CancelEmojiDrag();
    m_emojiDragging = false;
    const bool hadFocus = m_emojiPicker.HasKeyboardFocus() ||
                          m_connection.CurrentFocus() == m_emojiPicker.WindowId();
    m_emojiPicker.Close();
    if (!m_suppressEscapeUntilRelease)
        SetEmojiEscapeGrab(false);
    if (hadFocus && !m_lockScreen.IsLocked())
    {
        if (m_notepad.IsOpen())
            m_connection.SetInputFocus(m_notepad.WindowId());
        else if (m_launcher.IsOpen())
            m_connection.SetInputFocus(m_launcher.WindowId());
        else if (m_powerMenu.IsOpen())
            m_connection.SetInputFocus(m_powerMenu.WindowId());
        else if (auto* prev = FocusTarget(m_repository.Get(m_focusBeforeEmoji)))
            Focus(prev->Id(), false);
        else if (auto* focused = FocusTarget(m_repository.Focused()))
            Focus(focused->Id(), false);
        else
            FocusNextAvailableOn(FocusedMonitor(), true);
    }
    m_focusBeforeEmoji = 0;
}

bool WindowManager::IsPointOnEmojiPicker(const Point& cursor) const
{
    return m_emojiPicker.IsOpen() && m_emojiPicker.Geometry().Contains(cursor);
}

bool WindowManager::BeginEmojiPointerAction(const XButtonEvent& event, const Point& cursor)
{
    if (m_lockScreen.IsLocked() || !m_emojiPicker.IsOpen())
        return false;
    const bool hit = (event.subwindow == m_emojiPicker.WindowId()) ||
                     (event.window == m_emojiPicker.WindowId()) ||
                     m_emojiPicker.Geometry().Contains(cursor);
    if (!hit)
        return false;
    const Rect r = m_emojiPicker.Geometry();
    m_emojiDragging = true;
    m_emojiDragOffsetX = cursor.x - r.x;
    m_emojiDragOffsetY = cursor.y - r.y;
    RaiseModalWindows();
    return true;
}

void WindowManager::UpdateEmojiDrag(const Point& cursor)
{
    if (!m_emojiDragging || !m_emojiPicker.IsOpen())
        return;
    Point next{cursor.x - m_emojiDragOffsetX, cursor.y - m_emojiDragOffsetY};
    Point center{next.x + m_emojiPicker.Geometry().width / 2, next.y + m_emojiPicker.Geometry().height / 2};
    Monitor* under = m_monitors.Containing(center);
    m_emojiPicker.SetPosition(next, under ? under->Name() : m_emojiPicker.MonitorName(), false);
}

void WindowManager::EndEmojiDrag(const Point& cursor)
{
    if (!m_emojiDragging)
        return;
    m_emojiDragging = false;
    Rect r = m_emojiPicker.Geometry();
    r.x = cursor.x - m_emojiDragOffsetX;
    r.y = cursor.y - m_emojiDragOffsetY;
    Monitor* landed = m_monitors.Containing({r.CenterX(), r.CenterY()});
    Monitor& mon = landed ? *landed : FocusedMonitor();
    r = r.ClampedTo(mon.WorkArea(), EmojiPicker::kBorderWidth);
    m_emojiPicker.SetPosition({r.x, r.y}, mon.Name(), true);
}

void WindowManager::HandleKeyRelease(const XKeyEvent& event)
{
    if (!m_suppressEscapeUntilRelease)
        return;
    if (event.keycode != m_emojiEscapeKeycode)
        return;
    // Ignore X11 auto-repeat synthetic KeyRelease paired with an immediate KeyPress.
    Display* d = m_connection.GetDisplay();
    if (d && !m_connection.HasDetectableAutoRepeat() && XEventsQueued(d, QueuedAfterReading) > 0)
    {
        XEvent next{};
        XPeekEvent(d, &next);
        if (next.type == KeyPress && next.xkey.keycode == event.keycode && next.xkey.time == event.time)
            return;
    }
    m_suppressEscapeUntilRelease = false;
    if (!m_emojiPicker.IsOpen() && m_emojiEscapeGrabbed)
        SetEmojiEscapeGrab(false);
}

bool WindowManager::BeginNotepadPointerAction(const XButtonEvent& event, bool move, const Point& cursor)
{
    if (m_lockScreen.IsLocked() || !m_notepad.IsOpen())
        return false;
    const bool hit = (event.subwindow == m_notepad.WindowId()) ||
                     (event.window == m_notepad.WindowId()) ||
                     m_notepad.Geometry().Contains(cursor);
    if (!hit)
        return false;
    // Do not intercept if the Emoji Picker sits directly on top under the cursor.
    if (m_emojiPicker.IsOpen() && m_emojiPicker.Geometry().Contains(cursor))
        return false;

    m_resizeStartRect = m_notepad.Geometry();
    m_resizeStartCursor = cursor;
    if (move)
    {
        m_notepadDragging = true;
        m_dragOffsetX = cursor.x - m_resizeStartRect.x;
        m_dragOffsetY = cursor.y - m_resizeStartRect.y;
    }
    else
    {
        m_notepadResizing = true;
        m_resizeFromLeft = cursor.x < m_resizeStartRect.CenterX();
        m_resizeFromTop = cursor.y < m_resizeStartRect.CenterY();
    }
    RaiseModalWindows();
    return true;
}

void WindowManager::UpdateNotepadDrag(const Point& cursor)
{
    if (!m_notepadDragging || !m_notepad.IsOpen())
        return;
    Rect r = m_notepad.Geometry();
    r.x = cursor.x - m_dragOffsetX;
    r.y = cursor.y - m_dragOffsetY;
    Monitor* under = m_monitors.Containing({r.CenterX(), r.CenterY()});
    m_notepad.SetGeometry(r, under ? under->Name() : m_notepad.MonitorName(), false);
}

void WindowManager::EndNotepadDrag(const Point& cursor)
{
    if (!m_notepadDragging)
        return;
    m_notepadDragging = false;
    Rect r = m_notepad.Geometry();
    r.x = cursor.x - m_dragOffsetX;
    r.y = cursor.y - m_dragOffsetY;
    Monitor* landed = m_monitors.Containing({r.CenterX(), r.CenterY()});
    Monitor& mon = landed ? *landed : FocusedMonitor();
    r = r.ClampedTo(mon.WorkArea(), Notepad::kBorderWidth);
    m_notepad.SetGeometry(r, mon.Name(), true);
}

void WindowManager::UpdateNotepadResize(const Point& cursor)
{
    if (!m_notepadResizing || !m_notepad.IsOpen())
        return;
    int dx = cursor.x - m_resizeStartCursor.x;
    int dy = cursor.y - m_resizeStartCursor.y;
    Rect r = m_resizeStartRect;
    if (m_resizeFromLeft) { r.x += dx; r.width -= dx; }
    else { r.width += dx; }
    if (m_resizeFromTop) { r.y += dy; r.height -= dy; }
    else { r.height += dy; }

    Monitor* mon = m_monitors.Containing({m_resizeStartRect.CenterX(), m_resizeStartRect.CenterY()});
    Rect area = (mon ? *mon : FocusedMonitor()).WorkArea();
    int maxW = std::max(Notepad::kMinWidth, area.width - 2 * Notepad::kBorderWidth);
    int maxH = std::max(Notepad::kMinHeight, area.height - 2 * Notepad::kBorderWidth);
    r.width = std::clamp(r.width, Notepad::kMinWidth, maxW);
    r.height = std::clamp(r.height, Notepad::kMinHeight, maxH);
    if (m_resizeFromLeft) r.x = m_resizeStartRect.Right() - r.width;
    if (m_resizeFromTop) r.y = m_resizeStartRect.Bottom() - r.height;
    r = r.ClampedTo(area, Notepad::kBorderWidth);
    m_notepad.SetGeometry(r, (mon ? *mon : FocusedMonitor()).Name(), false);
}

void WindowManager::EndNotepadResize(const Point& cursor)
{
    if (!m_notepadResizing)
        return;
    UpdateNotepadResize(cursor);
    m_notepadResizing = false;
    Monitor* mon = m_monitors.Containing({m_notepad.Geometry().CenterX(), m_notepad.Geometry().CenterY()});
    Monitor& finalMon = mon ? *mon : FocusedMonitor();
    Rect r = m_notepad.Geometry().ClampedTo(finalMon.WorkArea(), Notepad::kBorderWidth);
    m_notepad.SetGeometry(r, finalMon.Name(), true);
}

void WindowManager::RestoreFocusAfterModal()
{
    // The window that had focus when the Launcher/Notepad was opened is
    // only the right one to give focus back to if the user is still
    // looking at it. If they switched workspace while the modal was
    // open, that window is on a workspace nobody is showing any more -
    // Focus() on it would mark an invisible window as "the focused
    // window" (and ask X to focus an unmapped window), so the next
    // `close` shortcut or title in the bar would act on something that
    // is not on screen. ReconcileModalsAfterWorkspaceChange() normally
    // keeps m_focusBeforeModal current; this check is the backstop.
    ManagedWindow* previous = m_focusBeforeModal != 0 ? m_repository.Get(m_focusBeforeModal) : nullptr;

    if (FocusTarget(previous))
        Focus(m_focusBeforeModal);
    else
        FocusNextAvailable();

    m_focusBeforeModal = 0;
}

void WindowManager::ReconcileModalsAfterWorkspaceChange()
{
    const bool launcherOpen = m_launcher.IsOpen();
    const bool notepadOpen = m_notepad.IsOpen();

    if (!launcherOpen && !notepadOpen)
        return;

    // 1. The window to give focus back to when the modal closes is
    //    whichever window is focused NOW, on the workspace the user
    //    switched to - not the one from the workspace the modal was
    //    opened on (which may be hidden by now).
    ManagedWindow* focused = m_repository.Focused();
    m_focusBeforeModal = focused ? focused->Id() : 0;

    // 2. The Launcher follows the user: same box, same query, same
    //    selection, page and scroll position (Reposition() only moves
    //    the window), placed on the monitor that is focused now. It is
    //    redrawn only if it actually landed somewhere with a different
    //    geometry (another monitor), not on every switch.
    if (launcherOpen)
    {
        Rect before = m_launcher.Geometry();
        m_launcher.Reposition(FocusedMonitor().Geometry());

        const Rect& after = m_launcher.Geometry();

        if (before.x != after.x || before.y != after.y ||
            before.width != after.width || before.height != after.height)
            m_launcher.HandleExpose();
    }
    else
    {
        std::vector<std::pair<std::string, Rect>> areas;
        for (const auto& mon : m_monitors.All())
            areas.emplace_back(mon->Name(), mon->WorkArea());
        Monitor& fallback = FocusedMonitor();
        m_notepad.EnsureVisible(areas, fallback.Name(), fallback.WorkArea());
    }

    // 3. The workspace switch just focused a window on the new
    //    workspace (FocusMonitor()); the modal must keep keyboard
    //    focus and its place on top. Done right here, synchronously -
    //    waiting for HandleFocusIn()'s correction would leave a window
    //    in which keystrokes typed into the modal reach the application.
    RaiseModalWindows();
    if (const auto modal = ActiveModalWindow(); modal != None)
        m_connection.SetInputFocus(modal);
}

std::string WindowManager::DumpLauncherJson() const
{
    std::ostringstream out;

    out << "{\"open\":" << (m_launcher.IsOpen() ? "true" : "false")
        << ",\"query\":" << Json::String(m_launcher.Query()) << ",\"selected\":" << m_launcher.SelectedIndex()
        << ",\"scroll\":" << m_launcher.ScrollOffset() << ",\"matches\":" << m_launcher.MatchCount()
        << ",\"rows\":" << m_launcher.VisibleRows() << ",\"file_pending\":" << m_launcher.FilePending()
        << ",\"file_search\":" << (m_launcher.FileSearch() ? "true" : "false")
        << ",\"index_active\":" << (m_launcher.IndexActive() ? "true" : "false")
        << ",\"placeholder\":" << Json::String(m_launcher.Placeholder())
        << ",\"files\":" << m_launcher.FileCount() << ",\"decodes\":" << m_launcher.Decodes()
        << ",\"selected_label\":" << Json::String(m_launcher.SelectedLabel())
        << ",\"x\":" << m_launcher.Geometry().x << ",\"y\":" << m_launcher.Geometry().y
        << ",\"width\":" << m_launcher.Geometry().width << ",\"height\":" << m_launcher.Geometry().height
        << ",\"workspace\":" << FocusedWorkspaceId() << ",\"window\":" << m_launcher.WindowId()
        << ",\"focus_target\":" << m_focusBeforeModal << "}";

    return out.str();
}


void WindowManager::ApplyTileDirections(ManagedWindow* window, const std::vector<Direction>& directions)
{
    if (directions.empty())
        return;

    BSPTree& tree = m_workspaces.Get(window->Workspace()).Tree();

    // FindNeighbor() reads each leaf's slot rectangle, and those are
    // only computed by Arrange(). Manage() calls this straight after
    // TryTile() has inserted the new window - before the layout has
    // been run - so without laying the tree out first the new leaf has
    // no geometry yet and has no neighbors in ANY direction: the walk
    // below would silently do nothing for exactly the windows it exists
    // for (each swap inside the loop re-arranges, which is why only the
    // first lookup was ever affected).
    Arrange();

    // Bounded walk: repeatedly trades places with whichever neighbor
    // sits one step further toward the requested edge until there is
    // nothing left in that direction to trade with (the window is
    // flush against that edge) - exactly what a manual
    // Super+Shift+h/j/k/l move all the way to the edge would do by
    // hand, done once per newly-opened window that a rule asks to be
    // there. kMaxHopsPerDirection is purely a defensive bound against
    // any pathological tree shape; a normal handful-of-windows
    // workspace always runs out of neighbors long before hitting it.
    constexpr int kMaxHopsPerDirection = 16;

    for (Direction direction : directions)
    {
        for (int hop = 0; hop < kMaxHopsPerDirection; ++hop)
        {
            ManagedWindow* neighbor = tree.FindNeighbor(window, direction);

            if (!neighbor)
                break;

            tree.Swap(window, neighbor);
            Arrange();
        }
    }
}

Rect WindowManager::FloatingRectAtRuleEdges(
    Rect rect,
    const Monitor& monitor,
    WindowRule::Horizontal horizontal,
    WindowRule::Vertical vertical) const
{
    if (horizontal == WindowRule::Horizontal::Default &&
        vertical == WindowRule::Vertical::Default)
        return rect;

    const Rect& workArea = monitor.WorkArea();
    int margin = m_config.GetInt("general.outer_gap", 8);
    int borderWidth = m_config.GetInt("general.border_size", 2);

    // Only the axis a rule names is moved; the other keeps wherever
    // the window would otherwise have been centred.
    if (horizontal == WindowRule::Horizontal::Left)
        rect.x = workArea.x + margin;
    else if (horizontal == WindowRule::Horizontal::Right)
        rect.x = workArea.Right() - rect.width - borderWidth * 2 - margin;

    if (vertical == WindowRule::Vertical::Top)
        rect.y = workArea.y + margin;
    else if (vertical == WindowRule::Vertical::Bottom)
        rect.y = workArea.Bottom() - rect.height - borderWidth * 2 - margin;

    return rect.ClampedTo(workArea, borderWidth);
}

bool WindowManager::TryRestoreSessionPosition(
    ManagedWindow* window,
    const SessionWindowState* session,
    Monitor& referenceMonitor)
{
    if (!window || !session || !session->hasNeighbor)
        return false;

    ManagedWindow* neighbor = m_repository.Get(session->neighborId);

    // The neighbor has to already be tiled on the exact workspace
    // `window` is about to land on - a neighbor that hasn't reappeared
    // yet this session (its own process hasn't relaunched, or it
    // landed somewhere else entirely) simply means there's nothing to
    // splice next to right now; the caller falls back to ordinary
    // TryTile(), exactly as if this window had no session position
    // data at all - see SessionStore's header comment for why this is
    // inherently best-effort rather than a guarantee.
    if (!neighbor || !neighbor->IsTiled() || neighbor->Workspace() != window->Workspace())
        return false;

    if (!m_workspaces.Get(window->Workspace()).Tree().InsertNextTo(window, neighbor, session->neighborDirection))
        return false;

    window->SetState(WindowState::Tiled);
    window->ResetTilingMisbehavior();

    if (!IsWorkspaceVisible(window->Workspace()))
        RefreshWorkspaceGeometry(window->Workspace(), referenceMonitor);

    return true;
}

bool WindowManager::TryTile(ManagedWindow* window, int workspaceId, Monitor& referenceMonitor)
{
    if (!window || workspaceId < 1 || workspaceId > m_workspaces.Count())
        return false;

    int innerGap  = m_config.GetInt("general.inner_gap", 6);
    int outerGap  = m_config.GetInt("general.outer_gap", 8);

    // MIN_USABLE_TILE_WIDTH/HEIGHT: the floor no *other*, already-
    // tiled window is ever allowed to shrink past on `window`'s
    // account. `window`'s own (possibly larger) declared minimum is
    // handled by BSPTree::Insert() itself, via ManagedWindow::
    // MinWidth()/MinHeight() - see BSPTree.h's EffectiveMinSize() for
    // why the two are deliberately kept separate.
    int floorWidth  = m_config.GetInt("general.min_tile_width", 100);
    int floorHeight = m_config.GetInt("general.min_tile_height", 60);

    // Matches LayoutEngine::Apply's own Shrunk(outerGap) exactly, so
    // this and the real layout can never disagree about what a
    // freshly-split leaf's rect would be.
    Rect tilingArea = TilingArea(referenceMonitor).Shrunk(outerGap);

    // BSPTree::Insert()'s placement-aware overload is the single
    // choke point for "Try Current Layout -> Try Alternative Layouts
    // -> Shrink Existing Tiles" - it only mutates the tree (and only
    // ever down to the floor, never further) if it actually finds a
    // legal placement, and returns false untouched otherwise.
    if (!m_workspaces.Get(workspaceId).Tree().Insert(window, tilingArea, innerGap, floorWidth, floorHeight))
        return false;

    AssignWindowWorkspace(window, workspaceId);
    window->SetState(WindowState::Tiled);

    // A freshly-tiled window starts this tile's "is it fighting its
    // geometry" count at zero, regardless of whatever it racked up in
    // a previous tile.
    window->ResetTilingMisbehavior();

    // ArrangeMonitor() (called by every caller of TryTile() right
    // after, via Arrange()) only ever lays out a workspace that
    // actually IS some monitor's ActiveWorkspace() right now - for any
    // other, keep its cached node geometry fresh ourselves so the next
    // insertion's AnchorLeaf()/DirectionForRect() has something real
    // to work from instead of a stale {0,0,0,0}.
    if (!IsWorkspaceVisible(workspaceId))
        RefreshWorkspaceGeometry(workspaceId, referenceMonitor);

    return true;
}

int WindowManager::FindWorkspaceWithRoom(ManagedWindow* window, int excludeId, Monitor& referenceMonitor)
{
    int innerGap  = m_config.GetInt("general.inner_gap", 6);
    int outerGap  = m_config.GetInt("general.outer_gap", 8);
    int floorWidth  = m_config.GetInt("general.min_tile_width", 100);
    int floorHeight = m_config.GetInt("general.min_tile_height", 60);

    Rect tilingArea = TilingArea(referenceMonitor).Shrunk(outerGap);

    for (int id = 1; id <= m_workspaces.Count(); ++id)
    {
        if (id == excludeId)
            continue;

        if (m_workspaces.Get(id).Tree().HasSpaceForAnotherWindow(window, tilingArea, innerGap, floorWidth, floorHeight))
            return id;
    }

    return 0;
}

int WindowManager::FindWorkspaceWithFewestWindows(int excludeId)
{
    int best = 0;
    std::size_t bestCount = 0;

    // Ascending id order both gives the natural "first available one"
    // tie-break the spec asks for and makes the scan deterministic.
    for (int id = 1; id <= m_workspaces.Count(); ++id)
    {
        if (id == excludeId)
            continue;

        std::size_t count = m_repository.Workspace(id).size();

        if (best == 0 || count < bestCount)
        {
            best = id;
            bestCount = count;
        }
    }

    return best;
}

void WindowManager::ApplyTilingMisbehaviorFallback(ManagedWindow* window)
{
    if (!window)
        return;

    int oldWorkspace = window->Workspace();

    // Stop assigning fixed tiled geometry entirely - remove it from
    // the tree here and never put it back into any tile, on any
    // workspace, as part of this call. Simply moving it into a
    // *different* tile would leave it exactly as likely to fight that
    // one too; the whole point of this fallback is landing it
    // somewhere floating instead.
    if (window->OccupiesTreeSlot())
    {
        Monitor* shownOn = MonitorShowing(oldWorkspace);
        Monitor& referenceMonitor = shownOn ? *shownOn : FocusedMonitor();

        int innerGap = m_config.GetInt("general.inner_gap", 6);
        int outerGap = m_config.GetInt("general.outer_gap", 8);
        Rect tilingArea = TilingArea(referenceMonitor).Shrunk(outerGap);

        m_workspaces.Get(oldWorkspace).Tree().Remove(window, tilingArea, innerGap);
    }

    window->ResetTilingMisbehavior();

    std::string fallback = Utils::Lower(m_config.GetString("general.tiling_misbehavior_fallback", "floating"));

    int targetWorkspace = oldWorkspace;

    if (fallback == "new_workspace")
    {
        int candidate = FindWorkspaceWithFewestWindows(oldWorkspace);

        if (candidate != 0)
            targetWorkspace = candidate;
    }

    AssignWindowWorkspace(window, targetWorkspace);
    window->SetState(WindowState::Floating);

    Monitor* shownOn = MonitorShowing(targetWorkspace);
    Monitor& referenceMonitor = shownOn ? *shownOn : (MonitorShowing(oldWorkspace) ? *MonitorShowing(oldWorkspace) : FocusedMonitor());

    XWindowAttributes attrs{};
    m_connection.GetWindowAttributes(window->Id(), attrs);

    Rect geometry = CenteredFloatingRectForWindow(window->Id(), attrs, referenceMonitor);
    window->SetGeometry(geometry);
    window->SetFloatingGeometry(geometry);

    Logger::Warning(
        "Window " + std::to_string(static_cast<unsigned long>(window->Id())) +
        (window->ClassName().empty() ? "" : " (" + window->ClassName() + ")") +
        " repeatedly sent geometry requests conflicting with its tiled slot - "
        "switching it to floating" +
        (targetWorkspace != oldWorkspace
            ? " on workspace " + std::to_string(targetWorkspace)
            : "") +
        " instead of continuing to force it back into a tile.");

    // No manual unmap here - Arrange() (below) unmaps anything left on
    // a workspace nothing is currently showing on its own; see the
    // matching comment in MoveFocusedToWorkspace().
    Arrange();
}

void WindowManager::RefreshBorderColor(ManagedWindow* window)
{
    if (!window)
        return;

    // Smart borders can restore a visible border without changing focus.
    // Set the pixel while the border is hidden so that resize paints it.
    unsigned long activeColor   = ParseColor("general.border_color_active",   "0x89b4fa");
    unsigned long inactiveColor = ParseColor("general.border_color_inactive", "0x45475a");

    m_connection.SetBorderColor(window->Id(), window->Focused() ? activeColor : inactiveColor);
}

Rect WindowManager::CenteredFloatingRect(Monitor& monitor, float widthFraction, float heightFraction)
{
    const Rect& geometry = monitor.WorkArea();
    int borderWidth = m_config.GetInt("general.border_size", 2);

    Rect rect;
    rect.width  = static_cast<int>(static_cast<float>(geometry.width)  * widthFraction);
    rect.height = static_cast<int>(static_cast<float>(geometry.height) * heightFraction);
    rect.x = geometry.x + (geometry.width  - rect.width)  / 2;
    rect.y = geometry.y + (geometry.height - rect.height) / 2;

    return rect.ClampedTo(geometry, borderWidth);
}

Rect WindowManager::CenteredFloatingRectForWindow(
    WindowID id,
    const XWindowAttributes& attrs,
    Monitor& monitor,
    ManagedWindow* parent)
{
    int width = 0;
    int height = 0;

    // Prefer what the client itself actually asked for - WM_NORMAL_HINTS
    // where it set one, otherwise whatever size it already had when it
    // asked to be mapped (every toolkit creates its top-level window at
    // its real intended size before mapping it; attrs is read at that
    // exact moment by Manage()). A fixed-size dialog, an image viewer
    // sized to the picture it's showing, a settings window with a
    // sensible default size - all of them should open at *that* size,
    // centered, instead of being squashed or stretched into a flat 50%
    // of the screen regardless of what they actually contain.
    if (!m_connection.GetPreferredSize(id, width, height))
    {
        width = attrs.width;
        height = attrs.height;
    }

    const Rect& geometry = monitor.WorkArea();
    int borderWidth = m_config.GetInt("general.border_size", 2);

    // A handful of windows genuinely don't have any usable size to go
    // on (0, or something too small to be more than a sliver) - rather
    // than ever placing an unusable window, fall back to the old
    // half-the-screen default exactly like before this existed. A
    // transient parent still gets to say *where* (centered over it
    // rather than the whole monitor) even when it can't say *how big*.
    if (width < 50 || height < 30)
    {
        if (!parent)
            return CenteredFloatingRect(monitor, 0.5f, 0.5f);

        Rect rect;
        rect.width  = static_cast<int>(static_cast<float>(geometry.width)  * 0.5f);
        rect.height = static_cast<int>(static_cast<float>(geometry.height) * 0.5f);
        rect.x = parent->Geometry().CenterX() - rect.width  / 2;
        rect.y = parent->Geometry().CenterY() - rect.height / 2;

        return rect.ClampedTo(geometry, borderWidth);
    }

    // Never let a window's own idea of its size push it off-screen -
    // still centered, just clamped to comfortably fit (a soft 95% cap
    // first, so it visibly has room to breathe rather than butting
    // right up against the edge), then hard-clamped against the real
    // monitor bounds - accounting for the border ClampedTo() adds
    // outward from width/height - as the actual Geometry Rules
    // guarantee that must hold no matter what a misbehaving client's
    // own hints claimed.
    int maxWidth  = static_cast<int>(static_cast<float>(geometry.width)  * 0.95f);
    int maxHeight = static_cast<int>(static_cast<float>(geometry.height) * 0.95f);

    if (width  > maxWidth)  width  = maxWidth;
    if (height > maxHeight) height = maxHeight;

    Rect rect;
    rect.width  = width;
    rect.height = height;

    if (parent)
    {
        // Center on the parent's own current rect rather than the
        // monitor - see the header comment on this overload: a GIMP
        // color picker or a file-save dialog should appear right over
        // the window that spawned it, not wherever happens to be the
        // middle of the screen. Still clamped to the monitor below, so
        // a parent sitting near an edge can never push the child
        // partly off-screen.
        rect.x = parent->Geometry().CenterX() - width  / 2;
        rect.y = parent->Geometry().CenterY() - height / 2;
    }
    else
    {
        rect.x = geometry.x + (geometry.width  - width)  / 2;
        rect.y = geometry.y + (geometry.height - height) / 2;
    }

    return rect.ClampedTo(geometry, borderWidth);
}

Rect WindowManager::ResizedFloatingRect(
    ManagedWindow* window,
    const Point& cursor,
    Monitor& monitor) const
{
    int dx = cursor.x - m_resizeStartCursor.x;
    int dy = cursor.y - m_resizeStartCursor.y;

    // Same floor TryTile() enforces for a tiled window - a window's
    // own declared minimum (WM_NORMAL_HINTS) where it's stricter than
    // the configured general default, otherwise the configured default
    // itself.
    int floorWidth  = m_config.GetInt("general.min_tile_width", 100);
    int floorHeight = m_config.GetInt("general.min_tile_height", 60);

    int minWidth  = std::max(floorWidth,  window ? window->MinWidth()  : 0);
    int minHeight = std::max(floorHeight, window ? window->MinHeight() : 0);

    int borderWidth = window ? window->BorderWidth() : 0;
    int footprint = borderWidth * 2;

    const Rect& bounds = monitor.WorkArea();

    Rect rect = m_resizeStartRect;

    // Each axis is handled independently: find where the moving edge
    // wants to land, clamp it to the monitor first, then pull it back
    // toward the anchored edge if that would leave less than the
    // minimum size - the anchored edge itself is never touched either
    // way, which is what keeps it visually pinned in place.
    if (m_resizeFromLeft)
    {
        int rightEdge = m_resizeStartRect.Right();
        int leftEdge  = m_resizeStartRect.x + dx;

        if (leftEdge < bounds.x)
            leftEdge = bounds.x;

        if (rightEdge - leftEdge < minWidth)
            leftEdge = rightEdge - minWidth;

        rect.x     = leftEdge;
        rect.width = rightEdge - leftEdge;
    }
    else
    {
        int leftEdge  = m_resizeStartRect.x;
        int rightEdge = m_resizeStartRect.Right() + dx;

        int maxRightEdge = bounds.Right() - footprint;

        if (rightEdge > maxRightEdge)
            rightEdge = maxRightEdge;

        if (rightEdge - leftEdge < minWidth)
            rightEdge = leftEdge + minWidth;

        rect.width = rightEdge - leftEdge;
    }

    if (m_resizeFromTop)
    {
        int bottomEdge = m_resizeStartRect.Bottom();
        int topEdge    = m_resizeStartRect.y + dy;

        if (topEdge < bounds.y)
            topEdge = bounds.y;

        if (bottomEdge - topEdge < minHeight)
            topEdge = bottomEdge - minHeight;

        rect.y      = topEdge;
        rect.height = bottomEdge - topEdge;
    }
    else
    {
        int topEdge    = m_resizeStartRect.y;
        int bottomEdge = m_resizeStartRect.Bottom() + dy;

        int maxBottomEdge = bounds.Bottom() - footprint;

        if (bottomEdge > maxBottomEdge)
            bottomEdge = maxBottomEdge;

        if (bottomEdge - topEdge < minHeight)
            bottomEdge = topEdge + minHeight;

        rect.height = bottomEdge - topEdge;
    }

    if (rect.width  < 1) rect.width  = 1;
    if (rect.height < 1) rect.height = 1;

    return rect;
}

Rect WindowManager::RelocateRectToMonitor(
    const Rect& rect,
    const Rect& fromArea,
    const Rect& toArea) const
{
    int borderWidth = m_config.GetInt("general.border_size", 2);

    if (fromArea.width <= 0 || fromArea.height <= 0)
    {
        // No sane "from" to compute a relative position against -
        // just center it on the destination instead of dividing by
        // zero.
        Rect centered;
        centered.width  = std::min(rect.width,  toArea.width);
        centered.height = std::min(rect.height, toArea.height);
        centered.x = toArea.x + (toArea.width  - centered.width)  / 2;
        centered.y = toArea.y + (toArea.height - centered.height) / 2;

        return centered.ClampedTo(toArea, borderWidth);
    }

    // Keep the same position/size *relative* to each monitor's own
    // work area - a window sitting in the top-right quarter of a
    // 1920x1080 monitor ends up in the top-right quarter of whatever
    // it's relocated to as well, rather than always snapping back to
    // dead center. Size is carried across proportionally too, so a
    // window sized for a 4K monitor doesn't swallow an entire 1080p
    // one whole.
    float relX = static_cast<float>(rect.x - fromArea.x) / static_cast<float>(fromArea.width);
    float relY = static_cast<float>(rect.y - fromArea.y) / static_cast<float>(fromArea.height);
    float relW = static_cast<float>(rect.width)  / static_cast<float>(fromArea.width);
    float relH = static_cast<float>(rect.height) / static_cast<float>(fromArea.height);

    Rect relocated;
    relocated.width  = std::clamp(static_cast<int>(relW * static_cast<float>(toArea.width)),  1, toArea.width);
    relocated.height = std::clamp(static_cast<int>(relH * static_cast<float>(toArea.height)), 1, toArea.height);
    relocated.x = toArea.x + static_cast<int>(relX * static_cast<float>(toArea.width));
    relocated.y = toArea.y + static_cast<int>(relY * static_cast<float>(toArea.height));

    return relocated.ClampedTo(toArea, borderWidth);
}

void WindowManager::RelocateOrphanedFloatingWindows()
{
    for (ManagedWindow* window : m_repository.All())
    {
        bool floatingLike =
            window->IsFloating() ||
            (window->IsFullscreen() && window->PreviousState() == WindowState::Floating);

        if (!floatingLike)
            continue; // a tiled (or fullscreen-while-tiled) window's tree ratios adapt to whatever monitor lays it out - nothing to fix

        Point center(window->FloatingGeometry().CenterX(), window->FloatingGeometry().CenterY());

        if (m_monitors.Containing(center))
            continue; // still lands on some connected monitor - leave it exactly where it was

        Monitor* home = MonitorShowing(window->Workspace());
        Monitor& target = home ? *home : m_monitors.Primary();

        // Same flat default every other "couldn't figure out anything
        // better" floating placement in this file falls back to.
        Rect geometry = CenteredFloatingRect(target, 0.5f, 0.5f);

        // A genuinely client-sized rect (not just the 50/50 fallback
        // above) is worth preserving if it still fits the destination
        // monitor - only fall back to the flat default when it
        // wouldn't.
        const Rect& workArea = target.WorkArea();

        if (window->FloatingGeometry().width <= workArea.width && window->FloatingGeometry().height <= workArea.height)
        {
            Rect resized = window->FloatingGeometry();
            resized.x = workArea.x + (workArea.width  - resized.width)  / 2;
            resized.y = workArea.y + (workArea.height - resized.height) / 2;
            geometry = resized.ClampedTo(workArea, m_config.GetInt("general.border_size", 2));
        }

        window->SetGeometry(geometry);
        window->SetFloatingGeometry(geometry);

        Logger::Info(
            "Window " + std::to_string(static_cast<unsigned long>(window->Id())) +
            (window->ClassName().empty() ? "" : " (" + window->ClassName() + ")") +
            " was floating on a monitor that just disconnected - relocated onto monitor " +
            std::to_string(target.Id()) + " instead.");
    }
}

void WindowManager::HandleMonitorTopologyChanged()
{
    for (auto* window : m_repository.All())
        CancelInteraction(window);
    RebuildBars();
    m_stack.clear();
    RefreshMonitorWorkAreas();
    RelocateOrphanedFloatingWindows();

    // A monitor connecting, disconnecting, or changing resolution
    // always changes what the composite root-window wallpaper needs
    // to look like (a new region to cover, one less region, or an
    // existing region resized) - see WallpaperManager::ApplyToRoot()'s
    // own comment. Before Reposition()/Arrange() below, for the same
    // "no visible flash of stale content" reasoning as
    // SwitchWorkspaceOnMonitor().
    m_wallpaperManager.ApplyToRoot(m_connection, m_monitors, /*forceRerender=*/false, /*refreshRoot=*/true);

    if (m_lockScreen.IsLocked())
        m_lockScreen.Reposition(m_monitors, m_wallpaperManager);

    if (m_notepad.HasSavedGeometry() || m_notepad.IsOpen())
    {
        std::vector<std::pair<std::string, Rect>> areas;
        for (const auto& mon : m_monitors.All())
            areas.emplace_back(mon->Name(), mon->WorkArea());
        Monitor& fallback = m_monitors.Primary();
        m_notepad.EnsureVisible(areas, fallback.Name(), fallback.WorkArea());
    }

    if (m_emojiPicker.HasSavedPosition() || m_emojiPicker.IsOpen())
    {
        std::vector<std::pair<std::string, Rect>> areas;
        for (const auto& mon : m_monitors.All())
            areas.emplace_back(mon->Name(), mon->WorkArea());
        Monitor& fallback = FocusedMonitor();
        m_emojiPicker.EnsureVisible(areas, fallback.Name(), fallback.WorkArea());
    }

    Arrange();

    // Same reasoning as the call at the end of Initialize(): a monitor
    // that just appeared (or one whose geometry just moved) generates
    // no MotionNotify/EnterNotify of its own, so if the pointer already
    // happens to be sitting over it - plugging in a second monitor to
    // the side the pointer was already resting near is the common
    // case - it needs to be checked directly rather than waiting for
    // the pointer to move before it's recognized as focused. Also
    // reconciles *window* focus - Arrange() above can map/unmap/
    // reposition windows across monitors (RelocateOrphanedFloatingWindows()
    // in particular, for whatever a disconnected monitor was showing),
    // any of which can leave a stale window focused relative to
    // wherever the pointer actually ends up. See SyncFocusToPointer().
    SyncFocusToPointer();
}

void WindowManager::RebuildBars()
{
    // Every monitor MonitorManager still reports gets counted as "kept
    // or new" below - one raw-pointer scan, then a lookup per existing
    // entry, both O(number of monitors), never more than a handful.
    std::vector<Monitor*> current;

    for (const auto& monitor : m_monitors.All())
        current.push_back(monitor.get());

    // Create (or just reconfigure the geometry of) one for every
    // monitor that's here now.
    for (Monitor* monitor : current)
    {
        auto it = m_bars.find(monitor);

        if (it == m_bars.end())
        {
            auto bar = std::make_unique<Bar>(m_connection);
            bar->Configure(m_panelConfig ? *m_panelConfig : m_config, monitor->Geometry());
            bar->Show();

            it = m_bars.emplace(monitor, std::move(bar)).first;
        }
        else
        {
            it->second->Configure(m_panelConfig ? *m_panelConfig : m_config, monitor->Geometry());
        }
    }

    // Keep the same XEmbed container alive even when the primary output disappears.
    for (auto& [monitor, bar] : m_bars) bar->AttachSystemTray(nullptr);
    if (Bar* primaryBar = BarFor(m_monitors.Primary()))
    {
        m_tray.AttachTo(primaryBar->WindowId());
        primaryBar->AttachSystemTray(&m_tray);
    }

    // Tear down any bar whose monitor is gone.
    for (auto it = m_bars.begin(); it != m_bars.end(); )
    {
        if (std::find(current.begin(), current.end(), it->first) == current.end())
        {
            it->second->Hide();
            it = m_bars.erase(it);
        }
        else
        {
            ++it;
        }
    }
}

Bar* WindowManager::BarFor(Monitor& monitor) const
{
    auto it = m_bars.find(&monitor);

    return it != m_bars.end() ? it->second.get() : nullptr;
}

Bar* WindowManager::BarWindowMatching(::Window id) const
{
    for (const auto& [monitor, bar] : m_bars)
        if (bar->WindowId() == id)
            return bar.get();

    return nullptr;
}

bool WindowManager::HandlePanelEvent(const XEvent& event)
{
    if (m_keyboardGroupRestore && event.type == PropertyNotify &&
        event.xproperty.window == m_connection.Root() && event.xproperty.atom == m_keyboardRulesAtom)
    {
        auto restore = std::move(*m_keyboardGroupRestore);
        m_keyboardGroupRestore.reset();
        auto* display = m_connection.GetDisplay();
        if (std::chrono::steady_clock::now() < restore.expires &&
            ReadKeyboardRules(display).layouts == restore.layouts)
            XkbLockGroup(display, XkbUseCoreKbd, restore.group);
    }
    if (m_panelKeyboard.Handle(event))
    {
        UpdatePanelStatus();
        return true;
    }
    if (event.type == MotionNotify || event.type == LeaveNotify)
        if (auto* bar = BarWindowMatching(event.xany.window))
        {
            bar->Hover(event.type == MotionNotify && !m_lockScreen.IsLocked() ?
                       Point{event.xmotion.x, event.xmotion.y} : Point{-1, -1});
            return true;
        }
    return false;
}

void WindowManager::ConfigurePanel(const Config& config)
{
    m_panelConfig = config;
    m_panelMetrics.Configure(config.GetBool("bar.show_cpu", true), config.GetBool("bar.show_cpu_temperature", true));
    m_panelKeyboard.Configure(m_connection.GetDisplay(), config.GetBool("bar.show_keyboard_layout", true));
    for (auto& [monitor, bar] : m_bars) bar->Configure(config, monitor->Geometry());
    UpdateAllBars();
}

void WindowManager::UpdatePanelStatus()
{
    const auto sample = m_panelMetrics.Values();
    const auto key = m_panelKeyboard.Label();
    for (auto& [monitor, bar] : m_bars)
    {
        bar->SetPanelState(sample, key);
        bar->Redraw();
    }
}

void WindowManager::UpdateAllBars()
{
    std::uint64_t occupied = 0, urgent = 0;
    for (auto* window : m_repository.All())
    {
        int index = window->Workspace() - 1;
        if (index < 0 || index >= 64 || window->IsScratchpad()) continue;
        const auto bit = std::uint64_t(1) << index;
        occupied |= bit;
        if (window->Urgent() && !window->Focused()) urgent |= bit;
    }
    for (auto& [monitor, bar] : m_bars)
    {
        auto* workspace = monitor->ActiveWorkspace();
        bar->SetWorkspaces(m_workspaces.Count(), workspace ? workspace->Id() : 0);
        bar->SetWorkspaceState(occupied, urgent);
        bar->SetScratchpadActive(m_scratchpad.HasWindow() && m_scratchpad.IsVisible());
        bar->SetNotepadActive(m_notepad.HasContent());
    }
    UpdatePanelStatus();
}

WindowRuleEffect WindowManager::ResolveWindowRules(
    const WindowIdentity& window) const
{
    return Kohiko::ResolveWindowRules(m_windowRules, window);
}

WindowIdentity WindowManager::RuleIdentityOf(
    const ManagedWindow& window)
{
    WindowIdentity identity;
    identity.className = window.ClassName();
    identity.instanceName = window.InstanceName();
    identity.title = window.Title();
    identity.role = window.Role();
    identity.windowType = window.WindowType();
    return identity;
}

void WindowManager::RefreshWindowIdentity(
    ManagedWindow& window)
{
    std::string className;
    std::string instanceName;
    m_connection.GetWindowClass(window.Id(), className, instanceName);

    window.SetClassName(className);
    window.SetInstanceName(instanceName);
    window.SetRole(m_connection.GetWindowRole(window.Id(), m_atoms));
    window.SetWindowType(m_connection.ReadManagedWindowTypeName(window.Id(), m_atoms));
}

void WindowManager::LogWindowRuleMatches(
    const ManagedWindow& window) const
{
    if (m_windowRules.empty())
        return;

    WindowIdentity identity = RuleIdentityOf(window);
    std::string appKey = WindowRule::AppKeyFor(identity.className, identity.instanceName);

    std::string who =
        "window " + std::to_string(static_cast<unsigned long>(window.Id())) +
        " (class \"" + identity.className + "\", instance \"" + identity.instanceName +
        "\", role \"" + identity.role + "\", type \"" + identity.windowType + "\")";

    std::vector<WindowRule> matched = MatchingWindowRules(m_windowRules, identity);

    if (!matched.empty())
    {
        std::string list;

        for (const WindowRule& rule : matched)
            list += std::string(list.empty() ? "" : "; ") + rule.Serialize();

        Logger::Info(who + " matched " + std::to_string(matched.size()) +
            " window rule(s), least specific first: " + list);
    }

    // The same application's rules that did NOT match - almost always a
    // role or type that differs from what this window declared.
    std::string skipped;

    for (const WindowRule& rule : m_windowRules)
    {
        if (rule.appKey.empty() || Utils::Lower(rule.appKey) != Utils::Lower(appKey))
            continue;

        if (!rule.Matches(identity))
            skipped += std::string(skipped.empty() ? "" : "; ") + rule.Serialize();
    }

    if (!skipped.empty())
        Logger::Info(who + " did not match these rules for the same application: " + skipped);
}

void WindowManager::RaiseModalWindows()
{
    // The X connection places client maps and raises below the lock
    // cover before they can become visible.
    if (m_lockScreen.IsLocked())
        return;

    if (m_launcher.IsOpen())
        m_connection.Raise(m_launcher.WindowId());
    else if (m_notepad.IsOpen())
        m_connection.Raise(m_notepad.WindowId());
    if (m_emojiPicker.IsOpen())
        m_emojiPicker.Raise();
}

std::string WindowManager::DumpNotepadJson() const
{
    std::ostringstream out;
    out << "{\"open\":" << (m_notepad.IsOpen() ? "true" : "false")
        << ",\"x\":" << m_notepad.Geometry().x
        << ",\"y\":" << m_notepad.Geometry().y
        << ",\"width\":" << m_notepad.Geometry().width
        << ",\"height\":" << m_notepad.Geometry().height
        << ",\"monitor\":" << Json::String(m_notepad.MonitorName())
        << ",\"has_saved_geometry\":" << (m_notepad.HasSavedGeometry() ? "true" : "false")
        << ",\"text\":" << Json::String(m_notepad.Text())
        << ",\"caret\":" << m_notepad.Caret()
        << ",\"anchor\":" << m_notepad.SelectionAnchor()
        << ",\"window\":" << m_notepad.WindowId() << "}";
    return out.str();
}

std::string WindowManager::DumpEmojiJson() const
{
    std::ostringstream out;
    out << "{\"open\":" << (m_emojiPicker.IsOpen() ? "true" : "false")
        << ",\"x\":" << m_emojiPicker.Geometry().x
        << ",\"y\":" << m_emojiPicker.Geometry().y
        << ",\"width\":" << m_emojiPicker.Geometry().width
        << ",\"height\":" << m_emojiPicker.Geometry().height
        << ",\"category\":" << m_emojiPicker.Category()
        << ",\"query\":" << Json::String(m_emojiPicker.Query())
        << ",\"search_focused\":" << (m_emojiPicker.IsSearchFocused() ? "true" : "false")
        << ",\"keyboard_focused\":" << (m_emojiPicker.HasKeyboardFocus() ? "true" : "false")
        << ",\"selected\":" << m_emojiPicker.SelectedIndex()
        << ",\"scroll_y\":" << m_emojiPicker.ScrollY()
        << ",\"has_saved_position\":" << (m_emojiPicker.HasSavedPosition() ? "true" : "false")
        << ",\"monitor\":" << Json::String(m_emojiPicker.MonitorName())
        << ",\"visible_count\":" << m_emojiPicker.VisibleCount()
        << ",\"total_count\":" << m_emojiPicker.TotalCount()
        << ",\"rows\":" << m_emojiPicker.RowCount()
        << ",\"cols\":" << m_emojiPicker.LastGridCols()
        << ",\"recent_count\":" << m_emojiPicker.RecentCount()
        << ",\"last_action\":" << Json::String(m_emojiPicker.LastAction())
        << ",\"last_copied\":" << Json::String(m_emojiPicker.LastCopied())
        << ",\"active_notifications\":" << m_notifications.ActiveCount()
        << ",\"window\":" << m_emojiPicker.WindowId() << "}";
    return out.str();
}

unsigned long WindowManager::ParseColor(const std::string& key, const std::string& fallback) const
{
    return std::strtoul(m_config.GetString(key, fallback).c_str(), nullptr, 0);
}

std::string WindowManager::DumpClientsJson() const
{
    std::ostringstream out;
    out << "[";

    bool first = true;

    for (ManagedWindow* window : m_repository.All())
    {
        if (!first)
            out << ",";

        first = false;

        const Rect& r = window->Geometry();

        out << "{"
            << "\"id\":" << static_cast<unsigned long>(window->Id()) << ","
            << "\"title\":" << Json::String(window->Title()) << ","
            << "\"class\":" << Json::String(window->ClassName()) << ","
            << "\"instance\":" << Json::String(window->InstanceName()) << ","
            << "\"role\":" << Json::String(window->Role()) << ","
            << "\"type\":" << Json::String(window->WindowType()) << ","
            << "\"pid\":" << window->Pid() << ","
            << "\"workspace\":" << window->Workspace() << ","
            << "\"monitor\":" << window->Monitor() << ","
            << "\"x\":" << r.x << ",\"y\":" << r.y
            << ",\"width\":" << r.width << ",\"height\":" << r.height << ","
            << "\"floating\":" << Json::Boolean(window->IsFloating()) << ","
            << "\"fullscreen\":" << Json::Boolean(window->IsFullscreen()) << ","
            << "\"preferenceKey\":" << Json::String(WindowPreferences::Key(*window)) << ","
            << "\"maximized\":" << Json::Boolean(window->Maximized()) << ","
            << "\"maximizedVert\":" << Json::Boolean(window->Hints().vertical) << ","
            << "\"maximizedHorz\":" << Json::Boolean(window->Hints().horizontal) << ","
            << "\"minimized\":" << Json::Boolean(window->Hints().minimized) << ","
            << "\"scratchpad\":" << Json::Boolean(window->IsScratchpad()) << ","
            << "\"focused\":" << Json::Boolean(window->Focused())
            << "}";
    }

    out << "]";
    return out.str();
}

std::string WindowManager::DumpMonitorsJson() const
{
    std::ostringstream out;
    out << "[";

    bool first = true;

    for (const auto& monitor : m_monitors.All())
    {
        if (!first)
            out << ",";

        first = false;

        const Rect& r = monitor->Geometry();
        const Rect& w = monitor->WorkArea();
        Workspace* workspace = monitor->ActiveWorkspace();

        out << "{"
            << "\"id\":" << monitor->Id() << ","
            << "\"name\":" << Json::String(monitor->Name()) << ","
            << "\"x\":" << r.x << ",\"y\":" << r.y
            << ",\"width\":" << r.width << ",\"height\":" << r.height << ","
            << "\"workArea\":{"
                << "\"x\":" << w.x << ",\"y\":" << w.y
                << ",\"width\":" << w.width << ",\"height\":" << w.height
            << "},"
            << "\"workspace\":" << (workspace ? workspace->Id() : 0) << ","
            << "\"primary\":" << Json::Boolean(monitor.get() == &m_monitors.Primary()) << ","
            << "\"focused\":" << Json::Boolean(monitor.get() == m_monitors.Focused())
            << "}";
    }

    out << "]";
    return out.str();
}

std::string WindowManager::DumpActiveWindowJson() const
{
    ManagedWindow* window = m_repository.Focused();

    if (!window)
        return "null";

    const Rect& r = window->Geometry();

    std::ostringstream out;
    out << "{"
        << "\"id\":" << static_cast<unsigned long>(window->Id()) << ","
        << "\"title\":" << Json::String(window->Title()) << ","
        << "\"class\":" << Json::String(window->ClassName()) << ","
        << "\"instance\":" << Json::String(window->InstanceName()) << ","
        << "\"role\":" << Json::String(window->Role()) << ","
        << "\"type\":" << Json::String(window->WindowType()) << ","
        << "\"workspace\":" << window->Workspace() << ","
        << "\"x\":" << r.x << ",\"y\":" << r.y
        << ",\"width\":" << r.width << ",\"height\":" << r.height
        << "}";

    return out.str();
}

::Window WindowManager::LauncherWindowId() const
{
    return m_launcher.WindowId();
}

}
