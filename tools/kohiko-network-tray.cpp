#include "AppInstanceLock.h"
#include "NetworkManagerClient.h"
#include "NotificationClient.h"
#include "TrayIconClient.h"
#include "TrayInteraction.h"
#include "UiDrawing.h"
#include "UiPopupMenu.h"

#include <X11/Xlib.h>
#include <algorithm>

using namespace Kohiko;

namespace
{

std::string CurrentIcon(const NetworkManagerClient& nm)
{
    if (!nm.Available())
        return "wifi-off";

    if (!nm.NetworkingEnabled())
        return "wifi-off";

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
        if (s >= 80) return "wifi";
        if (s >= 55) return "wifi-high";
        if (s >= 30) return "wifi-low";
        return "wifi-low";
    }

    return "wifi-off";
}


}

int main()
{
    TrayIconClient tray;
    if (!tray.Create(22, PanelTrayRole::Network))
        return 1;

    NetworkManagerClient networkManager;
    networkManager.Connect(true);

    networkManager.SetChangeHandler([&] { tray.RequestRedraw(); });

    std::optional<TrayIconClient::TimerId> reconnect;
    std::function<void()> watchBus;
    auto retryBus = [&] {
        if (reconnect) return;
        reconnect = tray.SetInterval(2000, [&] {
            if (!networkManager.Connect(true)) return;
            tray.CancelInterval(*reconnect);
            reconnect.reset();
            watchBus();
        });
    };
    watchBus = [&] {
        const auto fd = networkManager.Fd();
        tray.WatchFd(fd, [&, fd] {
            networkManager.Dispatch();
            if (networkManager.Fd() >= 0) return;
            tray.UnwatchFd(fd);
            tray.RequestRedraw();
            retryBus();
        });
    };
    if (networkManager.Fd() >= 0) watchBus();
    else retryBus();

    tray.SetDrawCallback([&](Display* display, Window window, GC gc, Visual* visual, Colormap, int size)
    {
        const auto icon = CurrentIcon(networkManager);
        UiPaintFrame paint(display, window, visual, size, size);
        UiSymbol(display, window, gc, Rect{0, 0, size, size}.Shrunk(2), icon, tray.Theme().foreground);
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

    std::string operationStatus;
    auto report = [&notifications, &tray, &operationStatus](const OperationResult& result)
    {
        operationStatus = result.ok ? std::string() : result.message;
        tray.RequestRedraw();
        if (!result.ok && notifications.Available())
            notifications.Notify("Kohiko Network", "network-wireless", "Network", result.message, 8000);
    };

    TrayInteraction::Spec spec;
    spec.appId = "kohiko-network";
    spec.executable = "kohiko-network";
    spec.openLabel = "Open Network Settings";
    spec.title = "Connections";
    spec.icon = "network-wireless";
    spec.buildMenu = [&networkManager, report, &operationStatus](PopupMenu& menu)
    {
        if (!operationStatus.empty()) menu.AddRow("Action failed", "info", operationStatus, {});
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
            if (wifiDevice->connecting || networkManager.AnyOperationPending())
                menu.AddRow("Updating network", "network-wireless", "Waiting for NetworkManager", {});
            if (wifiDevice->accessPoints.empty()) menu.AddItem("No networks found", {});
            for (const auto& ap : wifiDevice->accessPoints)
            {
                const std::string access = ap.objectPath;
                const std::string ssid = ap.ssid;
                const char* icon = ap.strength >= 65 ? "network-wireless-signal-good"
                    : ap.strength >= 40 ? "network-wireless-signal-ok" : "network-wireless-signal-weak";
                if (ap.isActiveConnection)
                    menu.AddRow(ssid, icon, "Connected · " + std::to_string(ap.strength) + "%", "Disconnect",
                                [&networkManager, path, report] { networkManager.DisconnectDeviceAsync(path, report); }, {}, true);
                else if (ap.secured)
                    menu.AddRow(ssid, "network-lock", "Secured network", "Open",
                                [] { AppInstanceLock::LaunchOrRaise("kohiko-network", "kohiko-network"); });
                else
                    menu.AddRow(ssid, icon, "Open network · " + std::to_string(ap.strength) + "%", "Connect",
                                [&networkManager, path, access, ssid, report]
                                { networkManager.ConnectToAccessPointAsync(path, access, ssid, "", report); }, {}, true);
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
