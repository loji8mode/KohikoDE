#include "AppIdentity.h"

#include "IconResolver.h"
#include "Utils.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fcntl.h>
#include <filesystem>
#include <limits.h>
#include <sstream>
#include <sys/stat.h>
#include <unistd.h>

namespace Kohiko::AppIdentity
{
namespace
{
namespace fs = std::filesystem;

constexpr std::size_t kMaxWrapperBytes = 4096;
constexpr int kMaxWrapperHops = 4;

std::string StripDesktopSuffix(std::string s)
{
    constexpr std::string_view suffix = ".desktop";
    if (s.size() > suffix.size() &&
        Utils::Lower(s.substr(s.size() - suffix.size())) == suffix)
    {
        s.resize(s.size() - suffix.size());
    }
    return s;
}

std::string BaseName(const std::string& pathOrName)
{
    if (pathOrName.empty()) return {};
    auto slash = pathOrName.find_last_of('/');
    std::string base = slash == std::string::npos ? pathOrName : pathOrName.substr(slash + 1);
    return base;
}

std::string StripKnownIconExt(std::string name)
{
    for (std::string_view ext : {".png", ".svg", ".svgz", ".xpm"})
    {
        if (name.size() > ext.size() &&
            Utils::Lower(name.substr(name.size() - ext.size())) == ext)
        {
            name.resize(name.size() - ext.size());
            break;
        }
    }
    return name;
}

bool IsEnvAssignment(const std::string& token)
{
    auto eq = token.find('=');
    if (eq == std::string::npos || eq == 0) return false;
    if (!(std::isalpha(static_cast<unsigned char>(token[0])) || token[0] == '_'))
        return false;
    for (std::size_t i = 1; i < eq; ++i)
    {
        unsigned char c = static_cast<unsigned char>(token[i]);
        if (!(std::isalnum(c) || c == '_')) return false;
    }
    return true;
}

bool HasShellMetacharacters(const std::string& raw)
{
    bool inSingle = false;
    bool inDouble = false;
    bool escaped = false;
    for (std::size_t i = 0; i < raw.size(); ++i)
    {
        char c = raw[i];
        if (escaped) { escaped = false; continue; }
        if (!inSingle && c == '\\') { escaped = true; continue; }
        if (!inDouble && c == '\'') { inSingle = !inSingle; continue; }
        if (!inSingle && c == '"') { inDouble = !inDouble; continue; }
        if (inSingle) continue;
        if (c == '`' || c == '\n' || c == '\r') return true;
        if (c == '$' && i + 1 < raw.size() && raw[i + 1] == '(') return true;
        if (!inDouble && (c == ';' || c == '|' || c == '&' || c == '<' || c == '>'))
            return true;
    }
    return inSingle || inDouble;
}

std::vector<std::string> TokenizeSimple(const std::string& raw)
{
    std::vector<std::string> tokens;
    std::string cur;
    bool inToken = false;
    bool inSingle = false;
    bool inDouble = false;
    bool escaped = false;

    for (std::size_t i = 0; i < raw.size(); ++i)
    {
        char c = raw[i];
        if (escaped)
        {
            cur.push_back(c);
            inToken = true;
            escaped = false;
            continue;
        }
        if (!inSingle && c == '\\')
        {
            escaped = true;
            inToken = true;
            continue;
        }
        if (!inDouble && c == '\'')
        {
            inSingle = !inSingle;
            inToken = true;
            continue;
        }
        if (!inSingle && c == '"')
        {
            inDouble = !inDouble;
            inToken = true;
            continue;
        }
        if (!inSingle && !inDouble && std::isspace(static_cast<unsigned char>(c)))
        {
            if (inToken)
            {
                tokens.push_back(std::move(cur));
                cur.clear();
                inToken = false;
            }
            continue;
        }
        cur.push_back(c);
        inToken = true;
    }
    if (inToken) tokens.push_back(std::move(cur));
    return tokens;
}

void AddUniqueLower(std::vector<std::string>& out, const std::string& value)
{
    std::string low = Utils::Lower(Utils::Trim(value));
    if (low.empty()) return;
    if (std::find(out.begin(), out.end(), low) == out.end())
        out.push_back(std::move(low));
}

bool IsRegularExecutable(const std::string& path)
{
    struct stat st{};
    if (::stat(path.c_str(), &st) != 0) return false;
    if (!S_ISREG(st.st_mode)) return false;
    return ::access(path.c_str(), X_OK) == 0;
}

std::string FindInPath(const std::string& token)
{
    if (token.empty()) return {};
    if (token.find('/') != std::string::npos)
    {
        return IsRegularExecutable(token) ? token : std::string{};
    }
    const char* pathEnv = std::getenv("PATH");
    if (!pathEnv || !*pathEnv) return {};
    std::istringstream iss(pathEnv);
    std::string dir;
    while (std::getline(iss, dir, ':'))
    {
        if (dir.empty()) continue;
        std::string candidate = dir;
        if (candidate.back() != '/') candidate += '/';
        candidate += token;
        if (IsRegularExecutable(candidate)) return candidate;
    }
    return {};
}

std::string CanonicalPath(const std::string& path)
{
    char buf[PATH_MAX];
    if (::realpath(path.c_str(), buf))
        return std::string(buf);
    return path;
}

// Statically resolves simple `$(dirname -- "$0")/name`, `$(dirname "$0")/name`,
// `${0%/*}/name`, and `$DIR/name` patterns relative to the wrapper script directory.
std::string ExpandScriptDirPrefix(std::string target, const fs::path& scriptDir)
{
    const std::string dirStr = scriptDir.string();
    const std::vector<std::string> prefixes = {
        "$(dirname -- \"$0\")",
        "$(dirname \"$0\")",
        "$(dirname $0)",
        "$(dirname -- $0)",
        "${0%/*}",
        "${SCRIPT_DIR}",
        "$SCRIPT_DIR",
        "${DIR}",
        "$DIR",
        "${HERE}",
        "$HERE",
    };
    for (const auto& p : prefixes)
    {
        if (target.starts_with(p))
        {
            target = dirStr + target.substr(p.size());
            break;
        }
    }
    return target;
}

// Tokenize a single wrapper `exec` line allowing safe `$(dirname ...)` syntax
// inside quotes while rejecting unrelated command substitutions.
std::vector<std::string> TokenizeExecLine(const std::string& line)
{
    std::vector<std::string> tokens;
    std::string cur;
    bool inToken = false;
    bool inSingle = false;
    bool inDouble = false;
    bool escaped = false;
    int parenDepth = 0;

    for (std::size_t i = 0; i < line.size(); ++i)
    {
        char c = line[i];
        if (escaped)
        {
            cur.push_back(c);
            inToken = true;
            escaped = false;
            continue;
        }
        if (!inSingle && c == '\\')
        {
            escaped = true;
            inToken = true;
            continue;
        }
        if (!inSingle && c == '$' && i + 1 < line.size() && line[i + 1] == '(')
        {
            ++parenDepth;
            cur += "$(";
            ++i;
            inToken = true;
            continue;
        }
        if (parenDepth > 0)
        {
            if (c == '(') ++parenDepth;
            else if (c == ')') --parenDepth;
            cur.push_back(c);
            inToken = true;
            continue;
        }
        if (!inDouble && c == '\'')
        {
            inSingle = !inSingle;
            inToken = true;
            continue;
        }
        if (!inSingle && c == '"')
        {
            inDouble = !inDouble;
            inToken = true;
            continue;
        }
        if (!inSingle && !inDouble && std::isspace(static_cast<unsigned char>(c)))
        {
            if (inToken)
            {
                tokens.push_back(std::move(cur));
                cur.clear();
                inToken = false;
            }
            continue;
        }
        if (!inSingle && !inDouble && (c == ';' || c == '|' || c == '&' || c == '`'))
            break;
        cur.push_back(c);
        inToken = true;
    }
    if (inToken) tokens.push_back(std::move(cur));
    return tokens;
}

std::string ExtractWrapperExecTarget(const std::string& canonicalScriptPath)
{
    int fd = ::open(canonicalScriptPath.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return {};
    struct stat st{};
    if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode))
    {
        ::close(fd);
        return {};
    }

