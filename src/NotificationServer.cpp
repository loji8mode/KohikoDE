#include "NotificationServer.h"
#include "NotificationCenter.h"
#include "NotificationLayout.h"
#include "Version.h"
#include <cstdlib>

#ifdef KOHIKO_HAVE_DBUS
#include <dbus/dbus.h>
#include <gio/gdesktopappinfo.h>
#include <algorithm>
#include <cstring>

namespace Kohiko
{
namespace
{
constexpr char Interface[] = "org.freedesktop.Notifications";
constexpr char Path[] = "/org/freedesktop/Notifications";
constexpr char Match[] = "type='signal',sender='org.freedesktop.DBus',"
    "interface='org.freedesktop.DBus',member='NameOwnerChanged',arg0='org.freedesktop.Notifications'";
constexpr char Introspection[] = R"xml(<node>
  <interface name="org.freedesktop.Notifications">
    <method name="GetCapabilities"><arg type="as" direction="out"/></method>
    <method name="Notify">
      <arg name="app_name" type="s" direction="in"/><arg name="replaces_id" type="u" direction="in"/>
      <arg name="app_icon" type="s" direction="in"/><arg name="summary" type="s" direction="in"/>
      <arg name="body" type="s" direction="in"/><arg name="actions" type="as" direction="in"/>
      <arg name="hints" type="a{sv}" direction="in"/><arg name="expire_timeout" type="i" direction="in"/>
      <arg name="id" type="u" direction="out"/>
    </method>
    <method name="CloseNotification"><arg name="id" type="u" direction="in"/></method>
    <method name="GetServerInformation">
      <arg type="s" direction="out"/><arg type="s" direction="out"/>
      <arg type="s" direction="out"/><arg type="s" direction="out"/>
    </method>
    <signal name="NotificationClosed"><arg type="u"/><arg type="u"/></signal>
    <signal name="ActionInvoked"><arg type="u"/><arg type="s"/></signal>
  </interface>
  <interface name="org.freedesktop.DBus.Introspectable">
    <method name="Introspect"><arg type="s" direction="out"/></method>
  </interface>
</node>)xml";

void Send(DBusConnection* bus, DBusMessage* reply)
{
    if (!reply) return;
    dbus_connection_send(bus, reply, nullptr);
    dbus_message_unref(reply);
}

std::string_view ReadString(DBusMessageIter& item)
{
    const char* value = nullptr;
    dbus_message_iter_get_basic(&item, &value);
    return value ? value : "";
}

template<typename T>
T Take(DBusMessageIter& item)
{
    T value{};
    dbus_message_iter_get_basic(&item, &value);
    dbus_message_iter_next(&item);
    return value;
}

NotificationImage ReadImage(DBusMessageIter value)
{
    char* signature = dbus_message_iter_get_signature(&value);
    if (!signature) return {};
    const bool validType = std::strcmp(signature, "(iiibiiay)") == 0;
    dbus_free(signature);
    if (!validType) return {};

    DBusMessageIter fields, bytes;
    dbus_message_iter_recurse(&value, &fields);
    const auto width = Take<dbus_int32_t>(fields);
    const auto height = Take<dbus_int32_t>(fields);
    const auto stride = Take<dbus_int32_t>(fields);
    const auto alpha = Take<dbus_bool_t>(fields);
    const auto bits = Take<dbus_int32_t>(fields);
    const auto channels = Take<dbus_int32_t>(fields);
    if (width <= 0 || height <= 0 || width > 512 || height > 512 || bits != 8 ||
        channels != (alpha ? 4 : 3) || stride < width * channels || stride > 8192)
        return {};
    dbus_message_iter_recurse(&fields, &bytes);
    if (dbus_message_iter_get_arg_type(&bytes) != DBUS_TYPE_BYTE) return {};
    const unsigned char* data = nullptr;
    int length = 0;
    dbus_message_iter_get_fixed_array(&bytes, &data, &length);
    if (!data || length != (height - 1) * stride + width * channels) return {};

    const int scale = std::max({width, height, NotificationLayout::kDeskAvatar});
    const int savedWidth = std::max(1, width * NotificationLayout::kDeskAvatar / scale);
    const int savedHeight = std::max(1, height * NotificationLayout::kDeskAvatar / scale);
    NotificationImage image{savedWidth, savedHeight, {}};
    image.pixels.reserve(savedWidth * savedHeight);
    for (int y = 0; y < savedHeight; ++y)
        for (int x = 0; x < savedWidth; ++x)
        {
            const int sourceY = (2 * y + 1) * height / (2 * savedHeight);
            const int sourceX = (2 * x + 1) * width / (2 * savedWidth);
            const auto* rgba = data + sourceY * stride + sourceX * channels;
            const unsigned a = alpha ? rgba[3] : 255;
            auto premultiply = [a](unsigned c) { return (c * a + 127) / 255; };
            image.pixels.push_back((a << 24) | (premultiply(rgba[0]) << 16) |
                                  (premultiply(rgba[1]) << 8) | premultiply(rgba[2]));
        }
    return image;
}

bool SafeIcon(std::string_view name)
{
    return !name.empty() && name.size() <= 160 && name.front() != '.' &&
        std::all_of(name.begin(), name.end(), [](unsigned char c) {
            return g_ascii_isalnum(c) || c == '.' || c == '-' || c == '_';
        });
}
}

