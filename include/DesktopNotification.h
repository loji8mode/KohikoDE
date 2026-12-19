#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace Kohiko
{
struct NotificationImage
{
    int width = 0;
    int height = 0;
    std::vector<std::uint32_t> pixels;

    explicit operator bool() const { return !pixels.empty(); }
};

struct NotificationAction
{
    std::string key;
    std::string label;
};

struct DesktopNotification
{
    std::string application;
    std::string title;
    std::string body;
    std::string iconPath;
    NotificationImage image;
    std::vector<NotificationAction> actions;
};
}