    std::string content;
    content.resize(kMaxWrapperBytes);
    std::size_t total = 0;
    while (total < kMaxWrapperBytes)
    {
        ssize_t n = ::read(fd, content.data() + total, kMaxWrapperBytes - total);
        if (n <= 0) break;
        total += static_cast<std::size_t>(n);
    }
    ::close(fd);
    content.resize(total);

    // Must be a small text shebang script (no NUL bytes, starts with "#!").
    if (content.size() < 3 || content[0] != '#' || content[1] != '!')
        return {};
    if (content.find('\0') != std::string::npos)
        return {};

    // Restrict to shell wrappers so we don't accidentally parse python/perl scripts.
    std::size_t firstNl = content.find('\n');
    std::string shebang = Utils::Lower(content.substr(0, firstNl == std::string::npos ? content.size() : firstNl));
    if (shebang.find("sh") == std::string::npos)
        return {};

    fs::path scriptDir = fs::path(canonicalScriptPath).parent_path();
    std::istringstream iss(content);
    std::string line;
    std::string lastTarget;
    while (std::getline(iss, line))
    {
        std::string trimmed = Utils::Trim(line);
        if (trimmed.empty() || trimmed[0] == '#') continue;
        if (!trimmed.starts_with("exec ") && !trimmed.starts_with("exec\t")) continue;

        auto tokens = TokenizeExecLine(trimmed);
        if (tokens.size() < 2 || tokens[0] != "exec") continue;
        std::size_t idx = 1;
        while (idx < tokens.size())
        {
            if (tokens[idx] == "-a" && idx + 2 < tokens.size()) { idx += 2; continue; }
            if (tokens[idx] == "--" || tokens[idx] == "-l" || tokens[idx] == "-c") { ++idx; continue; }
            if (tokens[idx] == "env" || IsEnvAssignment(tokens[idx])) { ++idx; continue; }
            break;
        }
        if (idx >= tokens.size()) continue;
        std::string target = ExpandScriptDirPrefix(tokens[idx], scriptDir);
        // Reject unexpanded shell variables or substitution leftovers.
        if (target.empty() || target.find('$') != std::string::npos || target.find('`') != std::string::npos)
            continue;
        // Skip generic shell re-execs.
        std::string base = Utils::Lower(BaseName(target));
        if (base == "sh" || base == "bash" || base == "dash" || base == "zsh" || base == "env")
            continue;
        lastTarget = std::move(target);
    }
    return lastTarget;
}

AppIdentityMatch MakeMatch(const IndexedApp& app)
{
    return AppIdentityMatch{&app, app.name.empty() ? app.desktopId : app.name, PreferredIcon(app)};
}

} // namespace

