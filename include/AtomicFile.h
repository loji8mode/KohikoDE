#pragma once
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <unistd.h>

namespace Kohiko
{
// Private adjacent temporary file. A short write or failed close must
// never replace the last readable configuration or habit store.
inline bool AtomicWrite(const std::filesystem::path& path, const std::string& data)
{
    namespace fs = std::filesystem;
    std::error_code ec;
    auto target = fs::is_symlink(path, ec) ? fs::canonical(path, ec) : path;
    if (target.empty())
        return false;
    std::string temp = target.string() + ".tmp.XXXXXX";
    int fd = mkstemp(temp.data());
    if (fd < 0)
        return false;
    std::size_t offset = 0;
    while (offset < data.size())
    {
        auto count = write(fd, data.data() + offset, data.size() - offset);
        if (count <= 0)
            break;
        offset += static_cast<std::size_t>(count);
    }
    if (close(fd) == 0 && offset == data.size() && std::rename(temp.c_str(), target.c_str()) == 0)
        return true;
    std::remove(temp.c_str());
    return false;
}
}
