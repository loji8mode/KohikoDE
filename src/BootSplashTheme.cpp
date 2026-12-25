#include "BootSplashTheme.h"

#include "Utils.h"
#include "Xdg.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <locale>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <variant>
#include <vector>

namespace Kohiko
{
namespace
{
namespace fs = std::filesystem;

// --- Strict minimal JSON parser (no external dependency) ---------------------

struct JsonVal;
using JsonArr = std::vector<JsonVal>;
using JsonObj = std::map<std::string, JsonVal>;
struct JsonVal
{
    std::variant<std::nullptr_t, bool, double, std::string, JsonArr, JsonObj> v = nullptr;

    bool IsObj() const { return std::holds_alternative<JsonObj>(v); }
    bool IsArr() const { return std::holds_alternative<JsonArr>(v); }
    bool IsStr() const { return std::holds_alternative<std::string>(v); }
    bool IsNum() const { return std::holds_alternative<double>(v); }
    bool IsBool() const { return std::holds_alternative<bool>(v); }

    const JsonObj* AsObj() const { return std::get_if<JsonObj>(&v); }
    const JsonArr* AsArr() const { return std::get_if<JsonArr>(&v); }
    const std::string* AsStr() const { return std::get_if<std::string>(&v); }
    const double* AsNum() const { return std::get_if<double>(&v); }
};

class JsonParser
{
public:
    explicit JsonParser(const std::string& input) : m_in(input) {}

    bool Parse(JsonVal& out, std::string& err)
    {
        SkipWs();
        if (!ParseValue(out, 0, err))
            return false;
        SkipWs();
        if (m_pos != m_in.size())
        {
            err = "unexpected trailing characters in theme.json";
            return false;
        }
        return true;
    }

private:
    void SkipWs()
    {
        while (m_pos < m_in.size() &&
               (m_in[m_pos] == ' ' || m_in[m_pos] == '\t' ||
                m_in[m_pos] == '\n' || m_in[m_pos] == '\r'))
            ++m_pos;
    }

    static void AppendUtf8(std::string& out, std::uint32_t cp)
    {
        if (cp <= 0x7F)
            out.push_back(static_cast<char>(cp));
        else if (cp <= 0x7FF)
        {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
        else if (cp <= 0xFFFF)
        {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
        else
        {
            out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }

    bool ParseHex4(std::uint32_t& out)
    {
        if (m_pos + 4 > m_in.size()) return false;
        out = 0;
        for (int i = 0; i < 4; ++i)
        {
            char c = m_in[m_pos++];
            out <<= 4;
            if (c >= '0' && c <= '9') out |= static_cast<std::uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') out |= static_cast<std::uint32_t>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') out |= static_cast<std::uint32_t>(c - 'A' + 10);
            else return false;
        }
        return true;
    }

    bool ParseString(std::string& out, std::string& err)
    {
        if (m_pos >= m_in.size() || m_in[m_pos] != '"')
        {
            err = "expected JSON string";
            return false;
        }
        ++m_pos;
        out.clear();
        while (m_pos < m_in.size())
        {
            char c = m_in[m_pos++];
            if (c == '"') return true;
            if (static_cast<unsigned char>(c) < 0x20)
            {
                err = "control character inside JSON string";
                return false;
            }
            if (c == '\\')
            {
                if (m_pos >= m_in.size())
                {
                    err = "unterminated escape sequence in JSON string";
                    return false;
                }
                char esc = m_in[m_pos++];
                switch (esc)
                {
                    case '"': case '\\': case '/': out.push_back(esc); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u':
                    {
                        std::uint32_t cp = 0;
                        if (!ParseHex4(cp))
                        {
                            err = "invalid \\u escape in JSON string";
                            return false;
                        }
                        if (cp == 0)
                        {
                            err = "NUL byte forbidden in JSON string";
                            return false;
                        }
                        AppendUtf8(out, cp);
                        break;
                    }
                    default:
                        err = "invalid escape in JSON string";
                        return false;
                }
            }
            else
            {
                out.push_back(c);
            }
            if (out.size() > 8192)
            {
                err = "JSON string exceeds maximum length";
                return false;
            }
        }
        err = "unterminated JSON string";
        return false;
    }

    bool ParseNumber(double& out, std::string& err)
    {
        std::size_t start = m_pos;
        if (m_pos < m_in.size() && m_in[m_pos] == '-') ++m_pos;
        if (m_pos >= m_in.size() || !std::isdigit(static_cast<unsigned char>(m_in[m_pos])))
        {
            err = "invalid JSON number";
            return false;
        }
        while (m_pos < m_in.size() && std::isdigit(static_cast<unsigned char>(m_in[m_pos]))) ++m_pos;
        if (m_pos < m_in.size() && m_in[m_pos] == '.')
        {
            ++m_pos;
            if (m_pos >= m_in.size() || !std::isdigit(static_cast<unsigned char>(m_in[m_pos])))
            {
                err = "invalid JSON fraction";
                return false;
            }
            while (m_pos < m_in.size() && std::isdigit(static_cast<unsigned char>(m_in[m_pos]))) ++m_pos;
        }
        if (m_pos < m_in.size() && (m_in[m_pos] == 'e' || m_in[m_pos] == 'E'))
        {
            ++m_pos;
            if (m_pos < m_in.size() && (m_in[m_pos] == '+' || m_in[m_pos] == '-')) ++m_pos;
            if (m_pos >= m_in.size() || !std::isdigit(static_cast<unsigned char>(m_in[m_pos])))
            {
                err = "invalid JSON exponent";
                return false;
            }
            while (m_pos < m_in.size() && std::isdigit(static_cast<unsigned char>(m_in[m_pos]))) ++m_pos;
        }
        std::string token = m_in.substr(start, m_pos - start);
        std::istringstream iss(token);
        iss.imbue(std::locale::classic());
        if (!(iss >> out) || !std::isfinite(out))
        {
            err = "non-finite JSON number";
            return false;
        }
        return true;
    }

    bool ParseValue(JsonVal& out, int depth, std::string& err)
    {
        if (depth > 16)
        {
            err = "theme.json nesting depth exceeded";
            return false;
        }
        SkipWs();
        if (m_pos >= m_in.size())
        {
            err = "unexpected end of theme.json";
            return false;
        }
        char c = m_in[m_pos];
        if (c == '{')
        {
            ++m_pos;
            JsonObj obj;
            SkipWs();
            if (m_pos < m_in.size() && m_in[m_pos] == '}') { ++m_pos; out.v = std::move(obj); return true; }
            while (true)
            {
                SkipWs();
                std::string key;
                if (!ParseString(key, err)) return false;
                SkipWs();
                if (m_pos >= m_in.size() || m_in[m_pos] != ':') { err = "expected ':' in theme.json"; return false; }
                ++m_pos;
                JsonVal val;
                if (!ParseValue(val, depth + 1, err)) return false;
                obj[key] = std::move(val);
                if (obj.size() > 64) { err = "JSON object has too many keys"; return false; }
                SkipWs();
                if (m_pos < m_in.size() && m_in[m_pos] == ',') { ++m_pos; continue; }
                if (m_pos < m_in.size() && m_in[m_pos] == '}') { ++m_pos; out.v = std::move(obj); return true; }
                err = "expected ',' or '}' in theme.json";
                return false;
            }
        }
        if (c == '[')
        {
            ++m_pos;
            JsonArr arr;
            SkipWs();
            if (m_pos < m_in.size() && m_in[m_pos] == ']') { ++m_pos; out.v = std::move(arr); return true; }
            while (true)
            {
                JsonVal val;
                if (!ParseValue(val, depth + 1, err)) return false;
                arr.push_back(std::move(val));
                if (arr.size() > BootSplashTheme::kMaxFrames + 16) { err = "JSON array too large"; return false; }
                SkipWs();
                if (m_pos < m_in.size() && m_in[m_pos] == ',') { ++m_pos; continue; }
                if (m_pos < m_in.size() && m_in[m_pos] == ']') { ++m_pos; out.v = std::move(arr); return true; }
                err = "expected ',' or ']' in theme.json";
                return false;
            }
        }
        if (c == '"')
        {
            std::string s;
            if (!ParseString(s, err)) return false;
            out.v = std::move(s);
            return true;
        }
        if (c == 't' && m_in.compare(m_pos, 4, "true") == 0) { m_pos += 4; out.v = true; return true; }
        if (c == 'f' && m_in.compare(m_pos, 5, "false") == 0) { m_pos += 5; out.v = false; return true; }
        if (c == 'n' && m_in.compare(m_pos, 4, "null") == 0) { m_pos += 4; out.v = nullptr; return true; }
        if (c == '-' || std::isdigit(static_cast<unsigned char>(c)))
        {
            double n = 0.0;
            if (!ParseNumber(n, err)) return false;
            out.v = n;
            return true;
        }
        err = "invalid JSON value in theme.json";
        return false;
    }

    const std::string& m_in;
    std::size_t m_pos = 0;
};

// --- Helpers -----------------------------------------------------------------

bool IsHexColor(const std::string& s)
{
    if (s.size() != 7 || s[0] != '#') return false;
    for (std::size_t i = 1; i < 7; ++i)
        if (!std::isxdigit(static_cast<unsigned char>(s[i]))) return false;
    return true;
}

bool ParseHexRgb(const std::string& s, double& r, double& g, double& b)
{
    if (!IsHexColor(s)) return false;
    auto nib = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        return c - 'A' + 10;
    };
    r = (nib(s[1]) * 16 + nib(s[2])) / 255.0;
    g = (nib(s[3]) * 16 + nib(s[4])) / 255.0;
    b = (nib(s[5]) * 16 + nib(s[6])) / 255.0;
    return true;
}

bool HasControlChars(const std::string& s)
{
    for (unsigned char c : s)
        if (c < 0x20 || c == 0x7F) return true;
    return false;
}

bool IsAllowedExtension(const std::string& rel)
{
    if (rel == "theme.json") return true;
    if (rel.size() > 4 && rel.compare(rel.size() - 4, 4, ".png") == 0)
        return true;
    return false;
}

bool ReadPngIhdrNoFollow(const fs::path& path, std::uint32_t& outW, std::uint32_t& outH, std::string& err)
{
    int fd = ::open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0)
    {
        err = "cannot open PNG safely: " + path.filename().string();
        return false;
    }
    struct stat st{};
    if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode))
    {
        ::close(fd);
        err = "PNG entry is not a regular file: " + path.filename().string();
        return false;
    }
    std::array<unsigned char, 24> hdr{};
    std::size_t got = 0;
    while (got < hdr.size())
    {
        ssize_t n = ::read(fd, hdr.data() + got, hdr.size() - got);
        if (n <= 0) break;
        got += static_cast<std::size_t>(n);
    }
    ::close(fd);
    static constexpr unsigned char kSig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    if (got < 24 || std::memcmp(hdr.data(), kSig, 8) != 0 ||
        std::memcmp(hdr.data() + 12, "IHDR", 4) != 0)
    {
        err = "invalid or corrupt PNG header: " + path.filename().string();
        return false;
    }
    auto be32 = [&](std::size_t off) -> std::uint32_t {
        return (std::uint32_t(hdr[off]) << 24) |
               (std::uint32_t(hdr[off + 1]) << 16) |
               (std::uint32_t(hdr[off + 2]) << 8) |
               std::uint32_t(hdr[off + 3]);
    };
    std::uint32_t chunkLen = be32(8);
    if (chunkLen != 13)
    {
        err = "invalid PNG IHDR length: " + path.filename().string();
        return false;
    }
    outW = be32(16);
    outH = be32(20);
    if (outW == 0 || outH == 0)
    {
        err = "zero-sized PNG: " + path.filename().string();
        return false;
    }
    return true;
}