NotificationServer::~NotificationServer()
{
    if (m_bus)
    {
        dbus_connection_close(m_bus);
        dbus_connection_unref(m_bus);
    }
}

void NotificationServer::Start(NotificationCenter& center, std::function<Rect()> monitor)
{
    m_center = &center;
    m_monitor = std::move(monitor);
    m_apps = ReadNotificationApps();
    // Avoid autolaunching a separate private bus for sessions that have none.
    auto* address = std::getenv("DBUS_SESSION_BUS_ADDRESS");
    if (!address || !*address) return;
    m_bus = dbus_bus_get_private(DBUS_BUS_SESSION, nullptr);
    if (!m_bus) return;
    dbus_connection_set_exit_on_disconnect(m_bus, false);
    dbus_bus_add_match(m_bus, Match, nullptr);
    Claim();
}

void NotificationServer::Claim()
{
    const int result = dbus_bus_request_name(m_bus, Interface, DBUS_NAME_FLAG_DO_NOT_QUEUE, nullptr);
    m_owner = result == DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER || result == DBUS_REQUEST_NAME_REPLY_ALREADY_OWNER;
}

int NotificationServer::Fd() const
{
    int fd = -1;
    if (m_bus && dbus_connection_get_is_connected(m_bus))
        dbus_connection_get_unix_fd(m_bus, &fd);
    return fd;
}

bool NotificationServer::WantsWrite() const
{
    return m_bus && dbus_connection_has_messages_to_send(m_bus);
}

void NotificationServer::Dispatch()
{
    m_pending = false;
    if (!m_bus) return;
    if (!dbus_connection_read_write(m_bus, 0))
    {
        m_owner = false;
        return;
    }
    // Yield between batches so a noisy client cannot crowd out X11.
    for (int work = 0; work < 16; ++work)
    {
        auto* message = dbus_connection_pop_message(m_bus);
        if (!message) return;
        Handle(message);
        dbus_message_unref(message);
    }
    m_pending = true;
}