std::string PreferredIcon(const IndexedApp& app)
{
    return app.iconPath.empty() ? app.icon : app.iconPath;
}

std::string ExtractExecutableToken(const std::string& commandLine, bool* outIsFlatpak)
{
    if (outIsFlatpak) *outIsFlatpak = false;
    std::string trimmed = Utils::Trim(commandLine);
    if (trimmed.empty() || HasShellMetacharacters(trimmed))
        return {};

    auto tokens = TokenizeSimple(trimmed);
    std::size_t idx = 0;
    while (idx < tokens.size())
    {
        const std::string& tok = tokens[idx];
        if (IsEnvAssignment(tok)) { ++idx; continue; }
        if (tok == "env")
        {
            ++idx;
            while (idx < tokens.size() && (tokens[idx].starts_with("-") || IsEnvAssignment(tokens[idx])))
            {
                if (tokens[idx] == "--") { ++idx; break; }
                ++idx;
            }
            continue;
        }
        if (tok == "exec") { ++idx; continue; }
        break;
    }
    if (idx >= tokens.size()) return {};

    std::string exec = tokens[idx];
    if (Utils::Lower(BaseName(exec)) == "flatpak" && idx + 2 < tokens.size() && tokens[idx + 1] == "run")
    {
        std::size_t appIdx = idx + 2;
        while (appIdx < tokens.size() && tokens[appIdx].starts_with("-"))
            ++appIdx;
        if (appIdx < tokens.size() && !tokens[appIdx].empty())
        {
            if (outIsFlatpak) *outIsFlatpak = true;
            return tokens[appIdx];
        }
    }
    return exec;
}