bool ReadFileNoFollow(const fs::path& path, std::size_t maxBytes, std::string& out, std::string& err)
{
    int fd = ::open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0)
    {
        err = "cannot open " + path.filename().string() + " safely";
        return false;
    }
    struct stat st{};
    if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode))
    {
        ::close(fd);
        err = path.filename().string() + " is not a regular file";
        return false;
    }
    if (static_cast<std::uint64_t>(st.st_size) > maxBytes)
    {
        ::close(fd);
        err = path.filename().string() + " exceeds size limit";
        return false;
    }
    out.clear();
    out.reserve(static_cast<std::size_t>(st.st_size));
    char buf[4096];
    while (true)
    {
        ssize_t n = ::read(fd, buf, sizeof(buf));
        if (n < 0)
        {
            if (errno == EINTR) continue;
            ::close(fd);
            err = "read error on " + path.filename().string();
            return false;
        }
        if (n == 0) break;
        if (out.size() + static_cast<std::size_t>(n) > maxBytes)
        {
            ::close(fd);
            err = path.filename().string() + " exceeds size limit";
            return false;
        }
        out.append(buf, static_cast<std::size_t>(n));
    }
    ::close(fd);
    return true;
}

bool WalkAndValidateFiles(
    const fs::path& root,
    std::set<std::string>& outRelFiles,
    std::string& err)
{
    std::size_t fileCount = 0;
    std::uint64_t totalBytes = 0;
    std::vector<fs::path> stack;
    stack.reserve(8);
    stack.push_back(root);
    while (!stack.empty())
    {
        fs::path dirPath = stack.back();
        stack.pop_back();
        int dfd = ::open(dirPath.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (dfd < 0)
        {
            err = "cannot open theme directory safely (symlinks are forbidden)";
            return false;
        }
        DIR* dir = ::fdopendir(dfd);
        if (!dir)
        {
            ::close(dfd);
            err = "cannot read theme directory";
            return false;
        }
        while (struct dirent* ent = ::readdir(dir))
        {
            std::string name(ent->d_name);
            if (name == "." || name == "..") continue;
            if (name.empty() || name[0] == '.')
            {
                ::closedir(dir);
                err = "hidden dotfile rejected in theme: " + name;
                return false;
            }
            struct stat st{};
            if (::fstatat(dfd, name.c_str(), &st, AT_SYMLINK_NOFOLLOW) != 0)
            {
                ::closedir(dir);
                err = "cannot stat theme entry: " + name;
                return false;
            }
            if (S_ISLNK(st.st_mode))
            {
                ::closedir(dir);
                err = "symlink rejected in theme: " + name;
                return false;
            }
            fs::path child = dirPath / name;
            std::string rel = fs::relative(child, root).generic_string();
            if (!BootSplashThemeEngine::IsSafeRelativePath(rel))
            {
                ::closedir(dir);
                err = "unsafe path rejected in theme: " + rel;
                return false;
            }
            if (S_ISDIR(st.st_mode))
            {
                stack.push_back(child);
                continue;
            }
            if (!S_ISREG(st.st_mode))
            {
                ::closedir(dir);
                err = "non-regular file rejected in theme: " + rel;
                return false;
            }
            if ((st.st_mode & 0111) != 0)
            {
                ::closedir(dir);
                err = "executable file rejected in theme: " + rel;
                return false;
            }
            if (!IsAllowedExtension(rel))
            {
                ::closedir(dir);
                err = "disallowed file type rejected in theme: " + rel;
                return false;
            }
            ++fileCount;
            if (fileCount > BootSplashTheme::kMaxFileCount)
            {
                ::closedir(dir);
                err = "theme exceeds maximum file count (" + std::to_string(BootSplashTheme::kMaxFileCount) + ")";
                return false;
            }
            totalBytes += static_cast<std::uint64_t>(st.st_size);
            if (totalBytes > BootSplashTheme::kMaxTotalBytes)
            {
                ::closedir(dir);
                err = "theme exceeds maximum total size (16 MiB)";
                return false;
            }
            outRelFiles.insert(rel);
        }
        ::closedir(dir);
    }
    return true;
}

bool RunCapture(const std::vector<std::string>& args, std::string& out, int& exitCode)
{
    int pipeFd[2];
    if (::pipe(pipeFd) != 0) return false;
    pid_t pid = ::fork();
    if (pid < 0)
    {
        ::close(pipeFd[0]);
        ::close(pipeFd[1]);
        return false;
    }
    if (pid == 0)
    {
        ::close(pipeFd[0]);
        ::dup2(pipeFd[1], STDOUT_FILENO);
        ::dup2(pipeFd[1], STDERR_FILENO);
        ::close(pipeFd[1]);
        std::vector<char*> argv;
        argv.reserve(args.size() + 1);
        for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(nullptr);
        ::execvp(argv[0], argv.data());
        ::_exit(127);
    }
    ::close(pipeFd[1]);
    out.clear();
    char buf[4096];
    while (true)
    {
        ssize_t n = ::read(pipeFd[0], buf, sizeof(buf));
        if (n < 0)
        {
            if (errno == EINTR) continue;
            break;
        }
        if (n == 0) break;
        if (out.size() < 512 * 1024)
            out.append(buf, static_cast<std::size_t>(n));
    }
    ::close(pipeFd[0]);
    int status = 0;
    while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    exitCode = WIFEXITED(status) ? WEXITSTATUS(status) : 128;
    return true;
}

bool IsArchivePath(const fs::path& p)
{
    std::string name = Utils::Lower(p.filename().string());
    return name.ends_with(".tar.gz") || name.ends_with(".tgz") ||
           name.ends_with(".tar") || name.ends_with(".zip");
}

bool ValidateArchiveListing(const std::string& listing, std::string& err)
{
    std::istringstream iss(listing);
    std::string line;
    std::size_t count = 0;
    std::uint64_t totalBytes = 0;
    while (std::getline(iss, line))
    {
        if (line.empty()) continue;
        // bsdtar -tvf format: perms links owner group size month day time name...
        if (line.size() < 10) continue;
        char type = line[0];
        if (type == 'l' || type == 'h')
        {
            err = "archive contains symlink or hardlink entry";
            return false;
        }
        if (type != '-' && type != 'd')
        {
            err = "archive contains special device or unsupported entry";
            return false;
        }
        bool isExec = (line[3] == 'x' || line[6] == 'x' || line[9] == 'x');
        std::istringstream ls(line);
        std::string perms, links, owner, group, sizeStr, mon, day, timeTok;
        if (!(ls >> perms >> links >> owner >> group >> sizeStr >> mon >> day >> timeTok))
            continue;
        std::string name;
        std::getline(ls, name);
        if (!name.empty() && name[0] == ' ') name.erase(0, 1);
        if (name.empty()) continue;
        if (name.find(" -> ") != std::string::npos)
        {
            err = "archive contains link target entry";
            return false;
        }
        while (name.size() > 2 && name.compare(0, 2, "./") == 0) name.erase(0, 2);
        while (!name.empty() && name.back() == '/') name.pop_back();
        if (name.empty() || name == ".") continue;
        if (!BootSplashThemeEngine::IsSafeRelativePath(name))
        {
            err = "unsafe archive entry path: " + name;
            return false;
        }
        if (type == '-')
        {
            if (isExec)
            {
                err = "executable archive entry rejected: " + name;
                return false;
            }
            std::string base = fs::path(name).filename().string();
            if (base.empty() || base[0] == '.')
            {
                err = "hidden file rejected in archive: " + name;
                return false;
            }
            if (!IsAllowedExtension(base))
            {
                err = "disallowed file type in archive: " + name;
                return false;
            }
            std::uint64_t sz = 0;
            try { sz = std::stoull(sizeStr); } catch (...) { sz = 0; }
            ++count;
            totalBytes += sz;
            if (count > BootSplashTheme::kMaxFileCount)
            {
                err = "archive exceeds maximum file count";
                return false;
            }
            if (totalBytes > BootSplashTheme::kMaxTotalBytes)
            {
                err = "archive exceeds maximum uncompressed size (16 MiB)";
                return false;
            }
        }
    }
    return true;
}

bool CopyTreeNoFollow(const fs::path& src, const fs::path& dst, std::string& err)
{
    std::error_code ec;
    fs::create_directories(dst, ec);
    if (ec) { err = "cannot create destination directory"; return false; }
    ::chmod(dst.c_str(), 0755);

    std::vector<fs::path> stack;
    stack.reserve(8);
    stack.push_back(src);
    while (!stack.empty())
    {
        fs::path cur = stack.back();
        stack.pop_back();
        int dfd = ::open(cur.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (dfd < 0) { err = "cannot read source directory safely"; return false; }
        DIR* dir = ::fdopendir(dfd);
        if (!dir) { ::close(dfd); err = "fdopendir failed"; return false; }
        while (struct dirent* ent = ::readdir(dir))
        {
            std::string name(ent->d_name);
            if (name == "." || name == "..") continue;
            struct stat st{};
            if (::fstatat(dfd, name.c_str(), &st, AT_SYMLINK_NOFOLLOW) != 0 || S_ISLNK(st.st_mode))
            {
                ::closedir(dir);
                err = "symlink rejected while copying: " + name;
                return false;
            }
            fs::path sChild = cur / name;
            fs::path rel = fs::relative(sChild, src);
            fs::path dChild = dst / rel;
            if (S_ISDIR(st.st_mode))
            {
                fs::create_directories(dChild, ec);
                ::chmod(dChild.c_str(), 0755);
                stack.push_back(sChild);
            }
            else if (S_ISREG(st.st_mode))
            {
                if (!BootSplashThemeEngine::CopyFileNoFollow(sChild, dChild, 0644, err))
                {
                    ::closedir(dir);
                    return false;
                }
            }
        }
        ::closedir(dir);
    }
    return true;
}

std::string FmtDouble(double v)
{
    std::ostringstream oss;
    oss.imbue(std::locale::classic());
    oss << std::fixed << std::setprecision(4) << v;
    return oss.str();
}

std::string FlatAssetName(const std::string& relPath)
{
    std::string out;
    out.reserve(relPath.size());
    for (char c : relPath)
        out.push_back(c == '/' ? '_' : c);
    return out;
}

std::string GetStr(const JsonObj& o, const char* k, const std::string& def = {})
{
    if (auto it = o.find(k); it != o.end())
        if (auto* s = it->second.AsStr()) return *s;
    return def;
}

double GetNum(const JsonObj& o, const char* k, double def)
{
    if (auto it = o.find(k); it != o.end())
        if (auto* n = it->second.AsNum()) return *n;
    return def;
}

std::string PowerExpr(double power)
{
    if (power <= 1.25) return "w";
    if (power <= 1.75) return "w * Math.Sqrt(w)";
    if (power <= 2.25) return "w * w";
    if (power <= 2.75) return "w * w * Math.Sqrt(w)";
    if (power <= 3.5)  return "w * w * w";
    return "w * w * w * w";
}

} // namespace

bool BootSplashThemeEngine::IsValidThemeId(const std::string& id)
{
    if (id.empty() || id.size() > 48) return false;
    if (!std::isalnum(static_cast<unsigned char>(id[0]))) return false;
    for (unsigned char c : id)
    {
        if (!(std::islower(c) || std::isdigit(c) || c == '-' || c == '_'))
            return false;
    }
    return true;
}

bool BootSplashThemeEngine::IsSafeRelativePath(const std::string& relPath)
{
    if (relPath.empty() || relPath.size() > 240) return false;
    if (HasControlChars(relPath)) return false;
    if (relPath[0] == '/' || relPath.find('\\') != std::string::npos) return false;
    std::size_t start = 0;
    while (start <= relPath.size())
    {
        std::size_t slash = relPath.find('/', start);
        std::string seg = relPath.substr(start, slash == std::string::npos ? relPath.size() - start : slash - start);
        if (seg.empty() || seg == "." || seg == ".." || seg[0] == '.')
            return false;
        if (slash == std::string::npos) break;
        start = slash + 1;
    }
    return true;
}

bool BootSplashThemeEngine::CopyFileNoFollow(
    const fs::path& src,
    const fs::path& dst,
    std::uint32_t mode,
    std::string& outError)
{
    int inFd = ::open(src.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (inFd < 0) { outError = "cannot open source file safely: " + src.filename().string(); return false; }
    struct stat st{};
    if (::fstat(inFd, &st) != 0 || !S_ISREG(st.st_mode))
    {
        ::close(inFd);
        outError = "source is not a regular file: " + src.filename().string();
        return false;
    }
    int outFd = ::open(dst.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, mode);
    if (outFd < 0)
    {
        ::close(inFd);
        outError = "cannot create destination file: " + dst.filename().string();
        return false;
    }
    char buf[8192];
    while (true)
    {
        ssize_t n = ::read(inFd, buf, sizeof(buf));
        if (n < 0) { if (errno == EINTR) continue; ::close(inFd); ::close(outFd); outError = "read failed"; return false; }
        if (n == 0) break;
        ssize_t off = 0;
        while (off < n)
        {
            ssize_t w = ::write(outFd, buf + off, static_cast<std::size_t>(n - off));
            if (w < 0) { if (errno == EINTR) continue; ::close(inFd); ::close(outFd); outError = "write failed"; return false; }
            off += w;
        }
    }
    ::fchmod(outFd, mode);
    ::close(inFd);
    ::close(outFd);
    return true;
}

bool BootSplashThemeEngine::LoadAndValidate(
    const fs::path& themeDir,
    bool builtIn,
    BootSplashTheme& outTheme,
    std::string& outError)
{
    outTheme = {};
    struct stat rootSt{};
    if (::lstat(themeDir.c_str(), &rootSt) != 0 || !S_ISDIR(rootSt.st_mode))
    {
        outError = "theme directory does not exist or is a symlink";
        return false;
    }

    std::set<std::string> relFiles;
    if (!WalkAndValidateFiles(themeDir, relFiles, outError))
        return false;
    if (!relFiles.contains("theme.json"))
    {
        outError = "missing theme.json";
        return false;
    }

    std::string jsonText;
    if (!ReadFileNoFollow(themeDir / "theme.json", BootSplashTheme::kMaxManifestBytes, jsonText, outError))
        return false;
    JsonVal rootVal;
    if (!JsonParser(jsonText).Parse(rootVal, outError) || !rootVal.IsObj())
    {
        if (outError.empty()) outError = "theme.json root must be an object";
        return false;
    }
    const JsonObj& root = *rootVal.AsObj();

    int schema = static_cast<int>(GetNum(root, "schema_version", 0));
    if (schema != BootSplashTheme::kSchemaVersion)
    {
        outError = "unsupported schema_version (expected 1)";
        return false;
    }
    outTheme.schemaVersion = schema;
    outTheme.id = GetStr(root, "id");
    if (!IsValidThemeId(outTheme.id))
    {
        outError = "invalid theme id (use lowercase letters, digits, '-' or '_')";
        return false;
    }
    outTheme.name = GetStr(root, "name", outTheme.id);
    outTheme.author = GetStr(root, "author", "Unknown");
    outTheme.version = GetStr(root, "version", "1.0.0");
    outTheme.description = GetStr(root, "description");
    if (HasControlChars(outTheme.name) || HasControlChars(outTheme.author) ||
        HasControlChars(outTheme.version) || HasControlChars(outTheme.description))
    {
        outError = "control characters forbidden in theme metadata";
        return false;
    }

    std::uint64_t decodedBytes = 0;
    auto checkAsset = [&](const std::string& rel, std::uint32_t maxW, std::uint32_t maxH) -> bool {
        if (!IsSafeRelativePath(rel) || !relFiles.contains(rel))
        {
            outError = "referenced PNG asset missing or unsafe: " + rel;
            return false;
        }
        std::uint32_t w = 0, h = 0;
        if (!ReadPngIhdrNoFollow(themeDir / rel, w, h, outError))
            return false;
        if (w > maxW || h > maxH)
        {
            outError = "PNG exceeds maximum dimensions (" + std::to_string(maxW) + "x" + std::to_string(maxH) + "): " + rel;
            return false;
        }
        decodedBytes += std::uint64_t(w) * std::uint64_t(h) * 4ULL;
        if (decodedBytes > BootSplashTheme::kMaxDecodedRgbaBytes)
        {
            outError = "theme decoded image memory exceeds 64 MiB limit";
            return false;
        }
        return true;
    };

    // background
    if (auto it = root.find("background"); it != root.end() && it->second.IsObj())
    {
        const JsonObj& bg = *it->second.AsObj();
        outTheme.bgMode = GetStr(bg, "mode", "static");
        if (outTheme.bgMode != "static" && outTheme.bgMode != "ambient")
        {
            outError = "invalid background.mode (expected 'static' or 'ambient')";
            return false;
        }
        outTheme.bgColor = GetStr(bg, "color", "#101019");
        if (!IsHexColor(outTheme.bgColor))
        {
            outError = "invalid background.color (expected #RRGGBB)";
            return false;
        }
        outTheme.bgScale = GetStr(bg, "scale", "cover");
        if (outTheme.bgScale != "cover" && outTheme.bgScale != "contain" &&
            outTheme.bgScale != "stretch" && outTheme.bgScale != "center")
        {
            outError = "invalid background.scale";
            return false;
        }
        outTheme.bgFps = std::clamp(static_cast<int>(GetNum(bg, "fps", 15)), 1, 60);
        outTheme.bgPeriodMs = std::clamp(static_cast<int>(GetNum(bg, "period_ms", 9000)), 500, 60000);
        outTheme.bgImage = GetStr(bg, "image");
        if (!outTheme.bgImage.empty() && !checkAsset(outTheme.bgImage, BootSplashTheme::kMaxBgDimW, BootSplashTheme::kMaxBgDimH))
            return false;
        if (auto git = bg.find("glows"); git != bg.end() && git->second.IsArr())
        {
            const JsonArr& glows = *git->second.AsArr();
            if (glows.size() > BootSplashTheme::kMaxGlows)
            {
                outError = "too many background glows (max 4)";
                return false;
            }
            for (const auto& gv : glows)
            {
                if (!gv.IsObj()) { outError = "glow entry must be an object"; return false; }
                const JsonObj& go = *gv.AsObj();
                BootSplashGlowSpec spec;
                spec.image = GetStr(go, "image");
                spec.width = std::clamp(GetNum(go, "width", 640.0), 16.0, 2048.0);
                spec.height = std::clamp(GetNum(go, "height", 500.0), 16.0, 2048.0);
                spec.orbitX = std::clamp(GetNum(go, "orbit_x", 0.0), -640.0, 640.0);
                spec.orbitY = std::clamp(GetNum(go, "orbit_y", 0.0), -360.0, 360.0);
                spec.phase = GetNum(go, "phase", 0.0);
                if (!checkAsset(spec.image, BootSplashTheme::kMaxOverlayDimW, BootSplashTheme::kMaxOverlayDimH))
                    return false;
                outTheme.glows.push_back(std::move(spec));
            }
        }
    }

    // wordmark
    if (auto it = root.find("wordmark"); it != root.end() && it->second.IsObj())
    {
        const JsonObj& wm = *it->second.AsObj();
        outTheme.wordmarkImage = GetStr(wm, "image");
        outTheme.wordmarkScale = std::clamp(GetNum(wm, "scale", 0.5), 0.1, 4.0);
        outTheme.wordmarkOffsetX = std::clamp(GetNum(wm, "offset_x", 0.0), -320.0, 320.0);
        outTheme.wordmarkOffsetY = std::clamp(GetNum(wm, "offset_y", 0.0), -180.0, 180.0);
        if (!outTheme.wordmarkImage.empty() &&
            !checkAsset(outTheme.wordmarkImage, BootSplashTheme::kMaxOverlayDimW, BootSplashTheme::kMaxOverlayDimH))
            return false;
    }

    // animation
    if (auto it = root.find("animation"); it != root.end() && it->second.IsObj())
    {
        const JsonObj& anim = *it->second.AsObj();
        outTheme.animMode = GetStr(anim, "mode", "none");
        if (outTheme.animMode != "none" && outTheme.animMode != "bsp_tiles" && outTheme.animMode != "frames")
        {
            outError = "invalid animation.mode (expected 'none', 'bsp_tiles', or 'frames')";
            return false;
        }
        outTheme.animFps = std::clamp(static_cast<int>(GetNum(anim, "fps", 30)), 1, 60);
        outTheme.animPeriodMs = std::clamp(static_cast<int>(GetNum(anim, "period_ms", 2800)), 300, 30000);
        outTheme.minOpacity = std::clamp(GetNum(anim, "min_opacity", 0.18), 0.0, 1.0);
        outTheme.maxOpacity = std::clamp(GetNum(anim, "max_opacity", 1.0), outTheme.minOpacity, 1.0);
        outTheme.phaseStep = std::clamp(GetNum(anim, "phase_step", 1.5), 0.0, 6.2832);
        outTheme.power = std::clamp(GetNum(anim, "power", 1.5), 0.5, 6.0);
        outTheme.framesOffsetX = std::clamp(GetNum(anim, "offset_x", 0.0), -320.0, 320.0);
        outTheme.framesOffsetY = std::clamp(GetNum(anim, "offset_y", 30.0), -180.0, 180.0);
        outTheme.framesWidth = std::clamp(GetNum(anim, "width", 48.0), 4.0, 320.0);
        outTheme.framesHeight = std::clamp(GetNum(anim, "height", 48.0), 4.0, 320.0);

        if (outTheme.animMode == "bsp_tiles")
        {
            auto tit = anim.find("tiles");
            if (tit == anim.end() || !tit->second.IsArr())
            {
                outError = "animation.tiles array required for bsp_tiles mode";
                return false;
            }
            const JsonArr& tiles = *tit->second.AsArr();
            if (tiles.empty() || tiles.size() > BootSplashTheme::kMaxTiles)
            {
                outError = "animation.tiles must contain 1..8 entries";
                return false;
            }
            for (const auto& tv : tiles)
            {
                if (!tv.IsObj()) { outError = "tile entry must be an object"; return false; }
                const JsonObj& to = *tv.AsObj();
                BootSplashTileSpec spec;
                spec.image = GetStr(to, "image");
                spec.x = std::clamp(GetNum(to, "x", 0.0), -320.0, 320.0);
                spec.y = std::clamp(GetNum(to, "y", 0.0), -180.0, 180.0);
                spec.width = std::clamp(GetNum(to, "width", 12.0), 2.0, 160.0);
                spec.height = std::clamp(GetNum(to, "height", 12.0), 2.0, 160.0);
                if (!checkAsset(spec.image, BootSplashTheme::kMaxSpriteDim, BootSplashTheme::kMaxSpriteDim))
                    return false;
                outTheme.tiles.push_back(std::move(spec));
            }
        }
        else if (outTheme.animMode == "frames")
        {
            auto fit = anim.find("frames");
            if (fit == anim.end() || !fit->second.IsArr())
            {
                outError = "animation.frames array required for frames mode";
                return false;
            }
            const JsonArr& frames = *fit->second.AsArr();
            if (frames.empty() || frames.size() > BootSplashTheme::kMaxFrames)
            {
                outError = "animation.frames must contain 1..60 entries";
                return false;
            }
            for (const auto& fv : frames)
            {
                if (!fv.IsStr()) { outError = "frame entry must be a string path"; return false; }
                if (!checkAsset(*fv.AsStr(), BootSplashTheme::kMaxSpriteDim, BootSplashTheme::kMaxSpriteDim))
                    return false;
                outTheme.frames.push_back(*fv.AsStr());
            }
        }
    }

    // fallback
    if (auto it = root.find("fallback"); it != root.end() && it->second.IsObj())
    {
        outTheme.previewImage = GetStr(*it->second.AsObj(), "preview");
        if (!outTheme.previewImage.empty() &&
            !checkAsset(outTheme.previewImage, BootSplashTheme::kMaxBgDimW, BootSplashTheme::kMaxBgDimH))
            return false;
    }

    outTheme.rootDir = fs::canonical(themeDir);
    outTheme.builtIn = builtIn;
    return true;
}

bool BootSplashThemeEngine::ImportTheme(
    const fs::path& sourcePath,
    const fs::path& userThemesDir,
    std::string& outId,
    std::string& outError)
{
    std::error_code ec;
    struct stat srcSt{};
    if (::lstat(sourcePath.c_str(), &srcSt) != 0)
    {
        outError = "selected theme path does not exist";
        return false;
    }
    if (S_ISLNK(srcSt.st_mode))
    {
        outError = "symlinks cannot be imported as boot splash themes";
        return false;
    }

    fs::create_directories(userThemesDir, ec);
    if (ec)
    {
        outError = "cannot create user boot splash themes directory";
        return false;
    }

    std::string tmpl = (fs::temp_directory_path() / "kohiko-theme-import-XXXXXX").string();
    if (!::mkdtemp(tmpl.data()))
    {
        outError = "cannot create temporary staging directory";
        return false;
    }
    fs::path stageRoot(tmpl);
    ::chmod(stageRoot.c_str(), 0700);
    struct Cleanup { fs::path p; ~Cleanup() { std::error_code e; fs::remove_all(p, e); } } cleanup{stageRoot};

    fs::path candidateDir = stageRoot;
    if (S_ISDIR(srcSt.st_mode))
    {
        if (!CopyTreeNoFollow(sourcePath, stageRoot / "theme", outError))
            return false;
        candidateDir = stageRoot / "theme";
    }
    else if (S_ISREG(srcSt.st_mode) && IsArchivePath(sourcePath))
    {
        if (static_cast<std::uint64_t>(srcSt.st_size) > BootSplashTheme::kMaxTotalBytes)
        {
            outError = "theme archive exceeds 16 MiB limit";
            return false;
        }
        std::string listing;
        int rc = 0;
        if (!RunCapture({"bsdtar", "-tvf", sourcePath.string()}, listing, rc) || rc != 0)
        {
            outError = "cannot inspect theme archive (ensure bsdtar is installed and archive is valid)";
            return false;
        }
        if (!ValidateArchiveListing(listing, outError))
            return false;
        fs::path extractDir = stageRoot / "extract";
        fs::create_directories(extractDir, ec);
        std::string extractOut;
        if (!RunCapture({"bsdtar", "-xf", sourcePath.string(), "-C", extractDir.string(),
                         "--no-same-owner", "--no-same-permissions", "--no-xattrs"}, extractOut, rc) || rc != 0)
        {
            outError = "failed to extract theme archive";
            return false;
        }
        // Unwrap a single top-level directory if theme.json is inside it.
        if (fs::exists(extractDir / "theme.json", ec))
        {
            candidateDir = extractDir;
        }
        else
        {
            std::vector<fs::path> entries;
            for (const auto& e : fs::directory_iterator(extractDir, ec))
                entries.push_back(e.path());
            if (entries.size() == 1 && fs::is_directory(entries[0], ec))
                candidateDir = entries[0];
            else
                candidateDir = extractDir;
        }
    }
    else
    {
        outError = "import a theme directory or .tar.gz / .tar / .zip archive";
        return false;
    }

    BootSplashTheme validated;
    if (!LoadAndValidate(candidateDir, /*builtIn=*/false, validated, outError))
        return false;
    if (validated.id == BootSplashTheme::kBuiltInId)
    {
        outError = "theme id 'kohiko' is reserved for the built-in default theme";
        return false;
    }

    fs::path destDir = userThemesDir / validated.id;
    fs::path destStaging = userThemesDir / (validated.id + ".importing");
    fs::remove_all(destStaging, ec);
    if (!CopyTreeNoFollow(candidateDir, destStaging, outError))
    {
        fs::remove_all(destStaging, ec);
        return false;
    }
    if (fs::exists(destDir, ec))
    {
        fs::path destOld = userThemesDir / (validated.id + ".replacing");
        fs::remove_all(destOld, ec);
        fs::rename(destDir, destOld, ec);
        if (ec) { fs::remove_all(destStaging, ec); outError = "cannot replace existing theme"; return false; }
        fs::rename(destStaging, destDir, ec);
        if (ec)
        {
            fs::rename(destOld, destDir, ec);
            fs::remove_all(destStaging, ec);
            outError = "cannot move imported theme into place";
            return false;
        }
        fs::remove_all(destOld, ec);
    }
    else
    {
        fs::rename(destStaging, destDir, ec);
        if (ec) { fs::remove_all(destStaging, ec); outError = "cannot install imported theme"; return false; }
    }
    outId = validated.id;
    return true;
}

bool BootSplashThemeEngine::RemoveUserTheme(
    const std::string& id,
    const fs::path& userThemesDir,
    std::string& outError)
{
    if (!IsValidThemeId(id))
    {
        outError = "invalid theme id";
        return false;
    }
    if (id == BootSplashTheme::kBuiltInId)
    {
        outError = "cannot remove the built-in default theme";
        return false;
    }
    fs::path target = userThemesDir / id;
    std::error_code ec;
    struct stat st{};
    if (::lstat(target.c_str(), &st) != 0 || !S_ISDIR(st.st_mode))
    {
        outError = "custom theme not found";
        return false;
    }
    fs::remove_all(target, ec);
    if (ec)
    {
        outError = "failed to remove custom theme";
        return false;
    }
    return true;
}

fs::path BootSplashThemeEngine::FindBuiltInThemeDir()
{
    std::error_code ec;
    if (const char* env = std::getenv("KOHIKO_BOOTSPLASH_THEME_DIR"); env && *env)
    {
        fs::path p(env);
        if (fs::is_regular_file(p / "theme.json", ec)) return p;
    }
    fs::path exe = fs::read_symlink("/proc/self/exe", ec).parent_path();
    const std::vector<fs::path> candidates = {
        exe / "assets/boot-splash/themes/kohiko",
        exe.parent_path() / "assets/boot-splash/themes/kohiko",
        exe.parent_path() / "share/kohiko/boot-splash/themes/kohiko",
        "/usr/local/share/kohiko/boot-splash/themes/kohiko",
        "/usr/share/kohiko/boot-splash/themes/kohiko",
    };
    for (const auto& c : candidates)
        if (!c.empty() && fs::is_regular_file(c / "theme.json", ec))
            return c;
    return {};
}

fs::path BootSplashThemeEngine::UserThemesDir()
{
    return Xdg::DataDir() / "boot-splash" / "themes";
}

fs::path BootSplashThemeEngine::FindGuidePath()
{
    std::error_code ec;
    fs::path exe = fs::read_symlink("/proc/self/exe", ec).parent_path();
    const std::vector<fs::path> candidates = {
        exe / "docs/BOOT_SPLASH.md",
        exe.parent_path() / "docs/BOOT_SPLASH.md",
        exe.parent_path() / "share/kohiko/BOOT_SPLASH.md",
        "/usr/local/share/kohiko/BOOT_SPLASH.md",
        "/usr/share/kohiko/BOOT_SPLASH.md",
    };
    for (const auto& c : candidates)
        if (!c.empty() && fs::is_regular_file(c, ec))
            return c;
    return {};
}

std::vector<BootSplashTheme> BootSplashThemeEngine::ListInstalledThemes(
    const fs::path& builtInDir,
    const fs::path& userThemesDir)
{
    std::vector<BootSplashTheme> out;
    std::string err;
    fs::path bi = builtInDir.empty() ? FindBuiltInThemeDir() : builtInDir;
    if (!bi.empty())
    {
        BootSplashTheme def;
        if (LoadAndValidate(bi, /*builtIn=*/true, def, err))
            out.push_back(std::move(def));
    }
    fs::path ut = userThemesDir.empty() ? UserThemesDir() : userThemesDir;
    std::error_code ec;
    if (fs::is_directory(ut, ec))
    {
        std::vector<fs::path> entries;
        for (const auto& e : fs::directory_iterator(ut, ec))
            if (e.is_directory(ec) && !e.is_symlink(ec))
                entries.push_back(e.path());
        std::sort(entries.begin(), entries.end());
        for (const auto& dir : entries)
        {
            BootSplashTheme t;
            if (LoadAndValidate(dir, /*builtIn=*/false, t, err) && t.id != BootSplashTheme::kBuiltInId)
                out.push_back(std::move(t));
        }
    }
    return out;
}

bool BootSplashThemeEngine::GeneratePlymouthTheme(
    const BootSplashTheme& theme,
    const fs::path& outputDir,
    const std::string& plymouthName,
    std::string& outError)
{
    if (!IsValidThemeId(plymouthName))
    {
        outError = "invalid Plymouth theme name";
        return false;
    }
    std::error_code ec;
    fs::create_directories(outputDir, ec);
    if (ec) { outError = "cannot create Plymouth theme output directory"; return false; }
    ::chmod(outputDir.c_str(), 0755);

    auto copyAsset = [&](const std::string& rel, std::string& flatName) -> bool {
        if (rel.empty()) { flatName.clear(); return true; }
        flatName = FlatAssetName(rel);
        return CopyFileNoFollow(theme.rootDir / rel, outputDir / flatName, 0644, outError);
    };

    std::string bgFlat, wmFlat;
    if (!copyAsset(theme.bgImage, bgFlat) || !copyAsset(theme.wordmarkImage, wmFlat))
        return false;

    std::vector<std::string> glowFlats;
    for (const auto& g : theme.glows)
    {
        std::string f;
        if (!copyAsset(g.image, f)) return false;
        glowFlats.push_back(std::move(f));
    }
    std::vector<std::string> tileFlats;
    for (const auto& t : theme.tiles)
    {
        std::string f;
        if (!copyAsset(t.image, f)) return false;
        tileFlats.push_back(std::move(f));
    }
    std::vector<std::string> frameFlats;
    for (const auto& fr : theme.frames)
    {
        std::string f;
        if (!copyAsset(fr, f)) return false;
        frameFlats.push_back(std::move(f));
    }

    // Write .plymouth descriptor
    const fs::path descPath = outputDir / (plymouthName + ".plymouth");
    {
        std::ofstream desc(descPath);
        if (!desc) { outError = "cannot write .plymouth descriptor"; return false; }
        desc << "[Plymouth Theme]\n"
             << "Name=" << theme.name << "\n"
             << "Description=" << (theme.description.empty() ? "KohikoDE declarative boot splash theme" : theme.description) << "\n"
             << "ModuleName=script\n\n"
             << "[script]\n"
             << "ImageDir=/usr/share/plymouth/themes/" << plymouthName << "\n"
             << "ScriptFile=/usr/share/plymouth/themes/" << plymouthName << "/" << plymouthName << ".script\n";
    }
    ::chmod(descPath.c_str(), 0644);

    double bgR = 0.0627, bgG = 0.0627, bgB = 0.0980;
    ParseHexRgb(theme.bgColor, bgR, bgG, bgB);

    std::ostringstream sc;
    sc.imbue(std::locale::classic());
    sc << "# Generated by KohikoDE BootSplashThemeEngine (declarative schema v1)\n"
       << "# No external/untrusted scripts are included.\n"
       << "Window.SetBackgroundTopColor(" << FmtDouble(bgR) << ", " << FmtDouble(bgG) << ", " << FmtDouble(bgB) << ");\n"
       << "Window.SetBackgroundBottomColor(" << FmtDouble(bgR) << ", " << FmtDouble(bgG) << ", " << FmtDouble(bgB) << ");\n\n"
       << "sw = Window.GetWidth();\n"
       << "sh = Window.GetHeight();\n"
       << "sx = sw / 640.0;\n"
       << "sy = sh / 360.0;\n"
       << "unit = sx;\n"
       << "if (sy < unit) unit = sy;\n"
       << "cx = sw * 0.5;\n"
       << "cy = sh * 0.5;\n"
       << "pi = 3.14159265;\n"
       << "tau = 6.28318530;\n\n";

    // Background image (aspect-preserving across ultrawide/portrait/16:9)
    if (!bgFlat.empty())
    {
        sc << "bg_img = Image(\"" << bgFlat << "\");\n";
        if (theme.bgScale == "stretch")
            sc << "bg_scaled = bg_img.Scale(sw, sh);\n";
        else if (theme.bgScale == "center")
            sc << "bg_scaled = bg_img;\n";
        else if (theme.bgScale == "contain")
        {
            sc << "bgs = sw / bg_img.GetWidth();\n"
               << "bgs2 = sh / bg_img.GetHeight();\n"
               << "if (bgs2 < bgs) bgs = bgs2;\n"
               << "bg_scaled = bg_img.Scale(bg_img.GetWidth() * bgs, bg_img.GetHeight() * bgs);\n";
        }
        else // cover
        {
            sc << "bgs = sw / bg_img.GetWidth();\n"
               << "bgs2 = sh / bg_img.GetHeight();\n"
               << "if (bgs2 > bgs) bgs = bgs2;\n"
               << "bg_scaled = bg_img.Scale(bg_img.GetWidth() * bgs, bg_img.GetHeight() * bgs);\n";
        }
        sc << "bg_sprite = Sprite(bg_scaled);\n"
           << "bg_sprite.SetPosition(cx - bg_scaled.GetWidth() * 0.5, cy - bg_scaled.GetHeight() * 0.5, -20);\n\n";
    }

    // Ambient glow sprites (updated at ~15 FPS cadence inside refresh callback)
    sc << "glow_count = " << glowFlats.size() << ";\n";
    for (std::size_t i = 0; i < theme.glows.size(); ++i)
    {
        const auto& g = theme.glows[i];
        sc << "g_raw_" << i << " = Image(\"" << glowFlats[i] << "\");\n"
           << "g_w_" << i << " = " << FmtDouble(g.width) << " * sx;\n"
           << "g_h_" << i << " = " << FmtDouble(g.height) << " * sy;\n"
           << "g_img_" << i << " = g_raw_" << i << ".Scale(g_w_" << i << ", g_h_" << i << ");\n"
           << "g_spr_" << i << " = Sprite(g_img_" << i << ");\n"
           << "g_spr_" << i << ".SetPosition(cx + " << FmtDouble(g.orbitX) << " * sx - g_w_" << i << " * 0.5, "
           << "cy + " << FmtDouble(g.orbitY * std::sin(g.phase)) << " * sy - g_h_" << i << " * 0.5, -10 + " << i << ");\n";
    }
    sc << "\n";

    // Stationary wordmark
    if (!wmFlat.empty())
    {
        sc << "wm_raw = Image(\"" << wmFlat << "\");\n"
           << "wm_s = " << FmtDouble(theme.wordmarkScale) << " * unit;\n"
           << "wm_img = wm_raw.Scale(wm_raw.GetWidth() * wm_s, wm_raw.GetHeight() * wm_s);\n"
           << "wm_spr = Sprite(wm_img);\n"
           << "wm_spr.SetPosition(cx + " << FmtDouble(theme.wordmarkOffsetX) << " * unit - wm_img.GetWidth() * 0.5, "
           << "cy + " << FmtDouble(theme.wordmarkOffsetY) << " * unit - wm_img.GetHeight() * 0.5, 10);\n\n";
    }

    // Loading animation sprites
    if (theme.animMode == "bsp_tiles")
    {
        for (std::size_t i = 0; i < theme.tiles.size(); ++i)
        {
            const auto& t = theme.tiles[i];
            sc << "t_raw_" << i << " = Image(\"" << tileFlats[i] << "\");\n"
               << "t_img_" << i << " = t_raw_" << i << ".Scale("
               << FmtDouble(t.width) << " * unit, " << FmtDouble(t.height) << " * unit);\n"
               << "t_spr_" << i << " = Sprite(t_img_" << i << ");\n"
               << "t_spr_" << i << ".SetPosition(cx + " << FmtDouble(t.x) << " * unit, cy + " << FmtDouble(t.y) << " * unit, 20);\n";
        }
        sc << "\n";
    }
    else if (theme.animMode == "frames")
    {
        for (std::size_t i = 0; i < frameFlats.size(); ++i)
        {
            sc << "fr_img[" << i << "] = Image(\"" << frameFlats[i] << "\").Scale("
               << FmtDouble(theme.framesWidth) << " * unit, " << FmtDouble(theme.framesHeight) << " * unit);\n";
        }
        sc << "fr_spr = Sprite(fr_img[0]);\n"
           << "fr_spr.SetPosition(cx + " << FmtDouble(theme.framesOffsetX) << " * unit - fr_img[0].GetWidth() * 0.5, "
           << "cy + " << FmtDouble(theme.framesOffsetY) << " * unit - fr_img[0].GetHeight() * 0.5, 20);\n\n";
    }

    // Refresh loop (Plymouth native ~50 Hz tick; throttles background to ~15 FPS, animation to ~30 FPS)
    const double bgTickStep = std::max(1.0, std::round(50.0 / double(theme.bgFps)));
    const double animTickStep = std::max(1.0, std::round(50.0 / double(theme.animFps)));
    const double bgPeriodTicks = double(theme.bgPeriodMs) * 0.05;
    const double animPeriodTicks = double(theme.animPeriodMs) * 0.05;
    sc << "tick = 0;\n"
       << "fun refresh_callback()\n{\n"
       << "  tick++;\n";
    if (theme.bgMode == "ambient" && !theme.glows.empty())
    {
        sc << "  if (tick % " << static_cast<int>(bgTickStep) << " == 0) {\n"
           << "    gt = (tick / " << FmtDouble(bgPeriodTicks) << ") * tau;\n";
        for (std::size_t i = 0; i < theme.glows.size(); ++i)
        {
            const auto& g = theme.glows[i];
            sc << "    g_spr_" << i << ".SetPosition(cx + " << FmtDouble(g.orbitX) << " * sx * Math.Cos(gt + "
               << FmtDouble(g.phase) << ") - g_w_" << i << " * 0.5, cy + " << FmtDouble(g.orbitY)
               << " * sy * Math.Sin(gt + " << FmtDouble(g.phase) << ") - g_h_" << i << " * 0.5, -10 + " << i << ");\n";
        }
        sc << "  }\n";
    }
    if (theme.animMode == "bsp_tiles" && !theme.tiles.empty())
    {
        sc << "  if (tick % " << static_cast<int>(animTickStep) << " == 0) {\n"
           << "    pt = (tick / " << FmtDouble(animPeriodTicks) << ") * tau;\n";
        const std::string pExpr = PowerExpr(theme.power);
        for (std::size_t i = 0; i < theme.tiles.size(); ++i)
        {
            sc << "    w = 0.5 + 0.5 * Math.Cos(pt - " << FmtDouble(double(i) * theme.phaseStep) << ");\n"
               << "    op = " << FmtDouble(theme.minOpacity) << " + " << FmtDouble(theme.maxOpacity - theme.minOpacity)
               << " * (" << pExpr << ");\n"
               << "    t_spr_" << i << ".SetOpacity(op);\n";
        }
        sc << "  }\n";
    }
    else if (theme.animMode == "frames" && !frameFlats.empty())
    {
        sc << "  if (tick % " << static_cast<int>(animTickStep) << " == 0) {\n"
           << "    idx = Math.Int((tick / " << FmtDouble(animPeriodTicks) << ") * " << frameFlats.size()
           << ") % " << frameFlats.size() << ";\n"
           << "    fr_spr.SetImage(fr_img[idx]);\n"
           << "  }\n";
    }
    sc << "}\n"
       << "Plymouth.SetRefreshFunction(refresh_callback);\n\n";
    if (theme.animMode == "bsp_tiles" && !theme.tiles.empty())
    {
        // Initialize frame-0 tile opacities immediately before tick 2.
        const std::string pExpr = PowerExpr(theme.power);
        for (std::size_t i = 0; i < theme.tiles.size(); ++i)
        {
            sc << "w = 0.5 + 0.5 * Math.Cos(-" << FmtDouble(double(i) * theme.phaseStep) << ");\n"
               << "t_spr_" << i << ".SetOpacity(" << FmtDouble(theme.minOpacity) << " + "
               << FmtDouble(theme.maxOpacity - theme.minOpacity) << " * (" << pExpr << "));\n";
        }
        sc << "\n";
    }

    // Authentic LUKS/password prompt and critical message support (zero fake boot text)
    sc << "msg_spr = Sprite();\n"
       << "prompt_spr = Sprite();\n"
       << "bullets_spr = Sprite();\n"
       << "fun display_normal_callback()\n{\n"
       << "  prompt_spr.SetOpacity(0);\n"
       << "  bullets_spr.SetOpacity(0);\n"
       << "}\n"
       << "fun display_password_callback(prompt, bullets)\n{\n"
       << "  p_img = Image.Text(prompt, 0.94, 0.94, 0.97);\n"
       << "  prompt_spr.SetImage(p_img);\n"
       << "  prompt_spr.SetPosition(cx - p_img.GetWidth() * 0.5, cy + 72 * unit, 40);\n"
       << "  prompt_spr.SetOpacity(1);\n"
       << "  dots = \"\";\n"
       << "  for (i = 0; i < bullets; i++) dots = dots + \"*\";\n"
       << "  b_img = Image.Text(dots, 0.57, 0.70, 0.96);\n"
       << "  bullets_spr.SetImage(b_img);\n"
       << "  bullets_spr.SetPosition(cx - b_img.GetWidth() * 0.5, cy + 96 * unit, 40);\n"
       << "  bullets_spr.SetOpacity(1);\n"
       << "}\n"
       << "fun display_question_callback(prompt, entry)\n{\n"
       << "  p_img = Image.Text(prompt + \" \" + entry, 0.94, 0.94, 0.97);\n"
       << "  prompt_spr.SetImage(p_img);\n"
       << "  prompt_spr.SetPosition(cx - p_img.GetWidth() * 0.5, cy + 72 * unit, 40);\n"
       << "  prompt_spr.SetOpacity(1);\n"
       << "  bullets_spr.SetOpacity(0);\n"
       << "}\n"
       << "fun message_callback(text)\n{\n"
       << "  if (text != \"\") {\n"
       << "    m_img = Image.Text(text, 0.94, 0.94, 0.97);\n"
       << "    msg_spr.SetImage(m_img);\n"
       << "    msg_spr.SetPosition(cx - m_img.GetWidth() * 0.5, sh - 40 * unit, 40);\n"
       << "    msg_spr.SetOpacity(1);\n"
       << "  } else {\n"
       << "    msg_spr.SetOpacity(0);\n"
       << "  }\n"
       << "}\n"
       << "Plymouth.SetDisplayNormalFunction(display_normal_callback);\n"
       << "Plymouth.SetDisplayPasswordFunction(display_password_callback);\n"
       << "Plymouth.SetDisplayQuestionFunction(display_question_callback);\n"
       << "Plymouth.SetMessageFunction(message_callback);\n";

    const fs::path scriptPath = outputDir / (plymouthName + ".script");
    {
        std::ofstream sf(scriptPath);
        if (!sf) { outError = "cannot write .script file"; return false; }
        sf << sc.str();
    }
    ::chmod(scriptPath.c_str(), 0644);
    return true;
}

std::string PowerExpr(double power)
{
    if (power <= 1.25) return "w";
    if (power <= 1.75) return "w * Math.Sqrt(w)";
    if (power <= 2.25) return "w * w";
    if (power <= 2.75) return "w * w * Math.Sqrt(w)";
    if (power <= 3.5)  return "w * w * w";
    return "w * w * w * w";
}

} // namespace Kohiko
