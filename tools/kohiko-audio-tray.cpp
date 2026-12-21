#include "NotificationClient.h"
#include "AppInstanceLock.h"
#include "DeviceNotificationDiff.h"
#include "NotificationCenter.h"
#include "NotificationPreferences.h"
#include "ConfigPath.h"
#include "PipeWireClient.h"
#include "TrayIconClient.h"
#include "TrayInteraction.h"
#include "UiDrawing.h"
#include "UiPopupMenu.h"

#include <X11/Xlib.h>

#include <map>
#include <optional>

using namespace Kohiko;

namespace
{

const AudioNode* FindDefaultOutput(const PipeWireClient& pw)
{
    for (auto& node : pw.Nodes())
        if (!node.isSource && node.isDefault)
            return &node;

    return nullptr;
}

std::string IconForOutput(const AudioNode* node)
{
    if (!node || node->muted || node->volume <= 0.001f)
        return "volume-x";
    if (node->volume < 0.33f)
        return "volume-1";
    if (node->volume < 0.66f)
        return "volume-1";
    return "volume-2";
}

// id -> what the toast should call it - node.description when
// PipeWire actually reports one (the common case), falling back to
// node.name otherwise, same "description if we have one" convention
// the right-click menu's own device list above already follows.
// Filters out sinks' own monitor companions (see
// DeviceNotificationDiff.h's own IsMonitorSource() comment) before
// anything is ever diffed - the diffing logic itself neither knows
// nor needs to know that distinction exists.
std::map<std::uint32_t, std::string> NodeLabels(const PipeWireClient& pw)
{
    std::map<std::uint32_t, std::string> labels;

    for (auto& node : pw.Nodes())
    {
        if (IsMonitorSource(node.isSource, node.name))
            continue;

        labels[node.id] = node.description.empty() ? node.name : node.description;
    }

    return labels;
}

}

