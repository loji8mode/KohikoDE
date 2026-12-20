#include "Config.h"

#include "Utils.h"

#include <fstream>
#include <cmath>
#include <algorithm>
#include "ManagementMode.h"

namespace Kohiko
{

bool Config::Load(
    const std::string& path)
{
    std::ifstream file(path);

    if (!file.is_open())
        return false;

    m_entries.clear();

    std::string line;

    while (std::getline(file, line))
    {
        line = Utils::Trim(line);

        if (line.empty() || line[0] == '#')
            continue;

        auto pos = line.find('=');

        if (pos == std::string::npos)
            continue;

        std::string key   = Utils::Trim(line.substr(0, pos));
        std::string value = Utils::Trim(line.substr(pos + 1));

        if (key.empty())
            continue;

        m_entries.emplace_back(std::move(key), std::move(value));
    }

    return !file.bad();
}

bool Config::OnlyModeChanged(const Config& next) const
{
    if (ReadMode(*this) == ReadMode(next))
        return false;

    auto withoutMode = [](const Config& config) {
        auto entries = config.m_entries;
        std::erase_if(entries, [](const auto& item) {
            // The live search switch is applied independently by reloadsearch.
            // It must not turn the next mode switch into a full layout reload.
            return item.first == ModeKey || item.first == LegacyModeKey || item.first == "launcher.file_search";
        });
        return entries;
    };
    return withoutMode(*this) == withoutMode(next);
}

bool Config::ValidInteger(const std::string& key, int value)
{
    if (key == "notifications.timeout_ms") return value >= 0 && value <= 120000;
    if (key == "launcher.width") return value == 0 || (value >= 240 && value <= 16384);
    if (key == "launcher.height") return value == 0 || (value >= 120 && value <= 16384);
    if (key == "workspace.count") return value >= 1 && value <= 64;
    if (key == "general.bar_height") return value >= 1 && value <= 512;
    if (key == "general.border_size") return value >= 0 && value <= 256;
    if (key == "general.inner_gap" || key == "general.outer_gap") return value >= 0 && value <= 4096;
    if (key == "general.min_tile_width" || key == "general.min_tile_height")
        return value >= 1 && value <= 65535;
    if (key == "lockscreen.clock_size") return value >= 24 && value <= 96;
    if (key == "lockscreen.date_size") return value >= 10 && value <= 36;
    if (key == "lockscreen.idle_timeout_minutes") return value >= 0 && value <= 35791;
    if (key == "general.tiling_misbehavior_threshold") return value >= 1;
    return true;
}

std::string Config::GetString(
    const std::string& key,
    const std::string& fallback) const
{
    for (auto it = m_entries.rbegin(); it != m_entries.rend(); ++it)
    {
        if (it->first == key)
            return it->second;
    }

    return fallback;
}

int Config::GetInt(
    const std::string& key,
    int fallback) const
{
    std::string value = GetString(key);

    if (value.empty())
        return fallback;

    try
    {
        std::size_t end;
        int parsed = std::stoi(value, &end);
        return end == value.size() && ValidInteger(key, parsed) ? parsed : fallback;
    }
    catch (...)
    {
        return fallback;
    }
}

float Config::GetFloat(
    const std::string& key,
    float fallback) const
{
    std::string value = GetString(key);

    if (value.empty())
        return fallback;

    try
    {
        std::size_t end;
        float parsed = std::stof(value, &end);
        return end == value.size() && std::isfinite(parsed) ? parsed : fallback;
    }
    catch (...)
    {
        return fallback;
    }
}

bool Config::GetBool(
    const std::string& key,
    bool fallback) const
{
    std::string value = Utils::Lower(GetString(key));

    if (value.empty())
        return fallback;

    if (value == "true" || value == "1" || value == "yes" || value == "on")
        return true;

    if (value == "false" || value == "0" || value == "no" || value == "off")
        return false;

    return fallback;
}

float Config::GetPercent(
    const std::string& key,
    float fallback) const
{
    std::string value = GetString(key);
    return Utils::ParsePercent(value, fallback);
}

std::vector<std::string> Config::GetAll(
    const std::string& key) const
{
    std::vector<std::string> result;

    for (const auto& [entryKey, entryValue] : m_entries)
    {
        if (entryKey == key)
            result.push_back(entryValue);
    }

    return result;
}

bool Config::Contains(
    const std::string& key) const
{
    for (const auto& [entryKey, entryValue] : m_entries)
    {
        if (entryKey == key)
            return true;
    }

    return false;
}

}
