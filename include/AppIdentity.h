#pragma once

#include "AppIndex.h"

#include <string>
#include <vector>

namespace Kohiko
{

class IconResolver;

struct AppIdentityMatch
{
    const IndexedApp* app = nullptr;
    std::string displayName;
    std::string icon; // resolved absolute path when available, otherwise icon name

    explicit operator bool() const { return !icon.empty() || app != nullptr; }
};

// Pure, application-independent identity resolution layered on top of AppIndex
// and IconResolver. Never executes commands or wrapper scripts; static symlink
// and '#!' exec inspection only.
namespace AppIdentity
{

// Parses a single simple command line (handling quotes, escapes, leading `env`,
// KEY=VALUE assignments, and `flatpak run <app-id>`) and extracts the primary
// executable token (or Flatpak application ID). Returns empty for compound
// shell pipelines/metacharacters (`;`, `&&`, `||`, `|`, backticks, `$(`).
std::string ExtractExecutableToken(const std::string& commandLine, bool* outIsFlatpak = nullptr);

// Given an executable token or path, resolves candidate lowercased basenames
// by following symlinks (realpath) and statically reading at most 4 KiB of '#!'
// wrapper scripts for simple `exec <target>` lines. Never executes anything.
std::vector<std::string> ResolveExecutableCandidates(const std::string& execToken);

// Exact case-insensitive desktop-entry ID match (with or without ".desktop").
AppIdentityMatch MatchDesktopEntry(const std::vector<IndexedApp>& catalog,
                                   const std::string& desktopIdOrFile);

// Strict, unambiguous match of a startup/custom command line against the
// installed desktop catalog (and optionally direct IconResolver exact name
// match if no desktop entry matched). Never guesses via substring matching.
AppIdentityMatch MatchCommand(const std::vector<IndexedApp>& catalog,
                              const std::string& commandLine,
                              IconResolver* fallbackResolver = nullptr);

// Matches a NotificationApp entry (`desktop:<id>`, `name:<name>`, or plain name/id).
AppIdentityMatch MatchNotificationApp(const std::vector<IndexedApp>& catalog,
                                      const std::string& appId,
                                      const std::string& appName,
                                      IconResolver* fallbackResolver = nullptr);

// Matches a Window Rule selector (`app:` / `class:`) against installed desktop
// entries using exact case-insensitive identity fields only.
AppIdentityMatch MatchWindowRuleIdentity(const std::vector<IndexedApp>& catalog,
                                         const std::string& appKey,
                                         const std::string& wmClass);

// Helper returning the best non-empty icon reference from an IndexedApp.
std::string PreferredIcon(const IndexedApp& app);

} // namespace AppIdentity

} // namespace Kohiko
