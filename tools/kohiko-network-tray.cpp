#include "AppInstanceLock.h"
#include "NetworkManagerClient.h"
#include "NotificationClient.h"
#include "TrayIconClient.h"
#include "TrayInteraction.h"
#include "UiIconCache.h"
#include "UiPopupMenu.h"

#include <X11/Xlib.h>
#include <algorithm>

using namespace Kohiko;

namespace
{

std::string CurrentIcon(const NetworkManagerClient& nm)
{
    if (!nm.Available())
        return "network-offline";

    if (!nm.NetworkingEnabled())
        return "network-offline";

    const NetworkDevice* ethernet = nullptr;
    const NetworkDevice* wifi = nullptr;

    for (auto& device : nm.Devices())
    {
        if (device.kind == NetworkDeviceKind::Ethernet && device.connected)
            ethernet = &device;
        else if (device.kind == NetworkDeviceKind::WiFi)
            wifi = &device;
    }

    if (ethernet)
        return "network-wired";

    if (wifi && wifi->connected)
    {
        std::uint8_t s = wifi->activeSignalStrength;
        if (s >= 80) return "network-wireless-signal-excellent";
        if (s >= 55) return "network-wireless-signal-good";
        if (s >= 30) return "network-wireless-signal-ok";
        return "network-wireless-signal-weak";
    }

    return "network-wireless-offline";
}

// Drawn instead whenever the installed icon theme doesn't actually
// have CurrentIcon()'s name - see TrayIconClient::DrawText()'s own
// comment for why this can never itself fail to render something, and
// kohiko-audio-tray.cpp's own IconFallback for why this mirrors
// CurrentIcon()'s branching independently rather than trying to
// derive one from the other. Block-height characters for the four
// signal-strength levels read as a simple level meter even at
// tray-icon size.
struct IconFallback { std::string glyph; unsigned long color; };

IconFallback FallbackFor(const TrayIconClient& tray, const NetworkManagerClient& nm)
{
    if (!nm.Available() || !nm.NetworkingEnabled())
        return { "\u00d7", tray.Theme().muted }; // ×

    const NetworkDevice* ethernet = nullptr;
    const NetworkDevice* wifi = nullptr;

    for (auto& device : nm.Devices())
    {
        if (device.kind == NetworkDeviceKind::Ethernet && device.connected)
            ethernet = &device;
        else if (device.kind == NetworkDeviceKind::WiFi)
            wifi = &device;
    }

    if (ethernet)
        return { "E", tray.Theme().foreground };

    if (wifi && wifi->connected)
    {
        std::uint8_t s = wifi->activeSignalStrength;
        if (s >= 80) return { "\u2587", tray.Theme().foreground }; // ▇
        if (s >= 55) return { "\u2585", tray.Theme().foreground }; // ▅
        if (s >= 30) return { "\u2583", tray.Theme().foreground }; // ▃
        return { "\u2581", tray.Theme().foreground }; // ▁
    }

    return { "W", tray.Theme().muted };
}

}

