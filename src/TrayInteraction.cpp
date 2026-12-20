#include "TrayInteraction.h"

#include "AppInstanceLock.h"
#include "TrayIconClient.h"

#include <X11/Xlib.h>

namespace Kohiko
{

void TrayInteraction::OpenMainWindow(const Spec& spec)
{
    AppInstanceLock::LaunchOrRaise(spec.appId, spec.executable);
}

void TrayInteraction::ShowContextMenu(TrayIconClient& tray, const Spec& spec)
{
    auto menu = std::make_unique<PopupMenu>();
    menu->SetHeading(spec.title.empty() ? spec.openLabel : spec.title, spec.icon);
    menu->SetBuilder([spec](PopupMenu& content) {
        if (spec.buildMenu) spec.buildMenu(content);
        content.AddRow(spec.openLabel, "settings", {}, {}, [spec] { OpenMainWindow(spec); });
    });
    tray.ShowPopup(std::move(menu));
}

void TrayInteraction::Install(TrayIconClient& tray, Spec spec)
{
    tray.SetLeftClickHandler([spec] { OpenMainWindow(spec); });
    tray.SetRightClickHandler([&tray, spec] { ShowContextMenu(tray, spec); });
}

}
