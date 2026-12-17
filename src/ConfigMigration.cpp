#include "ConfigMigration.h"
#include "ConfigSchema.h"
#include "ConfigWriter.h"
#include "ManagementMode.h"

#include <cstdio>
#include <filesystem>

namespace Kohiko
{
bool ConfigMigration::BackupConfig(const std::string& configPath)
{
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!fs::is_regular_file(configPath, ec))
        return false;

    // Keep .bak as the recovery command's latest snapshot, but preserve
    // older backups too (in particular a user's pre-unification file).
    const auto backup = configPath + ".bak";
    auto status = fs::symlink_status(backup, ec);
    if (status.type() != fs::file_type::not_found)
    {
        if (!fs::is_regular_file(status))
            return false;
        for (unsigned i = 1; ; ++i)
        {
            if (fs::copy_file(backup, backup + "." + std::to_string(i), ec))
                break;
            if (ec != std::errc::file_exists)
                return false;
        }
    }
    return fs::copy_file(configPath, backup, fs::copy_options::overwrite_existing, ec);
}

bool ConfigMigration::MigrateIfNeeded(const std::string& path)
{
    ConfigWriter writer;
    if (!writer.Load(path))
        return false;

    const auto mode = ReadMode(writer);
    bool changed = false;
    for (const auto& option : ConfigSchema::All())
    {
        if (writer.Contains(option.key))
            continue;

        writer.SetScalar(option.key, option.key == ModeKey ? ModeName(mode) : option.defaultValue,
                         "# --- Added automatically by Kohiko (config migration - see CHANGELOG.md) ---");
        changed = true;
    }

    if (!changed)
        return false;
    if (BackupConfig(path) && writer.Save())
        return true;

    std::fprintf(stderr, "Kohiko could not back up or migrate %s. Keeping original configuration.\n",
                 path.c_str());
    return false;
}
}
