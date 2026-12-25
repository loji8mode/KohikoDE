#include "BootSplashSystem.h"
#include "BootSplashTheme.h"

#include "Utils.h"

#include <algorithm>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <errno.h>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <linux/kd.h>
#include <map>
#include <set>
#include <sstream>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace Kohiko
{
namespace
{
namespace fs = std::filesystem;

volatile std::sig_atomic_t g_interrupted = 0;

void OnSignal(int)
{
    g_interrupted = 1;
}

struct ScopedSignalGuard
{
    struct sigaction oldTerm{};
    struct sigaction oldInt{};
    ScopedSignalGuard()
    {
        g_interrupted = 0;
        struct sigaction sa{};
        sa.sa_handler = OnSignal;
        sigemptyset(&sa.sa_mask);
        ::sigaction(SIGTERM, &sa, &oldTerm);
        ::sigaction(SIGINT, &sa, &oldInt);
    }
    ~ScopedSignalGuard()
    {
        ::sigaction(SIGTERM, &oldTerm, nullptr);
        ::sigaction(SIGINT, &oldInt, nullptr);
    }
};

struct ScopedFileLock
{
    int fd = -1;
    bool Acquire(const fs::path& lockPath, std::string& err)
    {
        std::error_code ec;
        fs::create_directories(lockPath.parent_path(), ec);
        fd = ::open(lockPath.c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
        if (fd < 0)
        {
            err = "cannot open lock file " + lockPath.string() + ": " + std::strerror(errno);
            return false;
        }
        if (::flock(fd, LOCK_EX | LOCK_NB) != 0)
        {
            ::close(fd);
            fd = -1;
            err = "another boot splash operation is already in progress";
            return false;
        }
        return true;
    }
    ~ScopedFileLock()
    {
        if (fd >= 0)
        {
            ::flock(fd, LOCK_UN);
            ::close(fd);
        }
    }
};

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

bool CopyFileAtomic(const fs::path& src, const fs::path& dst, std::uint32_t mode, std::string& err)
{
    std::error_code ec;
    fs::create_directories(dst.parent_path(), ec);
    fs::path tmp = dst;
    tmp += ".kohiko-tmp";
    if (!BootSplashThemeEngine::CopyFileNoFollow(src, tmp, mode, err))
    {
        fs::remove(tmp, ec);
        return false;
    }
    int fd = ::open(tmp.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd >= 0) { ::fsync(fd); ::close(fd); }
    fs::rename(tmp, dst, ec);
    if (ec)
    {
        fs::remove(tmp, ec);
        err = "atomic restore failed for " + dst.string();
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

fs::path ResolveRootPath(const fs::path& root, const std::string& absPath)
{
    std::string rel = absPath;
    if (!rel.empty() && rel[0] == '/') rel.erase(0, 1);
    return (root.empty() || root == "/") ? fs::path(absPath) : (root / rel);
}

std::uint64_t AvailableBytes(const fs::path& path)
{
    fs::path probe = path;
    std::error_code ec;
    while (!probe.empty() && !fs::exists(probe, ec) && probe != probe.parent_path())
        probe = probe.parent_path();
    struct statvfs sv{};
    if (::statvfs(probe.c_str(), &sv) != 0) return 0;
    return static_cast<std::uint64_t>(sv.f_bavail) * static_cast<std::uint64_t>(sv.f_frsize);
}

std::string FileStamp(const fs::path& path)
{
    struct stat st{};
    if (::stat(path.c_str(), &st) != 0 || !S_ISREG(st.st_mode))
        return {};
    return path.string() + "|" + std::to_string(st.st_size) + "|" +
           std::to_string(static_cast<long long>(st.st_mtim.tv_sec));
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

std::vector<std::string> SplitChar(const std::string& s, char sep)
{
    std::vector<std::string> out;
    std::istringstream iss(s);
    std::string tok;
    while (std::getline(iss, tok, sep))
    {
        tok = Utils::Trim(tok);
        if (!tok.empty()) out.push_back(tok);
    }
    return out;
}

std::string JoinChar(const std::vector<std::string>& v, char sep)
{
    std::string out;
    for (std::size_t i = 0; i < v.size(); ++i)
    {
        if (i) out += sep;
        out += v[i];
    }
    return out;
}

std::string StripQuotes(std::string s)
{
    s = Utils::Trim(s);
    if (s.size() >= 2 && ((s.front() == '"' && s.back() == '"') ||
                          (s.front() == '\'' && s.back() == '\'')))
        return s.substr(1, s.size() - 2);
    return s;
}

bool HasToken(const std::string& line, const std::string& token)
{
    auto toks = Utils::SplitWhitespace(line);
    return std::find(toks.begin(), toks.end(), token) != toks.end();
}

bool HasTokenOrKey(const std::vector<std::string>& toks, const std::string& token)
{
    if (std::find(toks.begin(), toks.end(), token) != toks.end())
        return true;
    const auto eq = token.find('=');
    if (eq == std::string::npos)
        return false;
    const std::string keyPrefix = token.substr(0, eq + 1);
    for (const auto& t : toks)
        if (t.starts_with(keyPrefix))
            return true;
    return false;
}

bool IsSafeUsername(const std::string& s)
{
    if (s.empty() || s.size() > 64) return false;
    for (unsigned char c : s)
    {
        if (!(std::isalnum(c) || c == '.' || c == '_' || c == '-'))
            return false;
    }
    return true;
}

bool IsSafeTtyName(const std::string& tty)
{
    if (tty.size() < 4 || !tty.starts_with("tty"))
        return false;
    if (tty[3] < '1' || tty[3] > '9')
        return false;
    for (std::size_t i = 4; i < tty.size(); ++i)
        if (tty[i] < '0' || tty[i] > '9')
            return false;
    return true;
}

std::string ResolveInstalledHelperPath(const fs::path& root)
{
    std::error_code ec;
    if (fs::is_regular_file(ResolveRootPath(root, "/usr/lib/kohiko/kohiko-bootsplash-helper"), ec))
        return "/usr/lib/kohiko/kohiko-bootsplash-helper";
    return "/usr/local/libexec/kohiko/kohiko-bootsplash-helper";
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
        if (outOutput.size() < 2 * 1024 * 1024)
            outOutput.append(buf, static_cast<std::size_t>(n));
    }
    ::close(pipeFd[0]);
    int status = 0;
    while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    outCode = WIFEXITED(status) ? WEXITSTATUS(status) : 128;
    return true;
}

std::vector<std::string> WrapWithInhibitor(const BootSplashOptions& opts, const std::vector<std::string>& cmd)
{
    if (::geteuid() == 0 && (opts.root.empty() || opts.root == "/"))
    {
        std::string inhibit = FindTool(opts, "systemd-inhibit");
        if (!inhibit.empty())
        {
            std::vector<std::string> wrapped = {
                inhibit,
                "--what=shutdown:sleep",
                "--who=KohikoDE-BootSplash",
                "--why=Updating initramfs and boot entries",
                "--mode=block",
            };
            wrapped.insert(wrapped.end(), cmd.begin(), cmd.end());
            return wrapped;
        }
    }
    return cmd;
}

bool IsMicrocodeInitrd(const std::string& p)
{
    std::string low = Utils::Lower(fs::path(p).filename().string());
    return low.find("ucode") != std::string::npos || low.find("microcode") != std::string::npos;
}

std::string NormalizeBootRef(std::string ref)
{
    ref = Utils::Trim(ref);
    for (char& c : ref)
        if (c == '\\') c = '/';
    while (!ref.empty() && ref.front() == '/')
        ref.erase(0, 1);
    return ref;
}

bool VerifyInitramfsContainsPlymouth(
    const BootSplashOptions& opts,
    const fs::path& imgPath,
    const std::string& themeName,
    std::string& outErr)
{
    std::error_code ec;
    if (!fs::is_regular_file(imgPath, ec) || fs::file_size(imgPath, ec) == 0)
    {
        outErr = "initramfs image missing or empty: " + imgPath.string();
        return false;
    }
    std::string tool = FindTool(opts, "lsinitcpio");
    if (tool.empty())
    {
        outErr = "lsinitcpio not found; cannot verify initramfs " + imgPath.string();
        return false;
    }
    std::string listing;
    int rc = 0;
    if (!ExecTool({tool, imgPath.string()}, listing, rc) || rc != 0)
    {
        outErr = "lsinitcpio failed on " + imgPath.string() + ": " + Utils::Trim(listing);
        return false;
    }
    const bool hasDaemon =
        listing.find("usr/bin/plymouthd") != std::string::npos ||
        listing.find("bin/plymouthd") != std::string::npos;
    const bool hasScriptPlugin =
        listing.find("usr/lib/plymouth/script.so") != std::string::npos ||
        listing.find("lib/plymouth/script.so") != std::string::npos;
    const bool hasConf = listing.find("etc/plymouth/plymouthd.conf") != std::string::npos;
    const std::string scriptMarker = "usr/share/plymouth/themes/" + themeName + "/" + themeName + ".script";
    const bool hasThemeScript = listing.find(scriptMarker) != std::string::npos;

    if (!hasDaemon || !hasScriptPlugin || !hasConf || !hasThemeScript)
    {
        std::vector<std::string> missing;
        if (!hasDaemon) missing.push_back("plymouthd");
        if (!hasScriptPlugin) missing.push_back("script.so");
        if (!hasConf) missing.push_back("plymouthd.conf");
        if (!hasThemeScript) missing.push_back(themeName + ".script");
        outErr = imgPath.string() + " missing Plymouth assets: " + JoinChar(missing, ',');
        return false;
    }
    return true;
}

bool CheckThemeFilesExist(const fs::path& root, const std::string& activeTheme)
{
    if (activeTheme.empty()) return false;
    std::error_code ec;
    std::string plyCfg = ReadText(ResolveRootPath(root, "/etc/plymouth/plymouthd.conf"));
    bool selected = false;
    std::istringstream iss(plyCfg);
    std::string line;
    while (std::getline(iss, line))
    {
        std::string tr = Utils::Trim(line);
        if (tr.starts_with("Theme=") && Utils::Trim(tr.substr(6)) == activeTheme)
            selected = true;
    }
    if (!selected) return false;
    fs::path dir = ResolveRootPath(root, "/usr/share/plymouth/themes/" + activeTheme);
    return fs::is_regular_file(dir / (activeTheme + ".plymouth"), ec) &&
           fs::is_regular_file(dir / (activeTheme + ".script"), ec);
}

std::string ReadCmdline(const fs::path& root)
{
    return Utils::Trim(ReadText(ResolveRootPath(root, "/proc/cmdline")));
}

std::string ActiveKernelInitrdFilename(const std::string& cmdline)
{
    for (const auto& tok : Utils::SplitWhitespace(cmdline))
    {
        if (tok.starts_with("initrd="))
        {
            std::string ref = NormalizeBootRef(tok.substr(7));
            if (!ref.empty() && !IsMicrocodeInitrd(ref))
                return fs::path(ref).filename().string();
        }
    }
    return {};
}

std::string ReadDefaultLoaderEntry(const fs::path& root)
{
    for (const char* base : {"/boot/loader/loader.conf", "/efi/loader/loader.conf", "/boot/efi/loader/loader.conf"})
    {
        std::string txt = ReadText(ResolveRootPath(root, base));
        std::istringstream iss(txt);
        std::string line;
        while (std::getline(iss, line))
        {
            std::string tr = Utils::Trim(line);
            if (tr.starts_with("default "))
                return Utils::Trim(tr.substr(8));
        }
    }
    return {};
}

struct BackupEntry
{
    fs::path target;
    fs::path saved;
    bool existed = false;
    bool isInitramfs = false;
    std::uint32_t mode = 0644;
};

struct TransactionBackup
{
    fs::path dir;
    std::vector<BackupEntry> entries;
    fs::path themeTarget;
    fs::path themeSaved;
    bool themeExisted = false;

    bool CaptureFile(const fs::path& target, std::string& err, bool isInitramfs = false)
    {
        for (const auto& e : entries)
            if (e.target == target) return true;
        std::error_code ec;
        fs::create_directories(dir, ec);
        BackupEntry be;
        be.target = target;
        be.isInitramfs = isInitramfs;
        struct stat st{};
        if (::lstat(target.c_str(), &st) == 0 && S_ISREG(st.st_mode))
        {
            be.existed = true;
            be.mode = static_cast<std::uint32_t>(st.st_mode & 0777);
            std::string flat = (isInitramfs ? "initramfs_" : "") + std::to_string(entries.size()) + ".bak";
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
                << (e.isInitramfs ? "1" : "0") << '\t'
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
                if (!CopyFileAtomic(e.saved, e.target, e.mode, err))
                    ok = false;
            }
            else if (!e.isInitramfs)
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

bool RestoreFromBackupDir(const fs::path& backupDir, bool& outRestoredInitramfs, std::string& outMessage)
{
    outRestoredInitramfs = false;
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
        std::vector<std::string> cols = SplitChar(line, '\t');
        std::string existed, modeStr, isImgStr, saved, target;
        if (cols.size() >= 5)
        {
            existed = cols[0]; modeStr = cols[1]; isImgStr = cols[2]; saved = cols[3]; target = cols[4];
        }
        else if (cols.size() == 4)
        {
            // Backwards compatibility with earlier 4-column manifests.
            existed = cols[0]; modeStr = cols[1]; isImgStr = "0"; saved = cols[2]; target = cols[3];
        }
        else continue;

        std::uint32_t mode = 0644;
        try { mode = static_cast<std::uint32_t>(std::stoul(modeStr, nullptr, 8)); } catch (...) {}
        if (existed == "1")
        {
            if (!CopyFileAtomic(saved, target, mode, lastErr))
                ok = false;
            else if (isImgStr == "1")
                outRestoredInitramfs = true;
        }
        else if (isImgStr != "1")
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

std::string WriteStateContent(
    const std::string& txState,
    bool enabled,
    bool userDisabled,
    const std::string& themeId,
    const std::string& themeName,
    bool addedMkinitcpio,
    const std::vector<std::string>& addedKernelTokens,
    const std::vector<std::string>& verifiedStamps)
{
    std::ostringstream oss;
    oss << "transaction=" << txState << "\n"
        << "enabled=" << (enabled ? "true" : "false") << "\n"
        << "user_disabled=" << (userDisabled ? "true" : "false") << "\n"
        << "theme_id=" << themeId << "\n"
        << "theme_name=" << themeName << "\n"
        << "added_mkinitcpio_hook=" << (addedMkinitcpio ? "true" : "false") << "\n"
        << "added_kernel_tokens=" << JoinChar(addedKernelTokens, ',') << "\n"
        << "verified_initramfs=" << JoinChar(verifiedStamps, ';') << "\n";
    return oss.str();
}

std::vector<std::string> OrderedPresetsForEntries(
    const std::vector<BootEntryInfo>& entries,
    const std::vector<MkinitcpioPresetInfo>& presets,
    bool includeUnmatched)
{
    std::vector<std::string> ordered;
    auto addUnique = [&](const std::string& name) {
        if (!name.empty() && std::find(ordered.begin(), ordered.end(), name) == ordered.end())
            ordered.push_back(name);
    };

    auto matchPreset = [&](const fs::path& imgPath) -> std::string {
        std::string targetName = imgPath.filename().string();
        for (const auto& p : presets)
        {
            if (p.defaultImage == imgPath ||
                (!targetName.empty() && p.defaultImage.filename().string() == targetName))
                return p.presetName;
        }
        return {};
    };

    // Active/default kernel preset FIRST.
    for (const auto& e : entries)
    {
        if (e.isDefault && !e.initramfsPath.empty())
            addUnique(matchPreset(e.initramfsPath));
    }
    // All remaining targeted Linux boot entry presets.
    for (const auto& e : entries)
    {
        if (!e.initramfsPath.empty())
            addUnique(matchPreset(e.initramfsPath));
    }
    // For GRUB or installations where no boot entry matched a preset explicitly,
    // rebuild all discovered presets.
    if (includeUnmatched || ordered.empty())
    {
        for (const auto& p : presets)
            addUnique(p.presetName);
    }
    return ordered;
}

std::vector<fs::path> TargetedInitramfsPaths(
    const BootSplashStatus& st,
    const std::vector<std::string>& presetNames)
{
    std::vector<fs::path> out;
    auto addUnique = [&](const fs::path& p) {
        if (!p.empty() && std::find(out.begin(), out.end(), p) == out.end())
            out.push_back(p);
    };
    for (const auto& e : st.linuxEntries)
        addUnique(e.initramfsPath);
    for (const auto& name : presetNames)
    {
        for (const auto& p : st.mkinitcpioPresets)
        {
            if (p.presetName == name)
                addUnique(p.defaultImage);
        }
    }
    return out;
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

std::vector<BootEntryInfo> BootSplashSystem::DiscoverLinuxBootEntries(const fs::path& root)
{
    std::vector<BootEntryInfo> out;
    std::set<std::string> seen;
    std::error_code ec;

    const std::string defaultEntry = ReadDefaultLoaderEntry(root);
    const std::string activeInitrd = ActiveKernelInitrdFilename(ReadCmdline(root));

    for (const char* base : {"/boot/loader/entries", "/efi/loader/entries", "/boot/efi/loader/entries"})
    {
        fs::path dir = ResolveRootPath(root, base);
        if (!fs::is_directory(dir, ec)) continue;
        fs::path bootBase = dir.parent_path().parent_path(); // e.g. <root>/boot or <root>/efi
        for (const auto& e : fs::directory_iterator(dir, ec))
        {
            if (!e.is_regular_file(ec) || e.path().extension() != ".conf")
                continue;
            fs::path canon = fs::weakly_canonical(e.path(), ec);
            if (!seen.insert(canon.string()).second) continue;

            std::string txt = ReadText(e.path());
            BootEntryInfo info;
            info.entryPath = e.path();
            bool hasLinux = false;
            std::istringstream iss(txt);
            std::string line;
            while (std::getline(iss, line))
            {
                std::string tr = Utils::Trim(line);
                if (tr.empty() || tr[0] == '#') continue;
                if (tr.starts_with("title "))
                    info.title = Utils::Trim(tr.substr(6));
                else if (tr.starts_with("linux "))
                {
                    hasLinux = true;
                    info.linuxPath = Utils::Trim(tr.substr(6));
                }
                else if (tr.starts_with("initrd "))
                {
                    std::string ref = Utils::Trim(tr.substr(7));
                    info.initrdPaths.push_back(ref);
                    if (!IsMicrocodeInitrd(ref) && info.initramfsPath.empty())
                    {
                        std::string norm = NormalizeBootRef(ref);
                        fs::path cand = bootBase / norm;
                        if (!fs::exists(cand, ec))
                        {
                            for (const char* alt : {"/boot", "/efi", "/boot/efi"})
                            {
                                fs::path altCand = ResolveRootPath(root, std::string(alt) + "/" + norm);
                                if (fs::exists(altCand, ec)) { cand = altCand; break; }
                            }
                        }
                        info.initramfsPath = cand;
                    }
                }
                else if (tr.starts_with("options "))
                {
                    std::string rest = tr.substr(8);
                    info.hasSplash = HasToken(rest, "splash");
                    info.hasQuiet = HasToken(rest, "quiet");
                }
            }
            // Skip unrelated OS entries (e.g. Windows / UEFI shell entries with `efi ` only).
            if (!hasLinux) continue;
            const std::string fname = e.path().filename().string();
            if ((!defaultEntry.empty() && fname == defaultEntry) ||
                (!activeInitrd.empty() && info.initramfsPath.filename().string() == activeInitrd))
                info.isDefault = true;
            out.push_back(std::move(info));
        }
    }
    std::sort(out.begin(), out.end(), [](const BootEntryInfo& a, const BootEntryInfo& b) {
        if (a.isDefault != b.isDefault) return a.isDefault > b.isDefault;
        return a.entryPath.string() < b.entryPath.string();
    });
    return out;
}

std::vector<MkinitcpioPresetInfo> BootSplashSystem::DiscoverMkinitcpioPresets(const fs::path& root)
{
    std::vector<MkinitcpioPresetInfo> out;
    std::error_code ec;
    fs::path dir = ResolveRootPath(root, "/etc/mkinitcpio.d");
    if (!fs::is_directory(dir, ec)) return out;

    for (const auto& e : fs::directory_iterator(dir, ec))
    {
        if (!e.is_regular_file(ec) || e.path().extension() != ".preset")
            continue;
        MkinitcpioPresetInfo info;
        info.presetPath = e.path();
        info.presetName = e.path().stem().string();
        std::string txt = ReadText(e.path());
        std::istringstream iss(txt);
        std::string line;
        while (std::getline(iss, line))
        {
            std::string tr = Utils::Trim(line);
            if (tr.empty() || tr[0] == '#') continue;
            if (tr.starts_with("PRESETS=("))
            {
                auto close = tr.find(')');
                if (close != std::string::npos)
                {
                    auto toks = Utils::SplitWhitespace(tr.substr(9, close - 9));
                    for (auto t : toks)
                    {
                        t = StripQuotes(t);
                        if (!t.empty()) info.presets.push_back(std::move(t));
                    }
                }
            }
            else if (tr.starts_with("default_image="))
            {
                std::string img = StripQuotes(tr.substr(14));
                if (!img.empty())
                    info.defaultImage = img.front() == '/' ? ResolveRootPath(root, img) : fs::path(img);
            }
            else if (tr.starts_with("fallback_image="))
            {
                std::string img = StripQuotes(tr.substr(15));
                if (!img.empty())
                    info.fallbackImage = img.front() == '/' ? ResolveRootPath(root, img) : fs::path(img);
            }
        }
        if (!info.presets.empty())
            out.push_back(std::move(info));
    }
    std::sort(out.begin(), out.end(), [](const MkinitcpioPresetInfo& a, const MkinitcpioPresetInfo& b) {
        return a.presetName < b.presetName;
    });
    return out;
}

BootSplashStatus BootSplashSystem::Probe(const fs::path& root)
{
    BootSplashOptions opts;
    opts.root = root;
    return Probe(root, false, opts);
}

BootSplashStatus BootSplashSystem::Probe(
    const fs::path& root,
    bool verifyInitramfs,
    const BootSplashOptions& opts)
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

    // Bootloader & Linux entry discovery
    st.linuxEntries = DiscoverLinuxBootEntries(root);
    if (!st.linuxEntries.empty())
        st.bootloader = "systemd-boot";
    else if (fs::is_regular_file(ResolveRootPath(root, "/etc/default/grub"), ec) &&
             fs::is_regular_file(ResolveRootPath(root, "/usr/bin/grub-mkconfig"), ec))
        st.bootloader = "grub";
    else
        st.bootloader = "unsupported";

    // Initramfs discovery
    fs::path mkinitConf = ResolveRootPath(root, "/etc/mkinitcpio.conf");
    if (fs::is_regular_file(mkinitConf, ec) &&
        fs::is_regular_file(ResolveRootPath(root, "/usr/bin/mkinitcpio"), ec))
    {
        st.initramfs = "mkinitcpio";
        st.mkinitcpioPresets = DiscoverMkinitcpioPresets(root);
        std::string txt = ReadText(mkinitConf);
        std::istringstream iss(txt);
        std::string line;
        while (std::getline(iss, line))
        {
            std::string tr = Utils::Trim(line);
            if (tr.starts_with("HOOKS=("))
            {
                auto close = tr.find(')');
                auto toks = Utils::SplitWhitespace(tr.substr(7, close == std::string::npos ? std::string::npos : close - 7));
                for (const auto& t : toks)
                {
                    if (t == "systemd") st.mkinitcpioUsesSystemd = true;
                    if (t == "kms") st.mkinitcpioHasKms = true;
                    if (t == "plymouth") st.hookConfigured = true;
                }
            }
        }
    }
    else if (fs::is_directory(ResolveRootPath(root, "/etc/dracut.conf.d"), ec) &&
             fs::is_regular_file(ResolveRootPath(root, "/usr/bin/dracut"), ec))
    {
        st.initramfs = "dracut";
        st.hookConfigured = fs::is_regular_file(ResolveRootPath(root, "/etc/dracut.conf.d/60-kohiko-bootsplash.conf"), ec);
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
            if (e.path().extension() != ".conf")
                continue;
            if (e.path().filename() == "61-kohiko-plymouth-handoff.conf")
                continue;
            std::string txt = ReadText(e.path());
            std::istringstream iss(txt);
            std::string line;
            while (std::getline(iss, line))
            {
                std::string tr = Utils::Trim(line);
                if (tr.empty() || tr[0] == '#') continue;
                auto pos = tr.find("--autologin");
                if (pos == std::string::npos) continue;
                st.hasConsoleAutologin = true;
                auto toks = Utils::SplitWhitespace(tr.substr(pos));
                if (toks.size() >= 2 && toks[0] == "--autologin" && IsSafeUsername(toks[1]))
                    st.autologinUser = toks[1];
                else if (toks[0].starts_with("--autologin="))
                {
                    std::string u = toks[0].substr(12);
                    if (IsSafeUsername(u)) st.autologinUser = u;
                }
            }
        }
    }
    if (!st.hasDisplayManager && st.hasConsoleAutologin)
    {
        std::string quitTxt = ReadText(ResolveRootPath(root, "/etc/systemd/system/plymouth-quit.service.d/60-kohiko-bootsplash.conf"));
        std::string gettyTxt = ReadText(ResolveRootPath(root, "/etc/systemd/system/getty@tty1.service.d/61-kohiko-plymouth-handoff.conf"));
        if (!st.autologinUser.empty())
        {
            std::string quitWaitTxt = ReadText(ResolveRootPath(root, "/etc/systemd/system/plymouth-quit-wait.service.d/60-kohiko-bootsplash.conf"));
            st.handoffConfigured =
                quitTxt.find("plymouth deactivate") != std::string::npos &&
                !quitWaitTxt.empty() &&
                gettyTxt.find("Type=simple") != std::string::npos &&
                gettyTxt.find("TTYReset=no") != std::string::npos &&
                fs::is_regular_file(ResolveRootPath(root, "/etc/systemd/system/kohiko-plymouth-finish.path"), ec) &&
                fs::is_regular_file(ResolveRootPath(root, "/etc/systemd/system/kohiko-plymouth-finish.service"), ec) &&
                fs::is_regular_file(ResolveRootPath(root, "/etc/systemd/system/kohiko-plymouth-fallback.timer"), ec) &&
                fs::is_regular_file(ResolveRootPath(root, "/etc/systemd/system/kohiko-plymouth-fallback.service"), ec);
        }
        else
        {
            st.handoffConfigured =
                quitTxt.find("--retain-splash") != std::string::npos &&
                gettyTxt.find("Type=simple") != std::string::npos &&
                gettyTxt.find("TTYReset=no") != std::string::npos;
        }
    }
    else
    {
        st.handoffConfigured = true;
    }

    // Boot parameters check
    if (st.bootloader == "systemd-boot" && !st.linuxEntries.empty())
    {
        st.bootParamsConfigured = true;
        for (const auto& e : st.linuxEntries)
            if (!e.hasSplash) st.bootParamsConfigured = false;
    }
    else if (st.bootloader == "grub")
    {
        std::string grubTxt = ReadText(ResolveRootPath(root, "/etc/default/grub"));
        std::istringstream iss(grubTxt);
        std::string line;
        while (std::getline(iss, line))
        {
            std::string tr = Utils::Trim(line);
            if (!tr.empty() && tr[0] != '#' && tr.starts_with("GRUB_CMDLINE_LINUX_DEFAULT="))
            {
                std::string val = StripQuotes(tr.substr(27));
                st.bootParamsConfigured = HasToken(val, "splash");
            }
        }
    }

    st.themeSelected = CheckThemeFilesExist(root, "kohiko-active");

    // Transaction state file
    const fs::path statePath = ResolveRootPath(root, "/var/lib/kohiko/boot-splash-state.conf");
    st.stateFileExists = fs::is_regular_file(statePath, ec);
    auto state = ReadState(statePath);
    st.userDisabled = state["user_disabled"] == "true";
    st.transactionInProgress = state["transaction"] == "in_progress";
    st.activeThemeId = state["theme_id"];
    st.activeThemeName = state["theme_name"];

    // Initramfs verification
    const auto recordedStamps = SplitChar(state["verified_initramfs"], ';');
    if (st.initramfs == "mkinitcpio")
    {
        auto presetsToBuild = OrderedPresetsForEntries(st.linuxEntries, st.mkinitcpioPresets, st.bootloader == "grub");
        auto targetImgs = TargetedInitramfsPaths(st, presetsToBuild);
        if (verifyInitramfs)
        {
            st.initramfsVerified = !targetImgs.empty();
            for (const auto& img : targetImgs)
            {
                std::string verr;
                if (!VerifyInitramfsContainsPlymouth(opts, img, "kohiko-active", verr))
                {
                    st.initramfsVerified = false;
                    if (st.reason.empty()) st.reason = verr;
                }
            }
        }
        else if (st.stateFileExists && !st.transactionInProgress && !targetImgs.empty() && !recordedStamps.empty())
        {
            st.initramfsVerified = true;
            for (const auto& img : targetImgs)
            {
                std::string curStamp = FileStamp(img);
                if (curStamp.empty() ||
                    std::find(recordedStamps.begin(), recordedStamps.end(), curStamp) == recordedStamps.end())
                {
                    st.initramfsVerified = false;
                    break;
                }
            }
        }
    }
    else if (st.initramfs == "dracut")
    {
        st.initramfsVerified = st.stateFileExists && !st.transactionInProgress && state["enabled"] == "true";
    }

    st.currentBootHasSplash = HasToken(ReadCmdline(root), "splash");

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

    // Strictly truthful enabled flag: NEVER inferred from plymouthd.conf alone!
    const bool needsHandoff = !st.hasDisplayManager && st.hasConsoleAutologin;
    if (st.supported && st.stateFileExists && !st.transactionInProgress &&
        !st.userDisabled && st.themeSelected && st.hookConfigured &&
        st.bootParamsConfigured && st.initramfsVerified &&
        (!needsHandoff || st.handoffConfigured))
    {
        st.enabled = true;
    }
    else
    {
        st.enabled = false;
    }

    // Track incomplete components whenever any splash artifact exists without complete verification.
    if (!st.enabled && !st.userDisabled && st.supported)
    {
        const bool anyArtifact = st.transactionInProgress || st.themeSelected ||
                                 st.hookConfigured || st.bootParamsConfigured ||
                                 (st.stateFileExists && state["enabled"] == "true");
        if (anyArtifact)
        {
            st.partiallyConfigured = true;
            if (st.transactionInProgress) st.incompleteComponents.push_back("interrupted_transaction");
            if (!st.stateFileExists) st.incompleteComponents.push_back("state_missing");
            if (!st.themeSelected) st.incompleteComponents.push_back("theme_files");
            if (!st.hookConfigured) st.incompleteComponents.push_back("plymouth_hook");
            if (!st.bootParamsConfigured) st.incompleteComponents.push_back("boot_params");
            if (!st.initramfsVerified) st.incompleteComponents.push_back("initramfs_unverified");
            if (needsHandoff && !st.handoffConfigured) st.incompleteComponents.push_back("console_handoff");
            if (st.reason.empty())
                st.reason = "Incomplete boot splash setup (" + JoinChar(st.incompleteComponents, ',') + ").";
        }
    }

    st.pendingReboot = (st.enabled && !st.currentBootHasSplash) ||
                       (!st.enabled && st.userDisabled && st.currentBootHasSplash);
    st.rebootRequired = st.pendingReboot;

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
                    // Insert right after systemd or udev so plymouth runs before encrypt/sd-encrypt.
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
        for (const char* need : {
                 "quiet",
                 "splash",
                 "loglevel=3",
                 "rd.udev.log_level=3",
                 "vt.global_cursor_default=0",
                 "systemd.show_status=auto",
                 "rd.systemd.show_status=auto",
             })
        {
            if (!HasTokenOrKey(tokens, need))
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

    ScopedFileLock lock;
    if (!lock.Acquire(ResolveRootPath(root, "/var/lib/kohiko/boot-splash.lock"), outMessage))
        return false;
    ScopedSignalGuard sigGuard;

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

    const fs::path mkinitConf = ResolveRootPath(root, "/etc/mkinitcpio.conf");
    const fs::path dracutDropIn = ResolveRootPath(root, "/etc/dracut.conf.d/60-kohiko-bootsplash.conf");
    const fs::path grubDefault = ResolveRootPath(root, "/etc/default/grub");
    const fs::path plymouthQuitDropIn = ResolveRootPath(root, "/etc/systemd/system/plymouth-quit.service.d/60-kohiko-bootsplash.conf");
    const fs::path plymouthQuitWaitDropIn = ResolveRootPath(root, "/etc/systemd/system/plymouth-quit-wait.service.d/60-kohiko-bootsplash.conf");
    const fs::path gettyHandoff = ResolveRootPath(root, "/etc/systemd/system/getty@tty1.service.d/61-kohiko-plymouth-handoff.conf");
    const fs::path finishPathUnit = ResolveRootPath(root, "/etc/systemd/system/kohiko-plymouth-finish.path");
    const fs::path finishServiceUnit = ResolveRootPath(root, "/etc/systemd/system/kohiko-plymouth-finish.service");
    const fs::path fallbackTimerUnit = ResolveRootPath(root, "/etc/systemd/system/kohiko-plymouth-fallback.timer");
    const fs::path fallbackServiceUnit = ResolveRootPath(root, "/etc/systemd/system/kohiko-plymouth-fallback.service");

    const auto presetsToBuild = (st.initramfs == "mkinitcpio")
        ? OrderedPresetsForEntries(st.linuxEntries, st.mkinitcpioPresets, st.bootloader == "grub")
        : std::vector<std::string>{};
    const auto targetImgs = TargetedInitramfsPaths(st, presetsToBuild);

    // Preflight free disk space on each targeted boot/ESP directory before mutating anything.
    std::error_code ec;
    std::uint64_t totalImgBytes = 0;
    std::uint64_t largestImgBytes = 0;
    for (const auto& img : targetImgs)
    {
        if (fs::is_regular_file(img, ec))
        {
            std::uint64_t sz = fs::file_size(img, ec);
            totalImgBytes += sz;
            largestImgBytes = std::max(largestImgBytes, sz);
        }
    }
    const std::uint64_t minBootFree = std::max<std::uint64_t>(64ULL * 1024 * 1024, largestImgBytes * 3 / 2);
    std::set<std::string> checkedDirs;
    for (const auto& img : targetImgs)
    {
        fs::path d = img.parent_path();
        if (!d.empty() && checkedDirs.insert(d.string()).second)
        {
            std::uint64_t avail = AvailableBytes(d);
            // Allow tiny tmpfs test roots when mockBinDir is active unprivileged.
            if (avail > 0 && avail < minBootFree && (opts.mockBinDir.empty() || ::geteuid() == 0))
            {
                outMessage = "insufficient free disk space on " + d.string() +
                             " for safe initramfs regeneration (need >= " +
                             std::to_string(minBootFree / (1024 * 1024)) + " MiB)";
                return false;
            }
        }
    }

    // Generate & stage theme before touching any system files.
    fs::create_directories(themesDir, ec);
    fs::remove_all(stagingThemeDir, ec);
    if (!BootSplashThemeEngine::GeneratePlymouthTheme(theme, stagingThemeDir, "kohiko-active", outMessage))
    {
        fs::remove_all(stagingThemeDir, ec);
        return false;
    }

    auto prevState = ReadState(statePath);
    bool addedMkinit = prevState["added_mkinitcpio_hook"] == "true";
    auto addedTokens = SplitChar(prevState["added_kernel_tokens"], ',');

    TransactionBackup backup;
    backup.dir = backupDir;
    backup.themeTarget = activeThemeDir;
    backup.themeSaved = prevThemeDir;

    if (!backup.CaptureFile(plymouthConf, outMessage) ||
        !backup.CaptureFile(statePath, outMessage))
    {
        fs::remove_all(stagingThemeDir, ec);
        return false;
    }
    if (st.initramfs == "mkinitcpio" && !backup.CaptureFile(mkinitConf, outMessage))
    {
        fs::remove_all(stagingThemeDir, ec);
        return false;
    }
    if (st.initramfs == "dracut" && !backup.CaptureFile(dracutDropIn, outMessage))
    {
        fs::remove_all(stagingThemeDir, ec);
        return false;
    }
    if (st.bootloader == "systemd-boot")
    {
        for (const auto& e : st.linuxEntries)
            if (!backup.CaptureFile(e.entryPath, outMessage))
            {
                fs::remove_all(stagingThemeDir, ec);
                return false;
            }
    }
    else if (st.bootloader == "grub" && !backup.CaptureFile(grubDefault, outMessage))
    {
        fs::remove_all(stagingThemeDir, ec);
        return false;
    }
    if (!backup.CaptureFile(plymouthQuitDropIn, outMessage) ||
        !backup.CaptureFile(plymouthQuitWaitDropIn, outMessage) ||
        !backup.CaptureFile(gettyHandoff, outMessage) ||
        !backup.CaptureFile(finishPathUnit, outMessage) ||
        !backup.CaptureFile(finishServiceUnit, outMessage) ||
        !backup.CaptureFile(fallbackTimerUnit, outMessage) ||
        !backup.CaptureFile(fallbackServiceUnit, outMessage))
    {
        fs::remove_all(stagingThemeDir, ec);
        return false;
    }

    // Back up existing targeted initramfs images when /var/lib/kohiko has plenty of space.
    const std::uint64_t backupAvail = AvailableBytes(backupRoot);
    const bool backupImages = !targetImgs.empty() && (backupAvail == 0 || backupAvail >= totalImgBytes + 256ULL * 1024 * 1024);
    if (backupImages)
    {
        for (const auto& img : targetImgs)
        {
            if (fs::is_regular_file(img, ec))
            {
                if (!backup.CaptureFile(img, outMessage, /*isInitramfs=*/true))
                {
                    fs::remove_all(stagingThemeDir, ec);
                    return false;
                }
            }
        }
    }

    if (!backup.WriteManifest(outMessage))
    {
        fs::remove_all(stagingThemeDir, ec);
        return false;
    }

    if (opts.dryRun)
    {
        fs::remove_all(stagingThemeDir, ec);
        outMessage = "dry-run validation succeeded for theme " + theme.id;
        return true;
    }

    // Record backup/latest AND transaction=in_progress BEFORE mutating any config/image.
    WriteTextAtomic(backupRoot / "latest", backupDir.string() + "\n", 0600, outMessage);
    if (!WriteTextAtomic(statePath,
                         WriteStateContent("in_progress", false, false, theme.id, theme.name,
                                           addedMkinit, addedTokens, {}),
                         0644, outMessage))
    {
        fs::remove_all(stagingThemeDir, ec);
        return false;
    }

    // Swap staged theme into place atomically.
    if (fs::exists(activeThemeDir, ec))
    {
        fs::remove_all(prevThemeDir, ec);
        fs::rename(activeThemeDir, prevThemeDir, ec);
        if (ec)
        {
            fs::remove_all(stagingThemeDir, ec);
            outMessage = "failed to stage active theme";
            return false;
        }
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
        // If initramfs images weren't backed up due to tight space, rebuild from restored config.
        if (!backupImages && st.initramfs == "mkinitcpio")
        {
            std::string tool = FindTool(opts, "mkinitcpio");
            if (!tool.empty())
            {
                std::string dummyOut;
                int dummyRc = 0;
                if (!presetsToBuild.empty())
                {
                    for (const auto& p : presetsToBuild)
                        ExecTool({tool, "-p", p}, dummyOut, dummyRc);
                }
                else
                {
                    ExecTool({tool, "-P"}, dummyOut, dummyRc);
                }
            }
        }
        outMessage = reason + " (rolled back previous boot configuration)";
        return false;
    };

    // Update plymouthd.conf (UseSimpledrmNoLuks=1 starts Plymouth immediately on simpledrm
    // when no LUKS unlock prompt is present; Plymouth itself ignores it on LUKS systems).
    const std::string plyCfg =
        "# Managed by KohikoDE Boot Splash (do not execute user scripts)\n"
        "[Daemon]\n"
        "Theme=kohiko-active\n"
        "ShowDelay=0\n"
        "UseSimpledrmNoLuks=1\n";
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

    if (g_interrupted)
        return failAndRollback("operation interrupted");

    // Regenerate initramfs FIRST (active/default kernel preset first!), checking every exit code.
    std::string cmdOut;
    int rc = 0;
    if (st.initramfs == "mkinitcpio")
    {
        std::string tool = FindTool(opts, "mkinitcpio");
        if (tool.empty()) return failAndRollback("mkinitcpio executable not found");

        if (!presetsToBuild.empty())
        {
            for (const auto& presetName : presetsToBuild)
            {
                if (g_interrupted)
                    return failAndRollback("operation interrupted before preset " + presetName);
                auto cmd = WrapWithInhibitor(opts, {tool, "-p", presetName});
                if (!ExecTool(cmd, cmdOut, rc) || rc != 0)
                    return failAndRollback("mkinitcpio -p " + presetName + " failed: " + Utils::Trim(cmdOut));
            }
        }
        else
        {
            auto cmd = WrapWithInhibitor(opts, {tool, "-P"});
            if (!ExecTool(cmd, cmdOut, rc) || rc != 0)
                return failAndRollback("mkinitcpio -P failed: " + Utils::Trim(cmdOut));
        }

        // Verify EVERY targeted initramfs image actually contains Plymouth + theme assets!
        for (const auto& img : targetImgs)
        {
            std::string verr;
            if (!VerifyInitramfsContainsPlymouth(opts, img, "kohiko-active", verr))
                return failAndRollback("initramfs verification failed: " + verr);
        }
    }
    else if (st.initramfs == "dracut")
    {
        std::string tool = FindTool(opts, "dracut");
        if (tool.empty()) return failAndRollback("dracut executable not found");
        auto cmd = WrapWithInhibitor(opts, {tool, "--regenerate-all", "--force"});
        if (!ExecTool(cmd, cmdOut, rc) || rc != 0)
            return failAndRollback("dracut failed: " + Utils::Trim(cmdOut));
    }

    if (g_interrupted)
        return failAndRollback("operation interrupted before updating boot entries");

    // Update ALL targeted Linux bootloader entries ONLY after every initramfs succeeded and verified.
    if (st.bootloader == "systemd-boot")
    {
        for (const auto& entry : st.linuxEntries)
        {
            std::string orig = ReadText(entry.entryPath);
            std::istringstream iss(orig);
            std::ostringstream oss;
            std::string line;
            bool changed = false;
            bool hasOptions = false;
            while (std::getline(iss, line))
            {
                std::string tr = Utils::Trim(line);
                if (tr.starts_with("options "))
                {
                    hasOptions = true;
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
            if (!hasOptions)
            {
                std::string patched;
                PatchKernelOptions("", true, addedTokens, patched, addedTokens);
                oss << "options " << patched << '\n';
                changed = true;
            }
            if (changed && !WriteTextAtomic(entry.entryPath, oss.str(), 0644, outMessage))
                return failAndRollback(outMessage);
        }

        // Verify every targeted Linux boot entry now contains `splash`.
        auto postEntries = DiscoverLinuxBootEntries(root);
        for (const auto& e : postEntries)
        {
            if (!e.hasSplash)
                return failAndRollback("boot entry verification failed (missing splash): " + e.entryPath.string());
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
        auto cmd = WrapWithInhibitor(opts, {tool, "-o", grubCfg.string()});
        if (!ExecTool(cmd, cmdOut, rc) || rc != 0)
            return failAndRollback("grub-mkconfig failed: " + Utils::Trim(cmdOut));
    }

    // Console autologin two-phase continuous handoff units (only when no DM is enabled)
    bool systemdUnitsChanged = false;
    if (!st.hasDisplayManager && st.hasConsoleAutologin)
    {
        const std::string helperBin = ResolveInstalledHelperPath(root);
        if (!st.autologinUser.empty())
        {
            const std::string quitDrop =
                "# Managed by KohikoDE Boot Splash - release DRM master while retaining live splash framebuffer\n"
                "[Unit]\n"
                "Wants=kohiko-plymouth-finish.path kohiko-plymouth-fallback.timer\n"
                "\n"
                "[Service]\n"
                "ExecStart=\n"
                "ExecStart=-/usr/bin/plymouth deactivate\n";
            const std::string quitWaitDrop =
                "# Managed by KohikoDE Boot Splash - unblock getty@tty1 while splash awaits Xorg handoff\n"
                "[Unit]\n"
                "After=plymouth-quit.service\n"
                "\n"
                "[Service]\n"
                "ExecStart=\n"
                "ExecStart=-/bin/true\n";
            std::ostringstream gettyDrop;
            gettyDrop
                << "# Managed by KohikoDE Boot Splash - continuous graphical handoff on tty1\n"
                << "[Unit]\n"
                << "After=plymouth-quit.service\n"
                << "\n"
                << "[Service]\n"
                << "Type=simple\n"
                << "TTYReset=no\n"
                << "TTYVTDisallocate=no\n"
                << "ExecStartPre=-/usr/bin/install -d -m 0700 -o " << st.autologinUser << " /run/kohiko-bootsplash\n"
                << "ExecStartPre=-/usr/bin/rm -f /run/kohiko-bootsplash/ready /run/kohiko-bootsplash/failed\n"
                << "ExecStart=\n"
                << "ExecStart=-/usr/bin/agetty --autologin " << st.autologinUser << " --noclear --noissue %I $TERM\n"
                << "ExecStopPost=-" << helperBin << " finish-handoff --timeout\n";
            const std::string finishPath =
                "# Managed by KohikoDE Boot Splash - event-driven inotify handoff trigger\n"
                "[Unit]\n"
                "Description=Finish Plymouth handoff when KohikoDE graphical startup is ready\n"
                "ConditionPathExists=/run/plymouth/pid\n"
                "\n"
                "[Path]\n"
                "PathExists=/run/kohiko-bootsplash/ready\n"
                "PathExists=/run/kohiko-bootsplash/failed\n"
                "Unit=kohiko-plymouth-finish.service\n";
            const std::string finishSvc =
                "# Managed by KohikoDE Boot Splash - terminate Plymouth after graphical startup or failure\n"
                "[Unit]\n"
                "Description=Terminate Plymouth cleanly after KohikoDE graphical handoff\n"
                "ConditionPathExists=/run/plymouth/pid\n"
                "\n"
                "[Service]\n"
                "Type=oneshot\n"
                "ExecStart=-" + helperBin + " finish-handoff\n";
            const std::string fallbackTimer =
                "# Managed by KohikoDE Boot Splash - bounded fallback if graphical startup hangs\n"
                "[Unit]\n"
                "Description=Fallback timeout for KohikoDE Plymouth handoff\n"
                "ConditionPathExists=/run/plymouth/pid\n"
                "\n"
                "[Timer]\n"
                "OnActiveSec=20s\n"
                "AccuracySec=1s\n"
                "Unit=kohiko-plymouth-fallback.service\n";
            const std::string fallbackSvc =
                "# Managed by KohikoDE Boot Splash - restore console if graphical startup hangs\n"
                "[Unit]\n"
                "Description=Restore console if KohikoDE graphical handoff timed out\n"
                "ConditionPathExists=/run/plymouth/pid\n"
                "\n"
                "[Service]\n"
                "Type=oneshot\n"
                "ExecStart=-" + helperBin + " finish-handoff --timeout\n";

            if (!WriteTextAtomic(plymouthQuitDropIn, quitDrop, 0644, outMessage) ||
                !WriteTextAtomic(plymouthQuitWaitDropIn, quitWaitDrop, 0644, outMessage) ||
                !WriteTextAtomic(gettyHandoff, gettyDrop.str(), 0644, outMessage) ||
                !WriteTextAtomic(finishPathUnit, finishPath, 0644, outMessage) ||
                !WriteTextAtomic(finishServiceUnit, finishSvc, 0644, outMessage) ||
                !WriteTextAtomic(fallbackTimerUnit, fallbackTimer, 0644, outMessage) ||
                !WriteTextAtomic(fallbackServiceUnit, fallbackSvc, 0644, outMessage))
                return failAndRollback(outMessage);
        }
        else
        {
            const std::string quitDrop =
                "# Managed by KohikoDE Boot Splash - retain last splash frame for graphical handoff\n"
                "[Service]\n"
                "ExecStart=\n"
                "ExecStart=-/usr/bin/plymouth quit --retain-splash\n";
            std::ostringstream gettyDrop;
            gettyDrop
                << "# Managed by KohikoDE Boot Splash - continuous graphical handoff on tty1\n"
                << "[Unit]\n"
                << "After=plymouth-quit-wait.service\n"
                << "\n"
                << "[Service]\n"
                << "Type=simple\n"
                << "TTYReset=no\n"
                << "TTYVTDisallocate=no\n"
                << "ExecStopPost=-" << helperBin << " restore-vt tty1\n";
            if (!WriteTextAtomic(plymouthQuitDropIn, quitDrop, 0644, outMessage) ||
                !WriteTextAtomic(gettyHandoff, gettyDrop.str(), 0644, outMessage))
                return failAndRollback(outMessage);
            for (const auto& p : {plymouthQuitWaitDropIn, finishPathUnit, finishServiceUnit, fallbackTimerUnit, fallbackServiceUnit})
                fs::remove(p, ec);
        }
        systemdUnitsChanged = true;
    }
    else
    {
        for (const auto& p : {plymouthQuitDropIn, plymouthQuitWaitDropIn, gettyHandoff,
                              finishPathUnit, finishServiceUnit, fallbackTimerUnit, fallbackServiceUnit})
        {
            if (fs::exists(p, ec))
            {
                fs::remove(p, ec);
                systemdUnitsChanged = true;
            }
        }
    }
    if (systemdUnitsChanged && root == "/" && opts.mockBinDir.empty())
    {
        std::string systemctl = FindTool(opts, "systemctl");
        if (!systemctl.empty())
            ExecTool({systemctl, "daemon-reload"}, cmdOut, rc);
    }

    // Record final verified initramfs size/mtime stamps and mark transaction=complete.
    std::vector<std::string> verifiedStamps;
    for (const auto& img : targetImgs)
    {
        std::string stamp = FileStamp(img);
        if (!stamp.empty()) verifiedStamps.push_back(std::move(stamp));
    }

    if (!WriteTextAtomic(statePath,
                         WriteStateContent("complete", true, false, theme.id, theme.name,
                                           addedMkinit, addedTokens, verifiedStamps),
                         0644, outMessage))
        return failAndRollback(outMessage);

    fs::remove_all(prevThemeDir, ec);
    outMessage = "applied boot splash theme '" + theme.name + "' (all targeted kernels verified; reboot required)";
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

    ScopedFileLock lock;
    if (!lock.Acquire(ResolveRootPath(root, "/var/lib/kohiko/boot-splash.lock"), outMessage))
        return false;
    ScopedSignalGuard sigGuard;

    auto st = Probe(root);
    const fs::path statePath = ResolveRootPath(root, "/var/lib/kohiko/boot-splash-state.conf");
    const fs::path plymouthConf = ResolveRootPath(root, "/etc/plymouth/plymouthd.conf");
    const fs::path mkinitConf = ResolveRootPath(root, "/etc/mkinitcpio.conf");
    const fs::path dracutDropIn = ResolveRootPath(root, "/etc/dracut.conf.d/60-kohiko-bootsplash.conf");
    const fs::path grubDefault = ResolveRootPath(root, "/etc/default/grub");
    const fs::path plymouthQuitDropIn = ResolveRootPath(root, "/etc/systemd/system/plymouth-quit.service.d/60-kohiko-bootsplash.conf");
    const fs::path plymouthQuitWaitDropIn = ResolveRootPath(root, "/etc/systemd/system/plymouth-quit-wait.service.d/60-kohiko-bootsplash.conf");
    const fs::path gettyHandoff = ResolveRootPath(root, "/etc/systemd/system/getty@tty1.service.d/61-kohiko-plymouth-handoff.conf");
    const fs::path finishPathUnit = ResolveRootPath(root, "/etc/systemd/system/kohiko-plymouth-finish.path");
    const fs::path finishServiceUnit = ResolveRootPath(root, "/etc/systemd/system/kohiko-plymouth-finish.service");
    const fs::path fallbackTimerUnit = ResolveRootPath(root, "/etc/systemd/system/kohiko-plymouth-fallback.timer");
    const fs::path fallbackServiceUnit = ResolveRootPath(root, "/etc/systemd/system/kohiko-plymouth-fallback.service");
    const fs::path backupRoot = ResolveRootPath(root, "/var/lib/kohiko/boot-splash-backup");
    const fs::path backupDir = backupRoot / Timestamp();

    auto prevState = ReadState(statePath);
    bool removeHook = prevState["added_mkinitcpio_hook"] == "true";
    auto addedTokens = SplitChar(prevState["added_kernel_tokens"], ',');
    std::string preservedId = prevState["theme_id"];
    std::string preservedName = prevState["theme_name"];

    const auto presetsToBuild = (st.initramfs == "mkinitcpio")
        ? OrderedPresetsForEntries(st.linuxEntries, st.mkinitcpioPresets, st.bootloader == "grub")
        : std::vector<std::string>{};
    const auto targetImgs = TargetedInitramfsPaths(st, presetsToBuild);

    TransactionBackup backup;
    backup.dir = backupDir;
    if (!backup.CaptureFile(plymouthConf, outMessage) ||
        !backup.CaptureFile(statePath, outMessage) ||
        !backup.CaptureFile(plymouthQuitDropIn, outMessage) ||
        !backup.CaptureFile(plymouthQuitWaitDropIn, outMessage) ||
        !backup.CaptureFile(gettyHandoff, outMessage) ||
        !backup.CaptureFile(finishPathUnit, outMessage) ||
        !backup.CaptureFile(finishServiceUnit, outMessage) ||
        !backup.CaptureFile(fallbackTimerUnit, outMessage) ||
        !backup.CaptureFile(fallbackServiceUnit, outMessage))
        return false;
    if (st.initramfs == "mkinitcpio" && !backup.CaptureFile(mkinitConf, outMessage)) return false;
    if (st.initramfs == "dracut" && !backup.CaptureFile(dracutDropIn, outMessage)) return false;
    if (st.bootloader == "systemd-boot")
    {
        for (const auto& e : st.linuxEntries)
            if (!backup.CaptureFile(e.entryPath, outMessage)) return false;
    }
    else if (st.bootloader == "grub" && !backup.CaptureFile(grubDefault, outMessage)) return false;

    std::error_code ec;
    for (const auto& img : targetImgs)
    {
        if (removeHook && fs::is_regular_file(img, ec))
            backup.CaptureFile(img, outMessage, /*isInitramfs=*/true);
    }

    if (!backup.WriteManifest(outMessage)) return false;
    WriteTextAtomic(backupRoot / "latest", backupDir.string() + "\n", 0600, outMessage);

    auto failAndRollback = [&](const std::string& reason) -> bool {
        std::string rbErr;
        backup.RestoreAll(rbErr);
        outMessage = reason + " (rolled back previous boot configuration)";
        return false;
    };

    bool removedSystemd = false;
    for (const auto& p : {plymouthQuitDropIn, plymouthQuitWaitDropIn, gettyHandoff,
                          finishPathUnit, finishServiceUnit, fallbackTimerUnit, fallbackServiceUnit})
    {
        if (fs::exists(p, ec))
        {
            fs::remove(p, ec);
            removedSystemd = true;
        }
    }
    if (removedSystemd && root == "/" && opts.mockBinDir.empty())
    {
        std::string systemctl = FindTool(opts, "systemctl");
        if (!systemctl.empty())
        {
            std::string dummyOut;
            int dummyRc = 0;
            ExecTool({systemctl, "daemon-reload"}, dummyOut, dummyRc);
        }
    }

    std::string cmdOut;
    int rc = 0;
    if (st.bootloader == "systemd-boot")
    {
        for (const auto& entry : st.linuxEntries)
        {
            std::string orig = ReadText(entry.entryPath);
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
            if (changed && !WriteTextAtomic(entry.entryPath, oss.str(), 0644, outMessage))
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
                auto cmd = WrapWithInhibitor(opts, {tool, "-o", grubCfg.string()});
                if (!ExecTool(cmd, cmdOut, rc) || rc != 0)
                    return failAndRollback("grub-mkconfig failed: " + Utils::Trim(cmdOut));
            }
        }
    }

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
            if (st.initramfs == "mkinitcpio" && !presetsToBuild.empty())
            {
                for (const auto& presetName : presetsToBuild)
                {
                    auto cmd = WrapWithInhibitor(opts, {tool, "-p", presetName});
                    if (!ExecTool(cmd, cmdOut, rc) || rc != 0)
                        return failAndRollback("mkinitcpio -p " + presetName + " failed: " + Utils::Trim(cmdOut));
                }
            }
            else
            {
                std::vector<std::string> baseArgs = st.initramfs == "mkinitcpio"
                    ? std::vector<std::string>{tool, "-P"}
                    : std::vector<std::string>{tool, "--regenerate-all", "--force"};
                auto cmd = WrapWithInhibitor(opts, baseArgs);
                if (!ExecTool(cmd, cmdOut, rc) || rc != 0)
                    return failAndRollback("initramfs rebuild failed: " + Utils::Trim(cmdOut));
            }
        }
    }

    if (fs::exists(plymouthConf, ec))
    {
        if (!WriteTextAtomic(plymouthConf, "[Daemon]\nTheme=details\n", 0644, outMessage))
            return failAndRollback(outMessage);
    }

    if (!WriteTextAtomic(statePath,
                         WriteStateContent("complete", false, true, preservedId, preservedName, false, {}, {}),
                         0644, outMessage))
        return failAndRollback(outMessage);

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

    ScopedFileLock lock;
    if (!lock.Acquire(ResolveRootPath(root, "/var/lib/kohiko/boot-splash.lock"), outMessage))
        return false;

    fs::path latest = ResolveRootPath(root, "/var/lib/kohiko/boot-splash-backup/latest");
    std::string backupPath = Utils::Trim(ReadText(latest));
    if (backupPath.empty())
    {
        outMessage = "no boot splash backup snapshot found";
        return false;
    }
    bool restoredImages = false;
    if (!RestoreFromBackupDir(backupPath, restoredImages, outMessage))
        return false;

    // Only rebuild initramfs if the snapshot didn't already include backed-up images.
    if (!restoredImages)
    {
        auto st = Probe(root);
        if (st.initramfs == "mkinitcpio" || st.initramfs == "dracut")
        {
            std::string tool = FindTool(opts, st.initramfs);
            if (!tool.empty())
            {
                std::string cmdOut;
                int rc = 0;
                std::vector<std::string> baseArgs = st.initramfs == "mkinitcpio"
                    ? std::vector<std::string>{tool, "-P"}
                    : std::vector<std::string>{tool, "--regenerate-all", "--force"};
                auto cmd = WrapWithInhibitor(opts, baseArgs);
                ExecTool(cmd, cmdOut, rc);
            }
        }
    }
    return true;
}

bool BootSplashSystem::FinishHandoff(const BootSplashOptions& opts, bool timedOut, std::string& outMessage)
{
    const fs::path root = opts.root.empty() ? fs::path("/") : opts.root;
    if (::geteuid() == 0 && root != "/")
    {
        outMessage = "refusing custom --root while running privileged";
        return false;
    }

    std::error_code ec;
    const fs::path handoffDir = ResolveRootPath(root, "/run/kohiko-bootsplash");
    const fs::path readyFile = handoffDir / "ready";
    const fs::path failedFile = handoffDir / "failed";
    const bool ready = !timedOut && fs::is_regular_file(readyFile, ec) && !fs::exists(failedFile, ec);
    const std::string plymouth = FindTool(opts, "plymouth");
    std::string cmdOut;
    int rc = 0;

    if (ready)
    {
        if (!plymouth.empty())
            ExecTool({plymouth, "quit", "--retain-splash"}, cmdOut, rc);
        fs::remove(readyFile, ec);
        outMessage = "completed retained splash handoff";
        return true;
    }

    if (!plymouth.empty())
        ExecTool({plymouth, "quit"}, cmdOut, rc);
    fs::remove(readyFile, ec);
    fs::remove(failedFile, ec);
    if (root == "/" && opts.mockBinDir.empty())
    {
        std::string vtMsg;
        RestoreVt("tty1", vtMsg);
    }
    outMessage = "terminated splash and restored console";
    return true;
}

bool BootSplashSystem::RestoreVt(const std::string& ttyName, std::string& outMessage)
{
    if (!IsSafeTtyName(ttyName))
    {
        outMessage = "invalid tty name (expected tty1..ttyN): " + ttyName;
        return false;
    }

    const std::string devPath = "/dev/" + ttyName;
    int fd = ::open(devPath.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0)
    {
        outMessage = "cannot open " + devPath + ": " + std::strerror(errno);
        return false;
    }

    int mode = 0;
    bool changedMode = false;
    if (::ioctl(fd, KDGETMODE, &mode) != 0)
    {
        int err = errno;
        ::close(fd);
        outMessage = "KDGETMODE failed on " + devPath + ": " + std::strerror(err);
        return false;
    }
    if (mode != KD_TEXT)
    {
        if (::ioctl(fd, KDSETMODE, KD_TEXT) != 0)
        {
            int err = errno;
            ::close(fd);
            outMessage = "KDSETMODE(KD_TEXT) failed on " + devPath + ": " + std::strerror(err);
            return false;
        }
        changedMode = true;
    }

    long kbMode = 0;
    if (::ioctl(fd, KDGKBMODE, &kbMode) == 0 &&
        (kbMode == K_RAW || kbMode == K_MEDIUMRAW || kbMode == K_OFF))
    {
        if (::ioctl(fd, KDSKBMODE, K_UNICODE) != 0)
            ::ioctl(fd, KDSKBMODE, K_XLATE);
    }

    // Restore cursor visibility after graphics mode exit.
    static constexpr char kShowCursor[] = "\033[?25h";
    ssize_t ignored = ::write(fd, kShowCursor, sizeof(kShowCursor) - 1);
    (void)ignored;
    ::close(fd);
    outMessage = changedMode ? ("restored " + devPath + " to KD_TEXT") : (devPath + " already in KD_TEXT");
    return true;
}

} // namespace Kohiko
