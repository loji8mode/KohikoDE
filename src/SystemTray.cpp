#include "SystemTray.h"

#include "XConnection.h"

#include <X11/Xatom.h>

#include <algorithm>
#include <string>

namespace Kohiko
{

namespace
{
    // System Tray Protocol opcodes (sent as data.l[1] of a ClientMessage
    // whose message_type is _NET_SYSTEM_TRAY_OPCODE). Only DOCK is
    // handled - see the class comment in SystemTray.h.
    constexpr long kSystemTrayRequestDock = 0;

    // XEMBED opcode (sent as data.l[1] of a ClientMessage whose
    // message_type is _XEMBED).
    constexpr long kXEmbedEmbeddedNotify = 0;

    // The XEMBED protocol version Kohiko speaks - just enough of the
    // handshake for an icon to map itself and start drawing.
    constexpr long kXEmbedProtocolVersion = 0;

    constexpr int kIconSpacing = 4;

    int IconSize(int barHeight)
    {
        return std::clamp(barHeight - 6, 12, 24);
    }

    int FitWidth(size_t count, int barHeight, int limit)
    {
        const int size = IconSize(barHeight);
        const int stride = size + kIconSpacing;
        const int slots = std::min(static_cast<int>(count), (std::max(0, limit) + kIconSpacing) / stride);
        return slots ? slots * stride - kIconSpacing : 0;
    }

}

void SystemTray::Initialize(
    XConnection& connection,
    ::Window barWindow)
{
    m_connection = &connection;
    m_barWindow = barWindow;

    Display* display = connection.GetDisplay();
    int screen = connection.Screen();

    std::string selectionName =
        "_NET_SYSTEM_TRAY_S" + std::to_string(screen);

    m_selectionAtom   = XInternAtom(display, selectionName.c_str(), False);
    m_trayOpcodeAtom  = XInternAtom(display, "_NET_SYSTEM_TRAY_OPCODE", False);
    m_managerAtom     = XInternAtom(display, "MANAGER", False);
    m_orientationAtom = XInternAtom(display, "_NET_SYSTEM_TRAY_ORIENTATION", False);
    m_xembedAtom      = XInternAtom(display, "_XEMBED", False);
    m_roleAtom        = XInternAtom(display, PANEL_TRAY_ROLE_PROPERTY, False);

    // Launcher.cpp gets per-pixel icon transparency by asking Imlib2
    // for a 1-bit shape mask and clipping XCopyArea with it - that
    // works there because Launcher draws every icon pixmap itself.
    // Tray icons are the opposite: they're real top-level windows
    // belonging to other processes, reparented in via XEmbed, so
    // there's no pixmap of ours to mask. The equivalent trick for a
    // reparented window is ParentRelative: instead of owning a solid
    // fill (this used to be BlackPixel, which is why every tray icon
    // sat on a visible black square that didn't match the Bar's actual
    // - configurable, non-black - background colour), the container
    // asks X to paint whatever its parent (the Bar window) would have
    // painted there. Because that's a live reference to the parent's
    // background attribute rather than a snapshot, it keeps tracking
    // the Bar's background automatically even across a config reload
    // that changes bar.background.
    XSetWindowAttributes attrs{};
    attrs.background_pixmap = ParentRelative;
    attrs.event_mask = 0; // icons paint themselves - we don't need Expose here

    m_external.window = XCreateWindow(display, barWindow, 0, 0, 1, 1, 0, DefaultDepth(display, screen),
                                      InputOutput, DefaultVisual(display, screen), CWBackPixmap, &attrs);
    m_native.window = XCreateWindow(display, barWindow, 0, 0, 1, 1, 0, DefaultDepth(display, screen),
                                    InputOutput, DefaultVisual(display, screen), CWBackPixmap, &attrs);

    if (XGetSelectionOwner(display, m_selectionAtom) != None)
        return;

    XSetSelectionOwner(display, m_selectionAtom, m_external.window, CurrentTime);
    m_ownsSelection = XGetSelectionOwner(display, m_selectionAtom) == m_external.window;

    if (!m_ownsSelection)
        return;

    long orientation = 0; // SYSTEM_TRAY_ORIENTATION_HORZ

    XChangeProperty(
        display,
        m_external.window,
        m_orientationAtom,
        XA_CARDINAL,
        32,
        PropModeReplace,
        reinterpret_cast<unsigned char*>(&orientation),
        1);

    // This is how tray-icon applications discover a tray exists at
    // all - broadcast the MANAGER selection announcement the System
    // Tray Protocol spec requires.
    XClientMessageEvent manager{};
    manager.type = ClientMessage;
    manager.window = connection.Root();
    manager.message_type = m_managerAtom;
    manager.format = 32;
    manager.data.l[0] = CurrentTime;
    manager.data.l[1] = static_cast<long>(m_selectionAtom);
    manager.data.l[2] = static_cast<long>(m_external.window);

    XSendEvent(
        display,
        connection.Root(),
        False,
        StructureNotifyMask,
        reinterpret_cast<XEvent*>(&manager));

    XFlush(display);
}

void SystemTray::Shutdown()
{
    if (!m_connection)
        return;

    Display* display = m_connection->GetDisplay();

    if (!display)
        return;

    if (m_ownsSelection && XGetSelectionOwner(display, m_selectionAtom) == m_external.window)
        XSetSelectionOwner(display, m_selectionAtom, None, CurrentTime);
    m_ownsSelection = false;

    for (auto* group : {&m_external, &m_native})
    {
        // These windows belong to other processes. Detach them before
        // destroying the container and keep them hidden until re-docked.
        for (const auto& icon : group->icons)
        {
            XUnmapWindow(display, icon.window);
            XReparentWindow(display, icon.window, m_connection->Root(), 0, 0);
            XRemoveFromSaveSet(display, icon.window);
        }
        if (group->window)
            XDestroyWindow(display, group->window);
        *group = {};
    }
    m_nativeBackground.reset();
}

void SystemTray::AttachTo(::Window bar)
{
    if (!m_connection || !m_external.window || m_barWindow == bar)
        return;
    m_barWindow = bar;
    auto* display = m_connection->GetDisplay();
    for (const auto* group : {&m_external, &m_native})
        XReparentWindow(display, group->window, bar, group->geometry.x, group->geometry.y);
}

void SystemTray::Reposition(int barHeight, const Rect& external, const Rect& native,
                            unsigned long nativeBackground)
{
    if (!m_ownsSelection)
        return;
    const int size = IconSize(barHeight);
    if (size != m_iconSize)
    {
        m_iconSize = size;
        ReflowIcons(m_external);
        ReflowIcons(m_native);
    }

    if (m_nativeBackground != nativeBackground)
    {
        m_nativeBackground = nativeBackground;
        auto* display = m_connection->GetDisplay();
        XSetWindowBackground(display, m_native.window, nativeBackground);
        XClearWindow(display, m_native.window);
        for (const auto& icon : m_native.icons)
            XClearArea(display, icon.window, 0, 0, 0, 0, True);
    }
    PlaceGroup(m_external, external);
    PlaceGroup(m_native, native);
}

void SystemTray::PlaceGroup(Group& group, const Rect& geometry)
{
    if (geometry == group.geometry)
        return;
    auto* display = m_connection->GetDisplay();
    if (geometry.width > 0)
    {
        XMoveResizeWindow(display, group.window, geometry.x, geometry.y, geometry.width, geometry.height);
        if (group.geometry.width == 0)
            XMapWindow(display, group.window);
    }
    else if (group.geometry.width > 0)
    {
        XUnmapWindow(display, group.window);
    }
    group.geometry = geometry;
}

int SystemTray::ExternalWidth(int barHeight, int limit) const
{
    return FitWidth(m_external.icons.size(), barHeight, limit);
}

int SystemTray::NativeWidth(int barHeight, int limit) const
{
    return FitWidth(m_native.icons.size(), barHeight, limit);
}

PanelTrayRole SystemTray::ReadRole(::Window icon) const
{
    Atom type = None;
    int format = 0;
    unsigned long count = 0, remaining = 0;
    unsigned char* data = nullptr;
    XGetWindowProperty(m_connection->GetDisplay(), icon, m_roleAtom, 0, 1, False, XA_CARDINAL,
                       &type, &format, &count, &remaining, &data);
    auto role = PanelTrayRole::External;
    if (data)
    {
        if (type == XA_CARDINAL && format == 32 && count == 1 && remaining == 0)
        {
            auto value = *reinterpret_cast<unsigned long*>(data);
            if (value >= static_cast<unsigned long>(PanelTrayRole::Network) &&
                value <= static_cast<unsigned long>(PanelTrayRole::Audio))
                role = static_cast<PanelTrayRole>(value);
        }
        XFree(data);
    }
    return role;
}

::Window SystemTray::HandleClientMessage(
    const XClientMessageEvent& event)
{
    if (!m_ownsSelection || event.window != m_external.window)
        return 0;

    if (event.message_type != m_trayOpcodeAtom || event.format != 32)
        return 0;

    if (event.data.l[1] == kSystemTrayRequestDock)
    {
        ::Window icon = static_cast<::Window>(event.data.l[2]);

        if (icon && !IsDocked(icon))
        {
            DockIcon(icon);
            return icon;
        }
    }

    // SYSTEM_TRAY_BEGIN_MESSAGE / SYSTEM_TRAY_CANCEL_MESSAGE (balloon
    // popups) are intentionally left unhandled - see the class
    // comment in SystemTray.h.
    return 0;
}

void SystemTray::HandleWindowDestroyed(
    WindowID window)
{
    UndockIcon(window);
}

::Window SystemTray::ContainerWindow() const
{
    return m_external.window;
}

bool SystemTray::IsDocked(::Window icon) const
{
    auto hasIcon = [icon](const Group& group) {
        return std::any_of(group.icons.begin(), group.icons.end(),
                           [icon](const Icon& item) { return item.window == icon; });
    };
    return hasIcon(m_external) || hasIcon(m_native);
}

void SystemTray::DockIcon(
    ::Window icon)
{
    Display* display = m_connection->GetDisplay();

    // So DestroyNotify (cleanup) and PropertyNotify (XEMBED_INFO
    // changes) for this specific icon reach WindowManager's normal
    // event dispatch - the same path every other window's events
    // already go through.
    XSelectInput(display, icon, StructureNotifyMask | PropertyChangeMask);

    // Best-effort only: an icon app that paints its own opaque surface
    // (most toolkits do) will just draw straight over this, and that's
    // fine - this only helps the simpler icons that leave X to fill in
    // whatever they don't explicitly paint, so those show the tray's
    // real background instead of a black/white square around the
    // glyph. A misbehaving client refusing this is a normal, harmless
    // async X error (caught by XConnection's global error handler),
    // not something that can take the rest of DockIcon() down with it.
    XSetWindowAttributes iconAttrs{};
    iconAttrs.background_pixmap = ParentRelative;
    XChangeWindowAttributes(display, icon, CWBackPixmap, &iconAttrs);

    const auto role = ReadRole(icon);
    auto& group = role == PanelTrayRole::External ? m_external : m_native;
    XAddToSaveSet(display, icon);
    XReparentWindow(display, icon, group.window, 0, 0);

    auto where = std::upper_bound(group.icons.begin(), group.icons.end(), role,
                                  [](PanelTrayRole value, const Icon& item) { return value < item.role; });
    group.icons.insert(where, {icon, role});
    ReflowIcons(group);

    XMapWindow(display, icon);

    // Tell the icon it's been embedded, per the XEMBED handshake -
    // most toolkits (GTK's GtkStatusIcon/libappindicator backends
    // included) wait for this before they start drawing.
    XClientMessageEvent notify{};
    notify.type = ClientMessage;
    notify.window = icon;
    notify.message_type = m_xembedAtom;
    notify.format = 32;
    notify.data.l[0] = CurrentTime;
    notify.data.l[1] = kXEmbedEmbeddedNotify;
    notify.data.l[2] = 0;
    notify.data.l[3] = static_cast<long>(group.window);
    notify.data.l[4] = kXEmbedProtocolVersion;

    XSendEvent(display, icon, False, NoEventMask, reinterpret_cast<XEvent*>(&notify));
    XFlush(display);
}

void SystemTray::UndockIcon(
    ::Window icon)
{
    for (auto* group : {&m_external, &m_native})
        if (std::erase_if(group->icons, [icon](const Icon& item) { return item.window == icon; }))
        {
            ReflowIcons(*group);
            return;
        }
}

void SystemTray::ReflowIcons(const Group& group)
{
    auto* display = m_connection->GetDisplay();
    int x = 0;
    for (const auto& icon : group.icons)
    {
        XMoveResizeWindow(display, icon.window, x, 0, m_iconSize, m_iconSize);
        x += m_iconSize + kIconSpacing;
    }
}

}
