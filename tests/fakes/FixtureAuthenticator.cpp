#include "Authenticator.h"

#include <cstdlib>
#include <string_view>

bool Kohiko::Authenticator::Authenticate(const std::string&, const std::string& input)
{
    // Linked only into the disposable Xvfb test executable.
    const char* fixture = std::getenv("KOHIKO_TEST_LOCK_FIXTURE");
    if (!fixture || std::string_view(fixture) != "1")
        std::abort();
    return input == "fixture";
}