int main()
{
    TrayIconClient tray;
    if (!tray.Create(22))
        return 1;

    NetworkManagerClient networkManager;
    networkManager.Connect();

    UiIconCache iconCache(tray.GetDisplay(), tray.GetVisual(), tray.GetColormap(),
        RootWindow(tray.GetDisplay(), tray.GetScreen()));

    networkManager.SetChangeHandler([&] { tray.RequestRedraw(); });

    if (networkManager.Available())
        tray.WatchFd(networkManager.Fd(), [&] { networkManager.Dispatch(); });

    tray.SetInterval(2000, [&]
    {
        if (!networkManager.Available() && networkManager.Connect())
            tray.WatchFd(networkManager.Fd(), [&] { networkManager.Dispatch(); });
    });

    tray.SetDrawCallback([&](Display* display, Window window, GC gc, Visual*, Colormap, int size)
    {
        // TrayIconClient::Redraw() has already cleared `window` to the
        // tray host's real, live background (ParentRelative, chained
        // all the way to the Bar's own `bar.background`) before
        // calling this - see that function's own comment for why
        // painting a solid fill of our own here would be wrong.
        Pixmap pixmap = None, mask = None;
        if (iconCache.Get(CurrentIcon(networkManager), size - 4, pixmap, mask))
        {
            int offset = (size - (size - 4)) / 2;
            if (mask != None)
            {
                XSetClipMask(display, gc, mask);
                XSetClipOrigin(display, gc, offset, offset);
            }
            XCopyArea(display, pixmap, window, gc, 0, 0, size - 4, size - 4, offset, offset);
            if (mask != None)
                XSetClipMask(display, gc, None);
        }
        else
        {
            IconFallback fallback = FallbackFor(tray, networkManager);
            int textWidth = tray.GetFont().TextWidth(fallback.glyph);
            int baseline = (size + tray.GetFont().Ascent()) / 2;
            tray.DrawText((size - textWidth) / 2, baseline, fallback.glyph, fallback.color);
        }
    });

    // The one mouse contract of Kohiko's native tray utilities (see
    // TrayInteraction.h): left click = open/raise the Network window,
    // right click = this quick menu. (This tool used to have the two
    // swapped relative to the audio tray.) The menu's actions are
    // asynchronous - they return at once and a failure becomes a
    // desktop notification - so choosing one can never freeze the tray.
    tray.WatchFd(networkManager.OperationFd(), [&] { networkManager.DispatchOperations(); });

    NotificationClient notifications;
    notifications.Connect();

    auto report = [&notifications](const OperationResult& result)
    {
        if (!result.ok && notifications.Available())
            notifications.Notify("Kohiko Network", "network-wireless", "Network", result.message, 8000);
    };

    TrayInteraction::Spec spec;
    spec.appId = "kohiko-network";
    spec.executable = "kohiko-network";
    spec.openLabel = "Open Network Settings";
    spec.title = "Connections";
    spec.icon = "network-wireless";
    spec.buildMenu = [&networkManager, report](PopupMenu& menu)
    {
        if (!networkManager.Available())
        {
            menu.AddRow("Network unavailable", "network-wireless", "Could not connect to NetworkManager.", {});
            menu.AddSeparator();
            return;
        }

        const NetworkDevice* wifiDevice = nullptr;
        for (const auto& device : networkManager.Devices())
            if (device.kind == NetworkDeviceKind::WiFi) { wifiDevice = &device; break; }
        const bool enabled = networkManager.WirelessEnabled();
        menu.AddRow("Wi-Fi", "network-wireless", enabled ? "On" : "Off", {},
                    [&networkManager, enabled, report] { networkManager.SetWirelessEnabledAsync(!enabled, report); },
                    enabled);
        if (wifiDevice && enabled)
        {
            menu.AddHeading("Wi-Fi networks");
            const std::string path = wifiDevice->objectPath;
            if (wifiDevice->accessPoints.empty()) menu.AddItem("No networks found", {});
            for (const auto& ap : wifiDevice->accessPoints)
            {
                const std::string access = ap.objectPath;
                const std::string ssid = ap.ssid;
                const char* icon = ap.strength >= 65 ? "network-wireless-signal-good"
                    : ap.strength >= 40 ? "network-wireless-signal-ok" : "network-wireless-signal-weak";
                if (ap.isActiveConnection)
                    menu.AddRow(ssid, icon, "Connected", "Disconnect",
                                [&networkManager, path, report] { networkManager.DisconnectDeviceAsync(path, report); });
                else if (ap.secured)
                    menu.AddRow(ssid, "network-lock", "Secured network", "Open",
                                [] { AppInstanceLock::LaunchOrRaise("kohiko-network", "kohiko-network"); });
                else
                    menu.AddRow(ssid, icon, "Open network", "Connect",
                                [&networkManager, path, access, ssid, report]
                                { networkManager.ConnectToAccessPointAsync(path, access, ssid, "", report); });
            }
        }
        const bool ethernet = std::any_of(networkManager.Devices().begin(), networkManager.Devices().end(),
            [](const NetworkDevice& device) { return device.kind == NetworkDeviceKind::Ethernet && device.connected; });
        const bool vpn = std::any_of(networkManager.SavedConnections().begin(), networkManager.SavedConnections().end(),
            [](const SavedConnection& connection) { return connection.isVpn && connection.isActive; });
        menu.AddSeparator();
        menu.AddRow("Ethernet", "network-wired", ethernet ? "Connected" : "Disconnected", {});
        menu.AddRow("VPN", "network-vpn", vpn ? "Connected" : "Disconnected", {});
        menu.AddSeparator();
    };

    TrayInteraction::Install(tray, spec);

    tray.Run();
    return 0;
}
