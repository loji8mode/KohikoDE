#pragma once

#include <cstdlib>
#include <string>

namespace Kohiko
{
inline std::string ConfigPath()
{
    if (const char* path = std::getenv("KOHIKO_CONFIG_PATH"); path && *path)
        return path;
    const char* home = std::getenv("HOME");
    return (home ? std::string(home) : std::string(".")) + "/.config/kohiko/kohiko.conf";
}
}