void NotificationServer::Handle(DBusMessage* message)
{
    if (dbus_message_is_signal(message, DBUS_INTERFACE_DBUS, "NameOwnerChanged") &&
        dbus_message_has_sender(message, DBUS_SERVICE_DBUS))
    {
        const char *name = nullptr, *oldOwner = nullptr, *newOwner = nullptr;
        if (!m_owner && dbus_message_get_args(message, nullptr, DBUS_TYPE_STRING, &name,
              DBUS_TYPE_STRING, &oldOwner, DBUS_TYPE_STRING, &newOwner, DBUS_TYPE_INVALID) &&
            std::string_view(name) == Interface && *oldOwner && !*newOwner)
            Claim();
        return;
    }
    if (!m_owner || dbus_message_get_type(message) != DBUS_MESSAGE_TYPE_METHOD_CALL) return;

    if (!dbus_message_has_path(message, Path))
    {
        Send(m_bus, dbus_message_new_error(message, DBUS_ERROR_UNKNOWN_OBJECT, "Unknown notification object"));
        return;
    }
    if (dbus_message_is_method_call(message, DBUS_INTERFACE_INTROSPECTABLE, "Introspect"))
    {
        auto* reply = dbus_message_new_method_return(message);
        const char* xml = Introspection;
        if (reply) dbus_message_append_args(reply, DBUS_TYPE_STRING, &xml, DBUS_TYPE_INVALID);
        Send(m_bus, reply);
        return;
    }
    if (!dbus_message_get_interface(message) || dbus_message_has_interface(message, Interface))
    {
        const auto member = std::string_view(dbus_message_get_member(message));
        if (member == "Notify" && dbus_message_has_signature(message, "susssasa{sv}i"))
        {
            Notify(message);
            return;
        }
        if (member == "CloseNotification" && dbus_message_has_signature(message, "u"))
        {
            std::uint32_t id = 0;
            dbus_message_get_args(message, nullptr, DBUS_TYPE_UINT32, &id, DBUS_TYPE_INVALID);
            auto entry = m_records.find(id);
            if (entry == m_records.end() || entry->second.sender != dbus_message_get_sender(message))
                Send(m_bus, dbus_message_new_error(message, DBUS_ERROR_FAILED, "Unknown notification ID"));
            else
            {
                Send(m_bus, dbus_message_new_method_return(message));
                m_center->Close(id, 3);
            }
            return;
        }
        if (member == "GetServerInformation" && dbus_message_has_signature(message, ""))
        {
            auto* reply = dbus_message_new_method_return(message);
            const char *name = "KohikoDE", *vendor = "KohikoDE", *version = VERSION, *spec = "1.2";
            if (reply) dbus_message_append_args(reply, DBUS_TYPE_STRING, &name, DBUS_TYPE_STRING, &vendor,
                    DBUS_TYPE_STRING, &version, DBUS_TYPE_STRING, &spec, DBUS_TYPE_INVALID);
            Send(m_bus, reply);
            return;
        }
        if (member == "GetCapabilities" && dbus_message_has_signature(message, ""))
        {
            auto* reply = dbus_message_new_method_return(message);
            const char* capabilities[] = {"actions", "body", "icon-static"};
            const char** array = capabilities;
            if (reply) dbus_message_append_args(reply, DBUS_TYPE_ARRAY, DBUS_TYPE_STRING, &array, 3, DBUS_TYPE_INVALID);
            Send(m_bus, reply);
            return;
        }
        if (member == "Notify" || member == "CloseNotification" ||
            member == "GetServerInformation" || member == "GetCapabilities")
        {
            Send(m_bus, dbus_message_new_error(message, DBUS_ERROR_INVALID_ARGS, "Invalid Desktop Notifications signature"));
            return;
        }
    }
    Send(m_bus, dbus_message_new_error(message, DBUS_ERROR_UNKNOWN_METHOD, "Unknown notification method"));
}