std::vector<std::string> ResolveExecutableCandidates(const std::string& execToken)
{
    std::vector<std::string> candidates;
    std::string trimmed = Utils::Trim(execToken);
    if (trimmed.empty()) return candidates;

    AddUniqueLower(candidates, BaseName(trimmed));

    std::string current = FindInPath(trimmed);
    for (int hop = 0; hop < kMaxWrapperHops && !current.empty(); ++hop)
    {
        AddUniqueLower(candidates, BaseName(current));
        std::string canonical = CanonicalPath(current);
        AddUniqueLower(candidates, BaseName(canonical));

        std::string wrapped = ExtractWrapperExecTarget(canonical);
        if (wrapped.empty()) break;
        AddUniqueLower(candidates, BaseName(wrapped));
        std::string next = FindInPath(wrapped);
        if (next.empty()) break;
        if (CanonicalPath(next) == canonical) break;
        current = std::move(next);
    }
    return candidates;
}

AppIdentityMatch MatchDesktopEntry(const std::vector<IndexedApp>& catalog,
                                   const std::string& desktopIdOrFile)
{
    std::string raw = Utils::Lower(Utils::Trim(desktopIdOrFile));
    if (raw.empty()) return {};
    // Match verbatim first so reverse-DNS desktop IDs ending in ".desktop"
    // (e.g. "org.telegram.desktop") are never truncated.
    for (const auto& app : catalog)
    {
        if (Utils::Lower(app.desktopId) == raw)
            return MakeMatch(app);
    }
    std::string stripped = Utils::Lower(StripDesktopSuffix(raw));
    if (stripped != raw)
    {
        for (const auto& app : catalog)
        {
            if (Utils::Lower(app.desktopId) == stripped)
                return MakeMatch(app);
        }
    }
    return {};
}

