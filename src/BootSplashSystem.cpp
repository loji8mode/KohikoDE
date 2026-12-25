#include "BootSplashSystem.h"
#include "BootSplashTheme.h"

#include "Utils.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <errno.h>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace Kohiko
{
namespace
{
namespace fs = std::filesystem;

std::string ReadText(const fs::path& p)
{
    std::ifstream in(p);
    if (!in) return {};
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

bool WriteTextAtomic(const fs::path& p, const std::string& data, std::uint32_t mode, std::string& err)
{
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    if (ec) { err = "cannot create parent directory for " + p.string(); return false; }
    fs::path tmp = p;
    tmp += ".kohiko-tmp";
    int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, mode);
    if (fd < 0) { err = "cannot write " + p.string() + ": " + std::strerror(errno); return false; }
    std::size_t off = 0;
    while (off < data.size())
    {
        ssize_t w = ::write(fd, data.data() + off, data.size() - off);
        if (w < 0)
        {
            if (errno == EINTR) continue;
            ::close(fd);
            ::unlink(tmp.c_str());
            err = "write failed on " + p.string();
            return false;
        }
        off += static_cast<std::size_t>(w);
    }
    ::fchmod(fd, mode);
    ::fsync(fd);
    ::close(fd);
    fs::rename(tmp, p, ec);
    if (ec)
    {
        ::unlink(tmp.c_str());
        err = "atomic rename failed for " + p.string();
        return false;
    }
    return true;
}

std::string Timestamp()
{
    std::time_t now = std::time(nullptr);
    std::tm tm{};
    gmtime_r(&now, &tm);
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y%m%dT%H%M%SZ", &tm);
    return buf;
}

fs::path ResolveRootPath(const fs::path& root, const char* absPath)
{
    std::string rel = absPath;
    if (!rel.empty() && rel[0] == '/') rel.erase(0, 1);
    return (root.empty() || root == "/") ? fs::path(absPath) : (root / rel);
}

std::map<std::string, std::string> ReadState(const fs::path& statePath)
{
    std::map<std::string, std::string> kv;
    std::istringstream iss(ReadText(statePath));
    std::string line;
    while (std::getline(iss, line))
    {
        auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        kv[Utils::Trim(line.substr(0, eq))] = Utils::Trim(line.substr(eq + 1));
    }
    return kv;
}

std::vector<std::string> SplitCsv(const std::string& s)
{
    std::vector<std::string> out;
    std::istringstream iss(s);
    std::string tok;
    while (std::getline(iss, tok, ','))
    {
        tok = Utils::Trim(tok);
        if (!tok.empty()) out.push_back(tok);
    }
    return out;
}

std::string JoinCsv(const std::vector<std::string>& v)
{
    std::string out;
    for (std::size_t i = 0; i < v.size(); ++i)
    {
        if (i) out += ',';
        out += v[i];
    }
    return out;
}

std::string FindTool(const BootSplashOptions& opts, const std::string& name)
{
    std::error_code ec;
    if (!opts.mockBinDir.empty() && ::geteuid() != 0)
    {
        fs::path cand = opts.mockBinDir / name;
        if (fs::is_regular_file(cand, ec)) return cand.string();
        return {};
    }
    for (const char* dir : {"/usr/bin", "/usr/sbin", "/bin", "/sbin"})
    {
        fs::path cand = fs::path(dir) / name;
        if (fs::is_regular_file(cand, ec)) return cand.string();
    }
    return {};
}

bool ExecTool(const std::vector<std::string>& args, std::string& outOutput, int& outCode)
{
    int pipeFd[2];
    if (::pipe(pipeFd) != 0) return false;
    pid_t pid = ::fork();
    if (pid < 0) { ::close(pipeFd[0]); ::close(pipeFd[1]); return false; }
    if (pid == 0)
    {
        ::close(pipeFd[0]);
        ::dup2(pipeFd[1], STDOUT_FILENO);
        ::dup2(pipeFd[1], STDERR_FILENO);
        ::close(pipeFd[1]);
        std::vector<char*> argv;
        for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(nullptr);
        ::execv(argv[0], argv.data());
        ::_exit(127);
    }
    ::close(pipeFd[1]);
    outOutput.clear();
    char buf[4096];
    while (true)
    {
        ssize_t n = ::read(pipeFd[0], buf, sizeof(buf));
        if (n < 0) { if (errno == EINTR) continue; break; }
        if (n == 0) break;
        if (outOutput.size() < 256 * 1024)
            outOutput.append(buf, static_cast<std::size_t>(n));
    }
    ::close(pipeFd[0]);
    int status = 0;
    while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    outCode = WIFEXITED(status) ? WEXITSTATUS(status) : 128;
    return true;
}

struct BackupEntry
{
    fs::path target;
    fs::path saved;
    bool existed = false;
    std::uint32_t mode = 0644;
};

struct TransactionBackup
{
    fs::path dir;
    std::vector<BackupEntry> entries;
    fs::path themeTarget;
    fs::path themeSaved;
    bool themeExisted = false;

    bool CaptureFile(const fs::path& target, std::string& err)
    {
        for (const auto& e : entries)
            if (e.target == target) return true;
        std::error_code ec;
        fs::create_directories(dir, ec);
        BackupEntry be;
        be.target = target;
        struct stat st{};
        if (::lstat(target.c_str(), &st) == 0 && S_ISREG(st.st_mode))
        {
            be.existed = true;
            be.mode = static_cast<std::uint32_t>(st.st_mode & 0777);
            std::string flat = std::to_string(entries.size()) + ".bak";
            be.saved = dir / flat;
            if (!BootSplashThemeEngine::CopyFileNoFollow(target, be.saved, 0600, err))
                return false;
        }
        entries.push_back(std::move(be));
        return true;
    }

    bool WriteManifest(std::string& err) const
    {
        std::ostringstream oss;
        for (const auto& e : entries)
            oss << (e.existed ? "1" : "0") << '\t' << std::oct << e.mode << std::dec << '\t'
                << e.saved.string() << '\t' << e.target.string() << '\n';
        return WriteTextAtomic(dir / "manifest.tsv", oss.str(), 0600, err);
    }

    bool RestoreAll(std::string& err) const
    {
        bool ok = true;
        std::error_code ec;
        for (const auto& e : entries)
        {
            if (e.existed)
            {
                if (!BootSplashThemeEngine::CopyFileNoFollow(e.saved, e.target, e.mode, err))
                    ok = false;
            }
            else
            {
                fs::remove(e.target, ec);
            }
        }
        if (!themeTarget.empty())
        {
            fs::remove_all(themeTarget, ec);
            if (themeExisted && fs::exists(themeSaved, ec))
                fs::rename(themeSaved, themeTarget, ec);
        }
        return ok;
    }
};

bool RestoreFromBackupDir(const fs::path& backupDir, std::string& outMessage)
{
    std::string manifest = ReadText(backupDir / "manifest.tsv");
    if (manifest.empty())
    {
        outMessage = "no backup manifest found at " + backupDir.string();
        return false;
    }
    std::istringstream iss(manifest);
    std::string line;
    bool ok = true;
    std::string lastErr;
    while (std::getline(iss, line))
    {
        if (line.empty()) continue;
        std::istringstream ls(line);
        std::string existed, modeStr, saved, target;
        if (!std::getline(ls, existed, '\t') || !std::getline(ls, modeStr, '\t') ||
            !std::getline(ls, saved, '\t') || !std::getline(ls, target))
            continue;
        std::uint32_t mode = 0644;
        try { mode = static_cast<std::uint32_t>(std::stoul(modeStr, nullptr, 8)); } catch (...) {}
        if (existed == "1")
        {
            if (!BootSplashThemeEngine::CopyFileNoFollow(saved, target, mode, lastErr))
                ok = false;
        }
        else
        {
            std::error_code ec;
            fs::remove(target, ec);
        }
    }
    if (!ok)
        outMessage = "rollback partially failed: " + lastErr;
    else
        outMessage = "restored boot splash configuration from " + backupDir.string();
    return ok;
}

std::vector<fs::path> SystemdBootEntries(const fs::path& root)
{
    std::vector<fs::path> out;
    std::error_code ec;
    for (const char* base : {"/boot/loader/entries", "/efi/loader/entries"})
    {
        fs::path dir = ResolveRootPath(root, base);
        if (!fs::is_directory(dir, ec)) continue;
        for (const auto& e : fs::directory_iterator(dir, ec))
            if (e.is_regular_file(ec) && e.path().extension() == ".conf")
                out.push_back(e.path());
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::string WriteStateContent(
    bool enabled,
    bool userDisabled,
    const std::string& themeId,
    const std::string& themeName,
    bool addedMkinitcpio,
    const std::vector<std::string>& addedKernelTokens)
{
    std::ostringstream oss;
    oss << "enabled=" << (enabled ? "true" : "false") << "\n"
        << "user_disabled=" << (userDisabled ? "true" : "false") << "\n"
        << "theme_id=" << themeId << "\n"
        << "theme_name=" << themeName << "\n"
        << "added_mkinitcpio_hook=" << (addedMkinitcpio ? "true" : "false") << "\n"
        << "added_kernel_tokens=" << JoinCsv(addedKernelTokens) << "\n";
    return oss.str();
}

} // namespace

fs::path BootSplashSystem::FindHelperPath()
{
    std::error_code ec;
    fs::path exe = fs::read_symlink("/proc/self/exe", ec).parent_path();
    const std::vector<fs::path> candidates = {
        exe / "kohiko-bootsplash-helper",
        exe.parent_path() / "lib/kohiko/kohiko-bootsplash-helper",
        exe.parent_path() / "libexec/kohiko/kohiko-bootsplash-helper",
        "/usr/lib/kohiko/kohiko-bootsplash-helper",
        "/usr/local/libexec/kohiko/kohiko-bootsplash-helper",
        "/usr/libexec/kohiko/kohiko-bootsplash-helper",
    };
    for (const auto& c : candidates)
        if (!c.empty() && fs::is_regular_file(c, ec))
            return c;
    return {};
}

BootSplashStatus BootSplashSystem::Probe(const fs::path& root)
{
    BootSplashStatus st;
    std::error_code ec;
    st.helperPath = FindHelperPath();

    st.plymouthAvailable =
        fs::is_regular_file(ResolveRootPath(root, "/usr/bin/plymouth"), ec) ||
        fs::is_regular_file(ResolveRootPath(root, "/usr/bin/plymouthd"), ec) ||
        fs::is_regular_file(ResolveRootPath(root, "/usr/sbin/plymouthd"), ec);
    st.plymouthScriptPlugin =
        fs::is_regular_file(ResolveRootPath(root, "/usr/lib/plymouth/script.so"), ec) ||
        fs::is_regular_file(ResolveRootPath(root, "/usr/lib64/plymouth/script.so"), ec) ||
        fs::is_regular_file(ResolveRootPath(root, "/usr/lib/x86_64-linux-gnu/plymouth/script.so"), ec);

    // Bootloader detection
    auto entries = SystemdBootEntries(root);
    if (!entries.empty())
        st.bootloader = "systemd-boot";
    else if (fs::is_regular_file(ResolveRootPath(root, "/etc/default/grub"), ec) &&
             fs::is_regular_file(ResolveRootPath(root, "/usr/bin/grub-mkconfig"), ec))
        st.bootloader = "grub";
    else
        st.bootloader = "unsupported";

    // Initramfs detection
    fs::path mkinitConf = ResolveRootPath(root, "/etc/mkinitcpio.conf");
    if (fs::is_regular_file(mkinitConf, ec) &&
        fs::is_regular_file(ResolveRootPath(root, "/usr/bin/mkinitcpio"), ec))
    {
        st.initramfs = "mkinitcpio";
        std::string txt = ReadText(mkinitConf);
        std::istringstream iss(txt);
        std::string line;
        while (std::getline(iss, line))
        {
            std::string tr = Utils::Trim(line);
            if (tr.starts_with("HOOKS=("))
            {
                auto toks = Utils::SplitWhitespace(tr.substr(7, tr.find(')') == std::string::npos ? std::string::npos : tr.find(')') - 7));
                for (const auto& t : toks)
                {
                    if (t == "systemd") st.mkinitcpioUsesSystemd = true;
                    if (t == "kms") st.mkinitcpioHasKms = true;
                }
            }
        }
    }
    else if (fs::is_directory(ResolveRootPath(root, "/etc/dracut.conf.d"), ec) &&
             fs::is_regular_file(ResolveRootPath(root, "/usr/bin/dracut"), ec))
    {
        st.initramfs = "dracut";
    }
    else
    {
        st.initramfs = "unsupported";
    }

    st.hasDisplayManager = fs::is_symlink(ResolveRootPath(root, "/etc/systemd/system/display-manager.service"), ec);
    fs::path gettyDir = ResolveRootPath(root, "/etc/systemd/system/getty@tty1.service.d");
    if (fs::is_directory(gettyDir, ec))
    {
        for (const auto& e : fs::directory_iterator(gettyDir, ec))
        {
            if (e.path().extension() == ".conf" &&
                ReadText(e.path()).find("--autologin") != std::string::npos)
                st.hasConsoleAutologin = true;
        }
    }

    const fs::path statePath = ResolveRootPath(root, "/var/lib/kohiko/boot-splash-state.conf");
    st.stateFileExists = fs::is_regular_file(statePath, ec);
    auto state = ReadState(statePath);
    st.enabled = state["enabled"] == "true";
    st.userDisabled = state["user_disabled"] == "true";
    st.activeThemeId = state["theme_id"];
    st.activeThemeName = state["theme_name"];
    if (st.activeThemeId.empty())
    {
        std::string ply = ReadText(ResolveRootPath(root, "/etc/plymouth/plymouthd.conf"));
        if (ply.find("Theme=kohiko-active") != std::string::npos)
        {
            st.enabled = true;
            st.activeThemeId = "kohiko";
        }
    }

    if (!st.plymouthAvailable)
        st.reason = "Plymouth is not installed.";
    else if (!st.plymouthScriptPlugin)
        st.reason = "Plymouth script plugin (script.so) is missing.";
    else if (st.bootloader == "unsupported")
        st.reason = "Unsupported bootloader (requires systemd-boot or GRUB).";
    else if (st.initramfs == "unsupported")
        st.reason = "Unsupported initramfs generator (requires mkinitcpio or dracut).";
    else
        st.supported = true;

    return st;
}

bool BootSplashSystem::PatchMkinitcpioHooks(
    const std::string& content,
    bool enable,
    bool removeOnDisable,
    std::string& outContent,
    bool& outChanged,
    bool& outAddedPlymouth,
    std::string& outError)
{
    outChanged = false;
    outAddedPlymouth = false;
    std::istringstream iss(content);
    std::ostringstream oss;
    std::string line;
    bool foundHooks = false;

    while (std::getline(iss, line))
    {
        std::string trimmed = Utils::Trim(line);
        if (!trimmed.empty() && trimmed[0] != '#' && trimmed.starts_with("HOOKS=("))
        {
            std::size_t close = line.find(')');
            std::size_t open = line.find('(');
            if (close == std::string::npos || open == std::string::npos || close <= open)
            {
                outError = "malformed HOOKS=(...) line in mkinitcpio.conf";
                return false;
            }
            foundHooks = true;
            auto hooks = Utils::SplitWhitespace(line.substr(open + 1, close - open - 1));
            auto hasPlymouth = std::find(hooks.begin(), hooks.end(), "plymouth") != hooks.end();
            if (enable)
            {
                if (!hasPlymouth)
                {
                    auto it = std::find(hooks.begin(), hooks.end(), "systemd");
                    if (it == hooks.end()) it = std::find(hooks.begin(), hooks.end(), "udev");
                    if (it != hooks.end()) hooks.insert(it + 1, "plymouth");
                    else hooks.insert(hooks.begin(), "plymouth");
                    outChanged = true;
                    outAddedPlymouth = true;
                }
            }
            else if (removeOnDisable && hasPlymouth)
            {
                std::erase(hooks, "plymouth");
                outChanged = true;
            }
            std::string rebuilt = line.substr(0, open + 1);
            for (std::size_t i = 0; i < hooks.size(); ++i)
            {
                if (i) rebuilt += ' ';
                rebuilt += hooks[i];
            }
            rebuilt += line.substr(close);
            oss << rebuilt << '\n';
        }
        else
        {
            oss << line << '\n';
        }
    }
    if (!foundHooks)
    {
        outError = "no active HOOKS=(...) line found in mkinitcpio.conf";
        return false;
    }
    outContent = oss.str();
    return true;
}

bool BootSplashSystem::PatchKernelOptions(
    const std::string& optionsLine,
    bool enable,
    const std::vector<std::string>& previouslyAdded,
    std::string& outLine,
    std::vector<std::string>& outAddedTokens)
{
    auto tokens = Utils::SplitWhitespace(optionsLine);
    outAddedTokens = previouslyAdded;
    auto hasTok = [&](const std::string& t) {
        return std::find(tokens.begin(), tokens.end(), t) != tokens.end();
    };
    auto recordAdded = [&](const std::string& t) {
        if (std::find(outAddedTokens.begin(), outAddedTokens.end(), t) == outAddedTokens.end())
            outAddedTokens.push_back(t);
    };

    bool changed = false;
    if (enable)
    {
        for (const char* need : {"quiet", "splash"})
        {
            if (!hasTok(need))
            {
                tokens.emplace_back(need);
                recordAdded(need);
                changed = true;
            }
        }
    }
    else
    {
        if (hasTok("splash"))
        {
            std::erase(tokens, std::string("splash"));
            changed = true;
        }
        for (const auto& t : previouslyAdded)
        {
            if (hasTok(t))
            {
                std::erase(tokens, t);
                changed = true;
            }
        }
        outAddedTokens.clear();
    }

    outLine.clear();
    for (std::size_t i = 0; i < tokens.size(); ++i)
    {
        if (i) outLine += ' ';
        outLine += tokens[i];
    }
    return changed;
}

bool BootSplashSystem::PatchGrubDefault(
    const std::string& content,
    bool enable,
    const std::vector<std::string>& previouslyAdded,
    std::string& outContent,
    std::vector<std::string>& outAddedTokens,
    bool& outChanged)
{
    outChanged = false;
    outAddedTokens = previouslyAdded;
    std::istringstream iss(content);
    std::ostringstream oss;
    std::string line;
    bool found = false;
    while (std::getline(iss, line))
    {
        std::string trimmed = Utils::Trim(line);
        if (!trimmed.empty() && trimmed[0] != '#' && trimmed.starts_with("GRUB_CMDLINE_LINUX_DEFAULT="))
        {
            found = true;
            std::size_t eq = line.find('=');
            std::string raw = Utils::Trim(line.substr(eq + 1));
            char quote = '"';
            if (raw.size() >= 2 && (raw.front() == '"' || raw.front() == '\'') && raw.back() == raw.front())
            {
                quote = raw.front();
                raw = raw.substr(1, raw.size() - 2);
            }
            std::string patched;
            if (PatchKernelOptions(raw, enable, outAddedTokens, patched, outAddedTokens))
                outChanged = true;
            oss << line.substr(0, eq + 1) << quote << patched << quote << '\n';
        }
        else
        {
            oss << line << '\n';
        }
    }
    if (!found && enable)
    {
        std::string patched;
        PatchKernelOptions("", true, outAddedTokens, patched, outAddedTokens);
        oss << "GRUB_CMDLINE_LINUX_DEFAULT=\"" << patched << "\"\n";
        outChanged = true;
    }
    outContent = oss.str();
    return true;
}

bool BootSplashSystem::Apply(const BootSplashOptions& opts, std::string& outMessage)
{
    const fs::path root = opts.root.empty() ? fs::path("/") : opts.root;
    if (::geteuid() == 0 && root != "/")
    {
        outMessage = "refusing custom --root while running privileged";
        return false;
    }
    auto st = Probe(root);
    if (!st.supported)
    {
        outMessage = st.reason.empty() ? "unsupported boot configuration" : st.reason;
        return false;
    }

    BootSplashTheme theme;
    if (!BootSplashThemeEngine::LoadAndValidate(opts.themeDir, opts.themeId == "kohiko", theme, outMessage))
        return false;

    const fs::path themesDir = ResolveRootPath(root, "/usr/share/plymouth/themes");
    const fs::path activeThemeDir = themesDir / "kohiko-active";
    const fs::path stagingThemeDir = themesDir / "kohiko-active.staging";
    const fs::path prevThemeDir = themesDir / "kohiko-active.prev";
    const fs::path plymouthConf = ResolveRootPath(root, "/etc/plymouth/plymouthd.conf");
    const fs::path statePath = ResolveRootPath(root, "/var/lib/kohiko/boot-splash-state.conf");
    const fs::path backupRoot = ResolveRootPath(root, "/var/lib/kohiko/boot-splash-backup");
    const fs::path backupDir = backupRoot / Timestamp();

    TransactionBackup backup;
    backup.dir = backupDir;
    backup.themeTarget = activeThemeDir;
    backup.themeSaved = prevThemeDir;

    std::error_code ec;
    fs::create_directories(themesDir, ec);
    fs::remove_all(stagingThemeDir, ec);
    if (!BootSplashThemeEngine::GeneratePlymouthTheme(theme, stagingThemeDir, "kohiko-active", outMessage))
    {
        fs::remove_all(stagingThemeDir, ec);
        return false;
    }

    auto prevState = ReadState(statePath);
    bool addedMkinit = prevState["added_mkinitcpio_hook"] == "true";
    auto addedTokens = SplitCsv(prevState["added_kernel_tokens"]);

    if (!backup.CaptureFile(plymouthConf, outMessage) ||
        !backup.CaptureFile(statePath, outMessage))
        return false;

    // Backup initramfs and bootloader configs before mutating anything.
    fs::path mkinitConf = ResolveRootPath(root, "/etc/mkinitcpio.conf");
    fs::path dracutDropIn = ResolveRootPath(root, "/etc/dracut.conf.d/60-kohiko-bootsplash.conf");
    fs::path grubDefault = ResolveRootPath(root, "/etc/default/grub");
    fs::path gettyHandoff = ResolveRootPath(root, "/etc/systemd/system/getty@tty1.service.d/61-kohiko-plymouth-handoff.conf");
    std::vector<fs::path> sdbEntries;

    if (st.initramfs == "mkinitcpio" && !backup.CaptureFile(mkinitConf, outMessage)) return false;
    if (st.initramfs == "dracut" && !backup.CaptureFile(dracutDropIn, outMessage)) return false;
    if (st.bootloader == "systemd-boot")
    {
        sdbEntries = SystemdBootEntries(root);
        for (const auto& e : sdbEntries)
            if (!backup.CaptureFile(e, outMessage)) return false;
    }
    else if (st.bootloader == "grub" && !backup.CaptureFile(grubDefault, outMessage))
    {
        return false;
    }
    if (!st.hasDisplayManager && st.hasConsoleAutologin && !backup.CaptureFile(gettyHandoff, outMessage))
        return false;

    if (!backup.WriteManifest(outMessage))
        return false;

    if (opts.dryRun)
    {
        fs::remove_all(stagingThemeDir, ec);
        outMessage = "dry-run validation succeeded for theme " + theme.id;
        return true;
    }

    // Swap staged theme into place atomically.
    if (fs::exists(activeThemeDir, ec))
    {
        fs::remove_all(prevThemeDir, ec);
        fs::rename(activeThemeDir, prevThemeDir, ec);
        if (ec) { fs::remove_all(stagingThemeDir, ec); outMessage = "failed to stage active theme"; return false; }
        backup.themeExisted = true;
    }
    fs::rename(stagingThemeDir, activeThemeDir, ec);
    if (ec)
    {
        if (backup.themeExisted) fs::rename(prevThemeDir, activeThemeDir, ec);
        outMessage = "failed to activate Plymouth theme";
        return false;
    }

    auto failAndRollback = [&](const std::string& reason) -> bool {
        std::string rbErr;
        backup.RestoreAll(rbErr);
        outMessage = reason + " (rolled back previous boot configuration)";
        return false;
    };

    // Update plymouthd.conf
    std::string plyCfg =
        "# Managed by KohikoDE Boot Splash (do not execute user scripts)\n"
        "[Daemon]\n"
        "Theme=kohiko-active\n"
        "ShowDelay=0\n";
    if (!WriteTextAtomic(plymouthConf, plyCfg, 0644, outMessage))
        return failAndRollback(outMessage);

    // Update initramfs configuration
    if (st.initramfs == "mkinitcpio")
    {
        std::string orig = ReadText(mkinitConf);
        std::string patched;
        bool changed = false, addedNow = false;
        if (!PatchMkinitcpioHooks(orig, true, false, patched, changed, addedNow, outMessage))
            return failAndRollback(outMessage);
        if (addedNow) addedMkinit = true;
        if (changed && !WriteTextAtomic(mkinitConf, patched, 0644, outMessage))
            return failAndRollback(outMessage);
    }
    else if (st.initramfs == "dracut")
    {
        std::string drop = "# Managed by KohikoDE Boot Splash\nadd_dracutmodules+=\" plymouth \"\n";
        if (!WriteTextAtomic(dracutDropIn, drop, 0644, outMessage))
            return failAndRollback(outMessage);
    }

    // Regenerate initramfs FIRST; abort & rollback before touching bootloader if this fails.
    std::string cmdOut;
    int rc = 0;
    if (st.initramfs == "mkinitcpio")
    {
        std::string tool = FindTool(opts, "mkinitcpio");
        if (tool.empty()) return failAndRollback("mkinitcpio executable not found");
        if (!ExecTool({tool, "-P"}, cmdOut, rc) || rc != 0)
            return failAndRollback("mkinitcpio -P failed: " + Utils::Trim(cmdOut));
    }
    else if (st.initramfs == "dracut")
    {
        std::string tool = FindTool(opts, "dracut");
        if (tool.empty()) return failAndRollback("dracut executable not found");
        if (!ExecTool({tool, "--regenerate-all", "--force"}, cmdOut, rc) || rc != 0)
            return failAndRollback("dracut failed: " + Utils::Trim(cmdOut));
    }

    // Update bootloader kernel cmdline ONLY after initramfs succeeded.
    if (st.bootloader == "systemd-boot")
    {
        for (const auto& entry : sdbEntries)
        {
            std::string orig = ReadText(entry);
            std::istringstream iss(orig);
            std::ostringstream oss;
            std::string line;
            bool changed = false;
            while (std::getline(iss, line))
            {
                std::string tr = Utils::Trim(line);
                if (tr.starts_with("options "))
                {
                    std::string rest = line.substr(line.find("options ") + 8);
                    std::string patched;
                    if (PatchKernelOptions(rest, true, addedTokens, patched, addedTokens))
                        changed = true;
                    oss << "options " << patched << '\n';
                }
                else
                {
                    oss << line << '\n';
                }
            }
            if (changed && !WriteTextAtomic(entry, oss.str(), 0644, outMessage))
                return failAndRollback(outMessage);
        }
    }
    else if (st.bootloader == "grub")
    {
        std::string orig = ReadText(grubDefault);
        std::string patched;
        bool changed = false;
        PatchGrubDefault(orig, true, addedTokens, patched, addedTokens, changed);
        if (changed && !WriteTextAtomic(grubDefault, patched, 0644, outMessage))
            return failAndRollback(outMessage);
        std::string tool = FindTool(opts, "grub-mkconfig");
        if (tool.empty()) return failAndRollback("grub-mkconfig not found");
        fs::path grubCfg = ResolveRootPath(root, "/boot/grub/grub.cfg");
        if (!ExecTool({tool, "-o", grubCfg.string()}, cmdOut, rc) || rc != 0)
            return failAndRollback("grub-mkconfig failed: " + Utils::Trim(cmdOut));
    }

    // Console autologin handoff drop-in (only when no DM is enabled)
    if (!st.hasDisplayManager && st.hasConsoleAutologin)
    {
        std::string drop =
            "# Managed by KohikoDE Boot Splash - clean Plymouth handoff to getty@tty1\n"
            "[Unit]\n"
            "After=plymouth-quit-wait.service\n";
        if (!WriteTextAtomic(gettyHandoff, drop, 0644, outMessage))
            return failAndRollback(outMessage);
    }

    if (!WriteTextAtomic(statePath,
                         WriteStateContent(true, false, theme.id, theme.name, addedMkinit, addedTokens),
                         0644, outMessage))
        return failAndRollback(outMessage);

    // Record latest backup path for manual rollback
    WriteTextAtomic(backupRoot / "latest", backupDir.string() + "\n", 0600, outMessage);
    fs::remove_all(prevThemeDir, ec);
    outMessage = "applied boot splash theme '" + theme.name + "' (reboot required to see changes)";
    return true;
}

bool BootSplashSystem::Disable(const BootSplashOptions& opts, std::string& outMessage)
{
    const fs::path root = opts.root.empty() ? fs::path("/") : opts.root;
    if (::geteuid() == 0 && root != "/")
    {
        outMessage = "refusing custom --root while running privileged";
        return false;
    }
    auto st = Probe(root);
    const fs::path statePath = ResolveRootPath(root, "/var/lib/kohiko/boot-splash-state.conf");
    const fs::path plymouthConf = ResolveRootPath(root, "/etc/plymouth/plymouthd.conf");
    const fs::path mkinitConf = ResolveRootPath(root, "/etc/mkinitcpio.conf");
    const fs::path dracutDropIn = ResolveRootPath(root, "/etc/dracut.conf.d/60-kohiko-bootsplash.conf");
    const fs::path grubDefault = ResolveRootPath(root, "/etc/default/grub");
    const fs::path gettyHandoff = ResolveRootPath(root, "/etc/systemd/system/getty@tty1.service.d/61-kohiko-plymouth-handoff.conf");
    const fs::path backupRoot = ResolveRootPath(root, "/var/lib/kohiko/boot-splash-backup");
    const fs::path backupDir = backupRoot / Timestamp();

    auto prevState = ReadState(statePath);
    bool removeHook = prevState["added_mkinitcpio_hook"] == "true";
    auto addedTokens = SplitCsv(prevState["added_kernel_tokens"]);
    std::string preservedId = prevState["theme_id"];
    std::string preservedName = prevState["theme_name"];

    TransactionBackup backup;
    backup.dir = backupDir;
    if (!backup.CaptureFile(plymouthConf, outMessage) ||
        !backup.CaptureFile(statePath, outMessage) ||
        !backup.CaptureFile(gettyHandoff, outMessage))
        return false;
    if (st.initramfs == "mkinitcpio" && !backup.CaptureFile(mkinitConf, outMessage)) return false;
    if (st.initramfs == "dracut" && !backup.CaptureFile(dracutDropIn, outMessage)) return false;
    std::vector<fs::path> sdbEntries;
    if (st.bootloader == "systemd-boot")
    {
        sdbEntries = SystemdBootEntries(root);
        for (const auto& e : sdbEntries)
            if (!backup.CaptureFile(e, outMessage)) return false;
    }
    else if (st.bootloader == "grub" && !backup.CaptureFile(grubDefault, outMessage)) return false;
    if (!backup.WriteManifest(outMessage)) return false;

    auto failAndRollback = [&](const std::string& reason) -> bool {
        std::string rbErr;
        backup.RestoreAll(rbErr);
        outMessage = reason + " (rolled back previous boot configuration)";
        return false;
    };

    std::error_code ec;
    fs::remove(gettyHandoff, ec);

    // Restore visible boot logs in bootloader options first.
    std::string cmdOut;
    int rc = 0;
    if (st.bootloader == "systemd-boot")
    {
        for (const auto& entry : sdbEntries)
        {
            std::string orig = ReadText(entry);
            std::istringstream iss(orig);
            std::ostringstream oss;
            std::string line;
            bool changed = false;
            while (std::getline(iss, line))
            {
                std::string tr = Utils::Trim(line);
                if (tr.starts_with("options "))
                {
                    std::string rest = line.substr(line.find("options ") + 8);
                    std::string patched;
                    std::vector<std::string> dummy;
                    if (PatchKernelOptions(rest, false, addedTokens, patched, dummy))
                        changed = true;
                    oss << "options " << patched << '\n';
                }
                else oss << line << '\n';
            }
            if (changed && !WriteTextAtomic(entry, oss.str(), 0644, outMessage))
                return failAndRollback(outMessage);
        }
    }
    else if (st.bootloader == "grub")
    {
        std::string orig = ReadText(grubDefault);
        std::string patched;
        std::vector<std::string> dummy;
        bool changed = false;
        PatchGrubDefault(orig, false, addedTokens, patched, dummy, changed);
        if (changed)
        {
            if (!WriteTextAtomic(grubDefault, patched, 0644, outMessage))
                return failAndRollback(outMessage);
            std::string tool = FindTool(opts, "grub-mkconfig");
            if (!tool.empty())
            {
                fs::path grubCfg = ResolveRootPath(root, "/boot/grub/grub.cfg");
                if (!ExecTool({tool, "-o", grubCfg.string()}, cmdOut, rc) || rc != 0)
                    return failAndRollback("grub-mkconfig failed: " + Utils::Trim(cmdOut));
            }
        }
    }

    // Remove Kohiko's Plymouth initramfs hook/drop-in if we added it, and rebuild.
    bool rebuildInitramfs = false;
    if (st.initramfs == "mkinitcpio" && removeHook)
    {
        std::string orig = ReadText(mkinitConf);
        std::string patched;
        bool changed = false, addedNow = false;
        if (PatchMkinitcpioHooks(orig, false, true, patched, changed, addedNow, outMessage) && changed)
        {
            if (!WriteTextAtomic(mkinitConf, patched, 0644, outMessage))
                return failAndRollback(outMessage);
            rebuildInitramfs = true;
        }
    }
    else if (st.initramfs == "dracut" && fs::exists(dracutDropIn, ec))
    {
        fs::remove(dracutDropIn, ec);
        rebuildInitramfs = true;
    }

    if (rebuildInitramfs)
    {
        std::string tool = FindTool(opts, st.initramfs);
        if (!tool.empty())
        {
            std::vector<std::string> args = st.initramfs == "mkinitcpio"
                ? std::vector<std::string>{tool, "-P"}
                : std::vector<std::string>{tool, "--regenerate-all", "--force"};
            if (!ExecTool(args, cmdOut, rc) || rc != 0)
                return failAndRollback("initramfs rebuild failed: " + Utils::Trim(cmdOut));
        }
    }

    // Switch plymouthd.conf to details (visible logs) without uninstalling Plymouth.
    if (fs::exists(plymouthConf, ec))
    {
        if (!WriteTextAtomic(plymouthConf, "[Daemon]\nTheme=details\n", 0644, outMessage))
            return failAndRollback(outMessage);
    }

    if (!WriteTextAtomic(statePath,
                         WriteStateContent(false, true, preservedId, preservedName, false, {}),
                         0644, outMessage))
        return failAndRollback(outMessage);

    WriteTextAtomic(backupRoot / "latest", backupDir.string() + "\n", 0600, outMessage);
    outMessage = "boot splash disabled; visible boot logs restored (reboot required)";
    return true;
}

bool BootSplashSystem::Rollback(const BootSplashOptions& opts, std::string& outMessage)
{
    const fs::path root = opts.root.empty() ? fs::path("/") : opts.root;
    if (::geteuid() == 0 && root != "/")
    {
        outMessage = "refusing custom --root while running privileged";
        return false;
    }
    fs::path latest = ResolveRootPath(root, "/var/lib/kohiko/boot-splash-backup/latest");
    std::string backupPath = Utils::Trim(ReadText(latest));
    if (backupPath.empty())
    {
        outMessage = "no boot splash backup snapshot found";
        return false;
    }
    if (!RestoreFromBackupDir(backupPath, outMessage))
        return false;
    // Best-effort initramfs refresh if tool is available.
    auto st = Probe(root);
    if (st.initramfs == "mkinitcpio" || st.initramfs == "dracut")
    {
        std::string tool = FindTool(opts, st.initramfs);
        if (!tool.empty())
        {
            std::string cmdOut;
            int rc = 0;
            std::vector<std::string> args = st.initramfs == "mkinitcpio"
                ? std::vector<std::string>{tool, "-P"}
                : std::vector<std::string>{tool, "--regenerate-all", "--force"};
            ExecTool(args, cmdOut, rc);
        }
    }
    return true;
}

} // namespace Kohiko