void NotificationServer::Notify(DBusMessage* message)
{
    const auto now = std::chrono::steady_clock::now();
    if (now - m_budgetStart >= std::chrono::seconds(1))
    {
        m_budgetStart = now;
        m_requests = 0;
    }
    if (++m_requests > 32)
    {
        Send(m_bus, dbus_message_new_error(message, DBUS_ERROR_LIMITS_EXCEEDED, "Too many notifications"));
        return;
    }

    DBusMessageIter args, hints, actions;
    dbus_message_iter_init(message, &args);
    auto name = NotificationText(Take<const char*>(args), 96);
    const auto replace = Take<std::uint32_t>(args);
    auto icon = std::string_view(Take<const char*>(args));
    auto title = NotificationText(Take<const char*>(args), 256);
    auto body = NotificationText(Take<const char*>(args), 2048, true);
    dbus_message_iter_recurse(&args, &actions);
    dbus_message_iter_next(&args);
    dbus_message_iter_recurse(&args, &hints);
    dbus_message_iter_next(&args);
    const auto timeout = Take<dbus_int32_t>(args);

    std::string desktop, imageIcon;
    DBusMessageIter rawImage{};
    bool haveImage = false;
    for (int count = 0; count < 48 && dbus_message_iter_get_arg_type(&hints) == DBUS_TYPE_DICT_ENTRY; ++count)
    {
        DBusMessageIter entry, value;
        dbus_message_iter_recurse(&hints, &entry);
        auto key = ReadString(entry);
        dbus_message_iter_next(&entry);
        dbus_message_iter_recurse(&entry, &value);
        if (key == "desktop-entry" && dbus_message_iter_get_arg_type(&value) == DBUS_TYPE_STRING)
        {
            auto candidate = ReadString(value);
            if (SafeIcon(candidate)) desktop = candidate;
        }
        else if ((key == "image-path" || key == "image_path") &&
                 dbus_message_iter_get_arg_type(&value) == DBUS_TYPE_STRING)
        {
            auto candidate = ReadString(value);
            if (SafeIcon(candidate)) imageIcon = candidate;
        }
        else if (key == "image-data" || (!haveImage && (key == "image_data" || key == "icon_data")))
        {
            rawImage = value;
            haveImage = true;
        }
        dbus_message_iter_next(&hints);
    }

    const auto idKey = NotificationPreferences::AppId(desktop, name);
    if (name.empty()) name = desktop.empty() ? "Unknown application" : desktop;
    RememberNotificationApp(m_apps, {idKey, name});

    const std::string sender(dbus_message_get_sender(message));
    std::uint32_t id = replace;
    auto existing = m_records.find(replace);
    const bool replacing = existing != m_records.end() && existing->second.sender == sender;
    if (!replacing)
    {
        do { ++m_serial; } while (!m_serial || m_records.contains(m_serial));
        id = m_serial;
    }

    auto* reply = dbus_message_new_method_return(message);
    if (reply) dbus_message_append_args(reply, DBUS_TYPE_UINT32, &id, DBUS_TYPE_INVALID);
    Send(m_bus, reply);
    if (!Allows(idKey))
    {
        if (replacing) m_center->Close(id, 4);
        else Signal("NotificationClosed", sender, id, 4);
        return;
    }

    DesktopNotification content{std::move(name), std::move(title), std::move(body),
        ResolveIcon(desktop, SafeIcon(icon) ? std::string(icon) : imageIcon), {}, {}};
    if (haveImage) content.image = ReadImage(rawImage);
    for (int count = 0; count < 4 && dbus_message_iter_get_arg_type(&actions) == DBUS_TYPE_STRING; ++count)
    {
        auto key = ReadString(actions);
        dbus_message_iter_next(&actions);
        if (dbus_message_iter_get_arg_type(&actions) != DBUS_TYPE_STRING) break;
        auto label = NotificationText(ReadString(actions), 64);
        dbus_message_iter_next(&actions);
        if (key.size() <= 128 && !key.empty() && (!label.empty() || key == "default"))
            content.actions.push_back({std::string(key), std::move(label)});
    }
    const int milliseconds = m_preferences.timeoutMs ? m_preferences.timeoutMs
        : timeout == 0 ? 0 : timeout < 0 ? 5000 : std::clamp(timeout, 1, 120000);
    const auto previousApplication = replacing ? existing->second.application : std::string{};
    m_records[id] = {sender, idKey};
    const bool accepted = m_center->PostDesktop(id, std::move(content), m_monitor(),
        std::chrono::milliseconds(milliseconds),
        [this, sender, id](unsigned reason) {
            m_records.erase(id);
            Signal("NotificationClosed", sender, id, reason);
        }, [this, sender, id](const std::string& key) {
            Signal("ActionInvoked", sender, id, 0, &key);
        });
    if (!accepted)
    {
        if (replacing)
            m_records[id].application = previousApplication;
        else
        {
            m_records.erase(id);
            Signal("NotificationClosed", sender, id, 4);
        }
    }
}

