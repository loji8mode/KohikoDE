#include "WallpaperRuleConfig.h"

#include "Utils.h"

namespace Kohiko
{
std::optional<WallpaperOverride> ParseWallpaperOverride(const std::string& line)
{
    const auto separator = line.find(',');
    if (separator == std::string::npos) return {};
    WallpaperOverride result;
    result.target = Utils::Trim(line.substr(0, separator));
    for (const auto& token : Utils::Split(line.substr(separator + 1), ','))
    {
        const auto equal = token.find('=');
        if (equal == std::string::npos)
        {
            result.additional.push_back(token);
            continue;
        }
        const auto key = Utils::Trim(token.substr(0, equal));
        const auto value = Utils::Trim(token.substr(equal + 1));
        if (key == "path" && !value.empty()) result.path = value;
        else if (key == "path_hex" && value.size() % 2 == 0)
        {
            std::string decoded;
            for (std::size_t i = 0; i < value.size(); i += 2)
            {
                auto digit = [](char c) -> int
                {
                    if (c >= '0' && c <= '9') return c - '0';
                    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                    return -1;
                };
                const int high = digit(value[i]), low = digit(value[i + 1]);
                if (high < 0 || low < 0) return {};
                decoded += static_cast<char>(high * 16 + low);
            }
            if (!decoded.empty() && decoded.find('\0') == std::string::npos) result.path = std::move(decoded);
        }
        else if (key == "mode" && !value.empty()) result.mode = value;
        else result.additional.push_back(token);
    }
    if (result.target.empty() || result.path.empty()) return {};
    return result;
}

std::string SerializeWallpaperOverride(const WallpaperOverride& rule)
{
    std::string result = rule.target;
    if (rule.path.find_first_of(",\t\r\n") == std::string::npos && Utils::Trim(rule.path) == rule.path)
        result += ",path=" + rule.path;
    else
    {
        constexpr char hex[] = "0123456789abcdef";
        result += ",path_hex=";
        for (unsigned char byte : rule.path)
        {
            result += hex[byte >> 4];
            result += hex[byte & 15];
        }
    }
    if (!rule.mode.empty()) result += ",mode=" + rule.mode;
    for (const auto& token : rule.additional) result += ',' + token;
    return result;
}
}