int main()
{
    TrayIconClient tray;
    if (!tray.Create(22, PanelTrayRole::Audio))
        return 1;

    PipeWireClient pipewire;
    pipewire.Connect();



    // Audio keeps a native toast for PipeWire device transitions, even
    // in sessions without a desktop notification provider.
    Config config;
    config.Load(ConfigPath());
    NotificationCenter notifications;
    notifications.Initialize(
        tray.GetDisplay(), tray.GetScreen(),
        RootWindow(tray.GetDisplay(), tray.GetScreen()),
        NativeFont(config), UiTheme::From(config), "Audio", "audio-volume-high");

    // Recheck preferences only while a native toast is already active.
    // The timer is otherwise stopped, including when notifications are disabled.
    const auto configPath = ConfigPath();
    std::error_code configError;
    auto lastConfigWrite = std::filesystem::last_write_time(configPath, configError);
    auto preferences = NotificationPreferences::From(config);
    auto reloadPreferences = [&] {
        const auto changed = std::filesystem::last_write_time(configPath, configError);
        if (changed == lastConfigWrite) return;
        lastConfigWrite = changed;
        Config current;
        current.Load(configPath);
        preferences = NotificationPreferences::From(current);
        notifications.Initialize(tray.GetDisplay(), tray.GetScreen(),
            RootWindow(tray.GetDisplay(), tray.GetScreen()), NativeFont(current),
            UiTheme::From(current), "Audio", "audio-volume-high");
    };
    std::optional<TrayIconClient::TimerId> notificationTickerId;

    auto ensureNotificationTicker = [&]
    {
        if (notificationTickerId.has_value())
            return;

        notificationTickerId = tray.SetInterval(100, [&]
        {
            reloadPreferences();
            if (preferences.Allows("name:audio")) notifications.Tick();
            else notifications.ClearOrdinary();

            if (!notifications.HasActive())
            {
                tray.CancelInterval(*notificationTickerId);
                notificationTickerId.reset();
            }
        });
    };

    // Routes Expose events for the notification popups' own windows -
    // which share this same Display connection, see NotificationPopup's
    // own comment on why - to the right place; see
    // TrayIconClient::SetEventHandler()'s own comment for why this
    // hook exists at all.
    tray.SetEventHandler([&](XEvent& event)
    {
        if (event.type == Expose)
            notifications.HandleExpose(event.xexpose.window);
    });

    // This tray widget has no MonitorManager/XRandr awareness of its
    // own (see docs/ARCHITECTURE.md's "remaining limitations" note) -
    // positions against the whole root window instead of a specific
    // monitor, which is exactly right on any single-monitor session
    // and on the common multi-monitor case where XRandr monitors form
    // one seamless virtual screen, but will land at the bottom-right
    // of the *combined* virtual desktop rather than a specific
    // physical monitor on a more unusual multi-screen layout.
    auto rootGeometry = [&]
    {
        return Rect{0, 0,
            DisplayWidth(tray.GetDisplay(), tray.GetScreen()),
            DisplayHeight(tray.GetDisplay(), tray.GetScreen())};
    };

    // Seeded from whatever's already plugged in immediately after
    // Connect() *and* re-seeded, without posting anything, on the
    // change handler's own first invocation below - covering both
    // "Connect() itself already populated Nodes() synchronously" and
    // "the initial registry sync only arrives asynchronously, via
    // that first callback" without needing to know which one this
    // particular PipeWire/WirePlumber setup actually does. Either way,
    // only a genuine *later* connect/disconnect ever posts a toast -
    // startup itself never does.
    std::map<std::uint32_t, std::string> knownNodes = NodeLabels(pipewire);
    bool knownNodesSeeded = false;

    pipewire.SetChangeHandler([&]
    {
        tray.RequestRedraw();

        // SetChangeHandler() fires for volume changes and default-
        // device switches too, not just a device actually being
        // plugged in or unplugged (see PipeWireClient::SetChangeHandler()'s
        // own comment) - diffing Nodes() by id against the last known
        // snapshot (see DeviceNotificationDiff.h's own
        // ComputeDeviceChanges(), which this delegates to precisely so
        // that logic is unit-tested rather than ad hoc and untested
        // inline here - is what isolates "a device was actually
        // connected/disconnected" from every other kind of update, so
        // this only ever posts a toast for the specific event the spec
        // asks for.
        std::map<std::uint32_t, std::string> currentNodes = NodeLabels(pipewire);

        if (!knownNodesSeeded)
        {
            // See knownNodes' own comment above - this first callback
            // might just be reporting the async initial registry
            // sync, not a real event.
            knownNodes = std::move(currentNodes);
            knownNodesSeeded = true;
            return;
        }

        for (auto& change : ComputeDeviceChanges(knownNodes, currentNodes))
        {
            const char* verb = change.kind == DeviceChangeKind::Connected ? " connected" : " disconnected";
            reloadPreferences();
            if (preferences.Allows("name:audio"))
            {
                const auto lifetime = preferences.timeoutMs ? std::chrono::milliseconds(preferences.timeoutMs)
                    : NotificationLayout::kDefaultLifetime;
                const auto text = change.label + verb;
                if (!RelayAudioToast(tray.GetDisplay(), text))
                {
                    notifications.Post(text, rootGeometry(), lifetime);
                    ensureNotificationTicker();
                }
            }
        }

        knownNodes = std::move(currentNodes);
    });

    std::optional<TrayIconClient::TimerId> reconnect;
    std::function<void()> watchPipeWire;
    auto retryPipeWire = [&] {
        if (reconnect) return;
        reconnect = tray.SetInterval(2000, [&] {
            if (!pipewire.Connect()) return;
            tray.CancelInterval(*reconnect);
            reconnect.reset();
            watchPipeWire();
        });
    };
    watchPipeWire = [&] {
        const auto fd = pipewire.Fd();
        tray.WatchFd(fd, [&, fd] {
            pipewire.Iterate();
            if (!pipewire.Available())
            {
                tray.UnwatchFd(fd);
                retryPipeWire();
            }
        });
    };
    if (pipewire.Available()) watchPipeWire();
    else retryPipeWire();

    tray.SetDrawCallback([&](Display* display, Window window, GC gc, Visual* visual, Colormap, int size)
    {
        const auto icon = IconForOutput(FindDefaultOutput(pipewire));
        UiPaintFrame paint(display, window, visual, size, size);
        UiSymbol(display, window, gc, Rect{0, 0, size, size}.Shrunk(2), icon, tray.Theme().foreground);
    });

    tray.SetScrollHandler([&](int delta)
    {
        const AudioNode* node = FindDefaultOutput(pipewire);
        if (node)
            pipewire.AdjustVolume(node->id, delta * 0.05f);
    });

    // The one mouse contract of Kohiko's native tray utilities (see
    // TrayInteraction.h): left click = open/raise the Sound window,
    // right click = this quick menu. PipeWire's own operations here
    // are asynchronous protocol messages (pw_loop_iterate with no
    // timeout, driven by the fd above), so nothing in this menu blocks.
    TrayInteraction::Spec spec;
    spec.appId = "kohiko-audio";
    spec.executable = "kohiko-audio";
    spec.openLabel = "Open Sound Settings";
    spec.title = "Audio";
    spec.icon = "audio-volume-high";
    spec.buildMenu = [&pipewire](PopupMenu& menu)
    {
        const AudioNode* node = FindDefaultOutput(pipewire);
        if (!node)
        {
            menu.AddRow("No audio output", "audio-volume-muted",
                        pipewire.Available() ? "Connect an output device." : "PipeWire unavailable.", {});
            menu.AddSeparator();
            return;
        }
        const auto id = node->id;
        const bool muted = node->muted;
        menu.AddRow(node->description, muted ? "audio-volume-muted" : "audio-volume-high",
                    "Current output",
                    muted ? "Unmute" : "Mute", [&pipewire, id, muted] { pipewire.SetMute(id, !muted); }, {}, true);
        menu.AddSlider("Volume", node->volume / 1.5f,
                       [&pipewire, id](float ratio) { pipewire.SetVolume(id, ratio * 1.5f); }, 150);
        bool hasAlternatives = false;
        for (const auto& other : pipewire.Nodes())
        {
            if (other.isSource || other.playback || other.isDefault) continue;
            if (!hasAlternatives) menu.AddHeading("Switch output");
            hasAlternatives = true;
            const auto output = other.id;
            menu.AddRow(other.description, "audio-card", {}, "Select",
                        [&pipewire, output] { pipewire.SetDefaultNode(output); }, {}, true);
        }
        menu.AddSeparator();
    };

    TrayInteraction::Install(tray, spec);

    tray.Run();
    return 0;
}
