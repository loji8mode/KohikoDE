#pragma once
#include <string>

namespace Kohiko
{
class ConfigMigration
{
public:
    // An absent file stays absent. Preserve unrecognised and repeated
    // lines, adding missing schema settings only after a successful backup.
    static bool MigrateIfNeeded(const std::string& configPath);
    static bool BackupConfig(const std::string& configPath);
};
}
