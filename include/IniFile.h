#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace Kohiko
{

// Minimal reader for icon themes and GTK settings. Desktop entries
// use GKeyFile to decode localized keys, lists and backslash escapes.
class IniFile
{
public:

    bool Load(
        const std::filesystem::path& path
    );

    // Empty fallback for a missing group/key.
    std::string Get(
        const std::string& group,
        const std::string& key,
        const std::string& fallback = ""
    ) const;

    bool GetBool(
        const std::string& group,
        const std::string& key,
        bool fallback = false
    ) const;

    // Splits a `Value=a;b;c;` style list on `separator` (default the
    // freedesktop-standard ';'), trimming whitespace and dropping the
    // empty trailing token the standard's mandatory trailing separator
    // would otherwise leave behind.
    std::vector<std::string> GetList(
        const std::string& group,
        const std::string& key,
        char separator = ';'
    ) const;

    bool HasGroup(
        const std::string& group
    ) const;

    // Every group name, in the order it appeared in the file - used
    // to walk all `[36x36/apps]`-style icon-directory sections in an
    // index.theme without knowing their names ahead of time.
    std::vector<std::string> Groups() const;

private:

    struct Entry
    {
        std::string key;
        std::string value;
    };

    struct Group
    {
        std::string name;
        std::vector<Entry> entries;
    };

    std::vector<Group> m_groups;

    const Group* FindGroup(const std::string& name) const;
};

}