AppIdentityMatch MatchCommand(const std::vector<IndexedApp>& catalog,
                              const std::string& commandLine,
                              IconResolver* fallbackResolver)
{
    bool isFlatpak = false;
    std::string execToken = ExtractExecutableToken(commandLine, &isFlatpak);
    if (execToken.empty()) return {};

    if (isFlatpak)
    {
        if (auto match = MatchDesktopEntry(catalog, execToken))
            return match;
        if (fallbackResolver)
        {
            std::string icon = fallbackResolver->Resolve(execToken);
            if (!icon.empty())
                return AppIdentityMatch{nullptr, execToken, std::move(icon)};
        }
        return {};
    }

    auto candidates = ResolveExecutableCandidates(execToken);
    if (candidates.empty()) return {};

    auto matchBy = [&](auto getter) -> AppIdentityMatch {
        for (const auto& cand : candidates)
        {
            for (const auto& app : catalog)
            {
                std::string field = Utils::Lower(getter(app));
                if (!field.empty() && field == cand)
                    return MakeMatch(app);
            }
        }
        return {};
    };

    // Priority 1: exact case-insensitive desktopId (never truncate reverse-DNS IDs)
    if (auto m = matchBy([](const IndexedApp& a) { return a.desktopId; }))
        return m;

    // Priority 2: exact case-insensitive execBinary (covers symlink + wrapper target)
    if (auto m = matchBy([](const IndexedApp& a) { return BaseName(a.execBinary); }))
        return m;

    // Priority 3: exact case-insensitive StartupWMClass
    if (auto m = matchBy([](const IndexedApp& a) { return a.startupWMClass; }))
        return m;

    // Priority 4: unique exact case-insensitive Icon= basename match
    for (const auto& cand : candidates)
    {
        const IndexedApp* unique = nullptr;
        int count = 0;
        for (const auto& app : catalog)
        {
            std::string iconBase = Utils::Lower(StripKnownIconExt(BaseName(app.icon)));
            if (!iconBase.empty() && iconBase == cand)
            {
                unique = &app;
                ++count;
                if (count > 1) break;
            }
        }
        if (count == 1 && unique)
            return MakeMatch(*unique);
    }

    // Priority 5: direct exact icon resolution fallback (when no desktop entry matched)
    if (fallbackResolver)
    {
        for (const auto& cand : candidates)
        {
            std::string icon = fallbackResolver->Resolve(cand);
            if (!icon.empty())
                return AppIdentityMatch{nullptr, BaseName(execToken), std::move(icon)};
        }
    }
    return {};
}

AppIdentityMatch MatchNotificationApp(const std::vector<IndexedApp>& catalog,
                                      const std::string& appId,
                                      const std::string& appName,
                                      IconResolver* fallbackResolver)
{
    std::string id = Utils::Trim(appId);
    if (id.starts_with("desktop:"))
    {
        if (auto m = MatchDesktopEntry(catalog, id.substr(8)))
            return m;
    }

    std::string cleanName = Utils::Trim(appName);
    if (id.starts_with("name:") && cleanName.empty())
        cleanName = Utils::Trim(id.substr(5));

    std::vector<std::string> keys;
    if (!id.empty() && !id.starts_with("desktop:") && !id.starts_with("name:"))
    {
        AddUniqueLower(keys, id);
        AddUniqueLower(keys, StripDesktopSuffix(id));
    }
    if (id.starts_with("name:"))
        AddUniqueLower(keys, id.substr(5));
    if (!cleanName.empty())
        AddUniqueLower(keys, cleanName);

    for (const auto& key : keys)
    {
        for (const auto& app : catalog)
        {
            if (Utils::Lower(app.desktopId) == key ||
                Utils::Lower(BaseName(app.execBinary)) == key ||
                Utils::Lower(app.startupWMClass) == key ||
                Utils::Lower(app.name) == key ||
                Utils::Lower(app.originalName) == key)
            {
                return MakeMatch(app);
            }
        }
    }

    if (fallbackResolver)
    {
        for (const auto& key : keys)
        {
            if (key.find('/') != std::string::npos || key.find(' ') != std::string::npos)
                continue;
            std::string icon = fallbackResolver->Resolve(key);
            if (!icon.empty())
                return AppIdentityMatch{nullptr, cleanName.empty() ? id : cleanName, std::move(icon)};
        }
    }
    return {};
}

AppIdentityMatch MatchWindowRuleIdentity(const std::vector<IndexedApp>& catalog,
                                         const std::string& appKey,
                                         const std::string& wmClass)
{
    std::vector<std::string> keys;
    AddUniqueLower(keys, appKey);
    AddUniqueLower(keys, StripDesktopSuffix(appKey));
    AddUniqueLower(keys, wmClass);

    for (const auto& key : keys)
    {
        for (const auto& app : catalog)
        {
            if (Utils::Lower(app.startupWMClass) == key ||
                Utils::Lower(app.desktopId) == key ||
                Utils::Lower(BaseName(app.execBinary)) == key ||
                Utils::Lower(app.name) == key)
            {
                return MakeMatch(app);
            }
        }
    }
    return {};
}

} // namespace Kohiko::AppIdentity
