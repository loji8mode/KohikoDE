#pragma once

#include "DesktopNotification.h"
#include "IconResolver.h"
#include "NotificationPreferences.h"
#include "Types.h"

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>

struct DBusConnection;
struct DBusMessage;

namespace Kohiko
{
class NotificationCenter;

class NotificationServer
{
public:
    NotificationServer() = default;
    ~NotificationServer();
    NotificationServer(const NotificationServer&) = delete;
    NotificationServer& operator=(const NotificationServer&) = delete;

    void Start(NotificationCenter& center, std::function<Rect()> monitor);
    void Configure(NotificationPreferences preferences, const std::string& iconTheme);
    int Fd() const;
    bool Pending() const { return m_pending; }
    bool WantsWrite() const;
    void Dispatch();
    bool Available() const { return m_owner; }
    bool Allows(const std::string& app) const { return !m_locked && m_preferences.Allows(app); }
    void SetLocked(bool locked);
    std::string ProviderStatus() const;

private:
    void Claim();
    void Handle(DBusMessage* message);
    void Notify(DBusMessage* message);
    void Signal(const char* method, const std::string& sender, std::uint32_t id,
                std::uint32_t reason, const std::string* action = nullptr);
    std::string ResolveIcon(const std::string& desktop, const std::string& name);

    struct Record { std::string sender, application; };
    DBusConnection* m_bus = nullptr;
    NotificationCenter* m_center = nullptr;
    std::function<Rect()> m_monitor;
    NotificationPreferences m_preferences;
    std::vector<NotificationApp> m_apps;
    std::map<std::uint32_t, Record> m_records;
    std::uint32_t m_serial = 0;
    std::chrono::steady_clock::time_point m_budgetStart;
    unsigned m_requests = 0;
    bool m_owner = false;
    bool m_locked = false;
    bool m_pending = false;
    std::string m_iconTheme;
    std::unique_ptr<IconResolver> m_icons;
    unsigned m_iconLookups = 0;
};
}
