#include "AppInstanceLock.h"
#include "BluezClient.h"
#include "NotificationClient.h"
#include "TrayIconClient.h"
#include "TrayInteraction.h"
#include "UiDrawing.h"
#include "UiPopupMenu.h"

#include <X11/Xlib.h>

using namespace Kohiko;

namespace
{

std::string CurrentIcon(const BluezClient& bluez)
{
    if (!bluez.Available() || bluez.Adapters().empty() || !bluez.Adapters().front().powered)
        return "bluetooth-off";
    for (const auto& device : bluez.Devices())
        if (device.connected) return "bluetooth-connected";
    return "bluetooth";
}


}

int main()
{
    TrayIconClient tray;
    if (!tray.Create(22, PanelTrayRole::Bluetooth))
        return 1;

    BluezClient bluez;
    bluez.Connect(true);

    bluez.SetChangeHandler([&] { tray.RequestRedraw(); });

    std::optional<TrayIconClient::TimerId> reconnect;
    std::function<void()> watchBus;
    auto retryBus = [&] {
        if (reconnect) return;
        reconnect = tray.SetInterval(2000, [&] {
            if (!bluez.Connect(true)) return;
            tray.CancelInterval(*reconnect);
            reconnect.reset();
            watchBus();
        });
    };
    watchBus = [&] {
        const auto fd = bluez.Fd();
        tray.WatchFd(fd, [&, fd] {
            bluez.Dispatch();
            if (bluez.Fd() >= 0) return;
            tray.UnwatchFd(fd);
            tray.RequestRedraw();
            retryBus();
        });
    };
    if (bluez.Fd() >= 0) watchBus();
    else retryBus();

    tray.SetDrawCallback([&](Display* display, Window window, GC gc, Visual* visual, Colormap, int size)
    {
        const auto icon = CurrentIcon(bluez);
        UiPaintFrame paint(display, window, visual, size, size);
        UiSymbol(display, window, gc, Rect{0, 0, size, size}.Shrunk(2), icon, tray.Theme().foreground);
    });

    // The one mouse contract of Kohiko's native tray utilities (see
    // TrayInteraction.h): left click = open/raise the Bluetooth window,
    // right click = this quick menu. The menu's actions are all
    // asynchronous: they return at once, the result is applied when
    // BlueZ answers, and a failure is shown as a desktop notification
    // instead of silently doing nothing.
    tray.WatchFd(bluez.OperationFd(), [&] { bluez.DispatchOperations(); });

    NotificationClient notifications;
    notifications.Connect();

    std::string operationStatus;
    auto report = [&notifications, &tray, &operationStatus](const OperationResult& result)
    {
        operationStatus = result.ok ? std::string() : result.message;
        tray.RequestRedraw();
        if (!result.ok && notifications.Available())
            notifications.Notify("Kohiko Bluetooth", "bluetooth", "Bluetooth", result.message, 8000);
    };

    TrayInteraction::Spec spec;
    spec.appId = "kohiko-bluetooth";
    spec.executable = "kohiko-bluetooth";
    spec.openLabel = "Open Bluetooth Settings";
    spec.title = "Bluetooth";
    spec.icon = "bluetooth";
    spec.buildMenu = [&bluez, report, &operationStatus](PopupMenu& menu)
    {
        if (!operationStatus.empty()) menu.AddRow("Action failed", "info", operationStatus, {});
        if (!bluez.Available() || bluez.Adapters().empty())
        {
            menu.AddRow("Bluetooth unavailable", "bluetooth", "Could not connect to BlueZ.", {});
            menu.AddSeparator();
            return;
        }
        const auto& adapter = bluez.Adapters().front();
        const std::string path = adapter.objectPath;
        const bool powered = adapter.powered;
        menu.AddRow("Bluetooth", "bluetooth", powered ? "On" : "Off", {},
                    [&bluez, path, powered, report] { bluez.SetAdapterPoweredAsync(path, !powered, report); },
                    powered);

        if (powered)
        {
            for (bool connected : {true, false})
            {
                menu.AddHeading(connected ? "Connected devices" : "Paired devices");
                bool any = false;
                for (const auto& device : bluez.Devices())
                {
                    if (device.connected != connected || (!connected && !device.paired)) continue;
                    any = true;
                    const auto id = device.objectPath;
                    const bool busy = bluez.IsDeviceBusy(id);
                    std::string status = connected ? "Connected" : "Paired";
                    if (device.batteryPercent >= 0)
                        status += "  ·  Battery " + std::to_string(device.batteryPercent) + "%";
                    menu.AddRow(device.name, device.icon.empty() ? "bluetooth" : device.icon,
                                status, busy ? "Working…" : connected ? "Disconnect" : "Connect",
                                busy ? std::function<void()>{} : [&bluez, id, connected, report]
                    {
                        if (connected) bluez.DisconnectDeviceAsync(id, report);
                        else bluez.ConnectDeviceAsync(id, report);
                    }, {}, true);
                }
                if (!any) menu.AddItem(connected ? "No connected devices" : "No paired devices", {});
            }
        }
        menu.AddSeparator();
    };

    TrayInteraction::Install(tray, spec);

    tray.Run();
    return 0;
}
