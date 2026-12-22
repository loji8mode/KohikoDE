#include "NotificationClient.h"
#include "Config.h"
#include "ConfigPath.h"
#include "NotificationPreferences.h"
#include "IpcPath.h"

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <cstring>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace Kohiko
{

bool RelayAudioToast(Display* display, const std::string& body)
{
    const auto marker = XInternAtom(display, kKohikoToastRelay, True);
    if (!marker)
        return false;
    Atom type = None;
    int format = 0;
    unsigned long count = 0, left = 0;
    unsigned char* value = nullptr;
    XGetWindowProperty(display, DefaultRootWindow(display), marker, 0, 1,
                       False, XA_CARDINAL, &type, &format, &count, &left, &value);
    const bool routed = value && type == XA_CARDINAL && format == 32 && count == 1 &&
                        *reinterpret_cast<unsigned long*>(value) == 1;
    if (value)
        XFree(value);
    if (!routed)
        return false;

    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    const auto path = IpcSocketPath();
    if (path.size() >= sizeof(address.sun_path))
        return true;
    std::memcpy(address.sun_path, path.c_str(), path.size() + 1);
    const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0)
        return true;
    if (connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0)
    {
        const auto request = "notify-audio " + NotificationText(body, 384) + "\n";
        send(fd, request.data(), request.size(), MSG_NOSIGNAL);
    }
    close(fd);
    return true;
}

NotificationClient::NotificationClient() = default;
NotificationClient::~NotificationClient() = default;

bool NotificationClient::Connect()
{
    return m_bus.Connect(DBusClient::Bus::Session);
}

bool NotificationClient::Available() const
{
    return m_bus.Available();
}

std::uint32_t NotificationClient::Notify(
    const std::string& appName,
    const std::string& iconName,
    const std::string& summary,
    const std::string& body,
    int timeoutMs)
{
    if (!m_bus.Available()) return 0;
    Config config;
    config.Load(ConfigPath());
    if (!NotificationPreferences::From(config).Allows(NotificationPreferences::AppId({}, appName)))
        return 0;

    std::vector<DBusValue> reply;
    bool ok = m_bus.Call(
        "org.freedesktop.Notifications", "/org/freedesktop/Notifications", "org.freedesktop.Notifications", "Notify",
        {
            DBusValue::MakeString(appName),
            DBusValue::MakeUInt32(0),                    // replaces_id - always a fresh notification
            DBusValue::MakeString(iconName),
            DBusValue::MakeString(summary),
            DBusValue::MakeString(body),
            DBusValue::MakeArray({}, 's'),                // actions - none
            DBusValue::MakeDict({}),                      // hints - none
            DBusValue::MakeInt32(timeoutMs)
        },
        &reply
    );

    if (!ok || reply.empty())
        return 0;

    return static_cast<std::uint32_t>(reply.front().AsUInt());
}

}