void NotificationServer::Signal(const char* method, const std::string& sender, std::uint32_t id,
                                std::uint32_t reason, const std::string* action)
{
    auto* signal = dbus_message_new_signal(Path, Interface, method);
    if (!signal) return;
    dbus_message_set_destination(signal, sender.c_str());
    if (action)
    {
        const char* key = action->c_str();
        dbus_message_append_args(signal, DBUS_TYPE_UINT32, &id, DBUS_TYPE_STRING, &key, DBUS_TYPE_INVALID);
    }
    else dbus_message_append_args(signal, DBUS_TYPE_UINT32, &id, DBUS_TYPE_UINT32, &reason, DBUS_TYPE_INVALID);
    Send(m_bus, signal);
}

std::string NotificationServer::ResolveIcon(const std::string& desktop, const std::string& name)
{
    if (!m_icons || m_iconLookups >= 128)
    {
        m_icons = std::make_unique<IconResolver>(m_iconTheme);
        m_iconLookups = 0;
    }
    ++m_iconLookups;
    if (SafeIcon(name))
        if (auto path = m_icons->Resolve(name, NotificationLayout::kDeskIcon); !path.empty()) return path;
    if (desktop.empty()) return {};
    const auto id = desktop.ends_with(".desktop") ? desktop : desktop + ".desktop";
    auto* info = g_desktop_app_info_new(id.c_str());
    if (!info) return {};
    std::string path;
    auto* icon = g_app_info_get_icon(G_APP_INFO(info));
    if (icon && G_IS_THEMED_ICON(icon))
        for (const char* const* names = g_themed_icon_get_names(G_THEMED_ICON(icon)); *names; ++names)
            if (SafeIcon(*names) && !(path = m_icons->Resolve(*names, NotificationLayout::kDeskIcon)).empty()) break;
    g_object_unref(info);
    return path;
}
}

#else
namespace Kohiko
{
NotificationServer::~NotificationServer() = default;
void NotificationServer::Start(NotificationCenter&, std::function<Rect()>) {}
int NotificationServer::Fd() const { return -1; }
bool NotificationServer::WantsWrite() const { return false; }
void NotificationServer::Dispatch() {}
}
#endif

namespace Kohiko
{
void NotificationServer::Configure(NotificationPreferences preferences, const std::string& iconTheme)
{
    m_preferences = std::move(preferences);
    if (iconTheme != m_iconTheme)
    {
        m_iconTheme = iconTheme;
        m_icons.reset();
    }
    if (!m_center) return;
    if (!m_preferences.enabled)
    {
        m_center->ClearOrdinary();
        return;
    }
    for (auto it = m_records.begin(); it != m_records.end();)
    {
        auto item = it++;
        if (!m_preferences.Allows(item->second.application)) m_center->Close(item->first, 4, false);
    }
    m_center->Tick();
}

std::string NotificationServer::ProviderStatus() const
{
    if (m_owner) return "Kohiko is the desktop notification provider.";
    if (Fd() >= 0) return "Another notification provider owns the session bus name.";
    return "The desktop notification service is unavailable in this session.";
}
}
