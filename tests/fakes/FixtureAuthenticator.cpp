#include "Authenticator.h"

#include <cstdlib>
#include <fstream>
#include <string_view>

namespace
{
void RecordCall(const char* kind, const std::string& input)
{
    const char* logPath = std::getenv("KOHIKO_TEST_AUTH_LOG");
    if (!logPath || !*logPath) return;
    std::ofstream out(logPath, std::ios::app);
    out << kind << ":" << (input.empty() ? "empty" : "nonempty") << "\n";
}
} // namespace

bool Kohiko::Authenticator::ShouldBypassFailDelay(AuthPurpose purpose, const std::string& password)
{
    return purpose == AuthPurpose::PasswordlessProbe && password.empty();
}

bool Kohiko::Authenticator::Authenticate(const std::string&, const std::string& input)
{
    // Linked only into the disposable Xvfb test executable.
    const char* fixture = std::getenv("KOHIKO_TEST_LOCK_FIXTURE");
    if (!fixture || std::string_view(fixture) != "1")
        std::abort();
    RecordCall("interactive", input);
    return input == "fixture";
}

bool Kohiko::Authenticator::ProbePasswordless(const std::string&)
{
    const char* fixture = std::getenv("KOHIKO_TEST_LOCK_FIXTURE");
    if (!fixture || std::string_view(fixture) != "1")
        std::abort();
    RecordCall("probe", "");
    return false;
}
