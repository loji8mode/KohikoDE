#include "FileIndex.h"
#include <chrono>
#include <fstream>
#include <iostream>
#include <sstream>
#include <sys/stat.h>
#include <unistd.h>

using namespace Kohiko;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

#define REQUIRE(x)                                                                                                \
    do                                                                                                            \
    {                                                                                                             \
        if (!(x)) throw std::runtime_error(#x);                                                                   \
    } while (false)

int main()
{
    char temp[] = "/tmp/kohiko-files-XXXXXX";
    REQUIRE(mkdtemp(temp));
    fs::path base(temp), home = base / "home", disk = base / "disk", custom = base / "custom";
    struct Cleanup
    {
        fs::path p;
        ~Cleanup() { fs::remove_all(p); }
    } cleanup{base};
    setenv("HOME", home.c_str(), 1);
    setenv("XDG_CACHE_HOME", (base / "cache").c_str(), 1);
    setenv("KOHIKO_NO_AUTO_VOLUMES", "1", 1);
    for (auto dir : {home, disk, custom, home / "src"})
        fs::create_directory(dir);
    std::istringstream mountinfo("1 0 1:2 / /mnt/hdd rw - ext4 /dev/sda1 rw\n"
                                 "2 0 1:3 / /mnt/net rw - nfs remote rw\n"
                                 "3 0 1:4 / /run/media/me/My\\040Disk rw - exfat /dev/sdb1 rw\n"
                                 "4 0 1:5 /dir /mnt/private rw - ext4 /dev/sda1 rw\n");
    Mounts mounts(mountinfo);
    REQUIRE(mounts.personal.size() == 2 && mounts.personal.contains("/mnt/hdd"));
    REQUIRE(!mounts.Local("/mnt/net/test") && mounts.Local("/run/media/me/My Disk/a"));
    for (auto dir : {"/", "/usr/bin", "/etc", "/var", "/run/user", "/proc", "/boot", "/sys", "/dev", "/root",
                     "/home/other", "/mnt/../etc"})
        REQUIRE(!SearchPaths::Allowed(dir));
    SearchPaths opts;
    opts.extra = disk.string() + ";" + custom.string() + ";" + (home / "src").string();
    opts.excluded = (custom / "skip").string();
    for (auto dir :
         {home / ".git", home / ".cache", home / "node_modules", home / ".venv", home / "build", custom / "skip"})
    {
        fs::create_directory(dir);
        std::ofstream(dir / "ignored.txt");
    }
    fs::create_directory_symlink(home, home / "src" / "loop");
    std::ofstream(home / "src" / "KohikoTest.cpp");
    std::ofstream(disk / "Реферат.pdf");
    std::ofstream(custom / "music.ogg");
    std::ofstream(home / "confidential");
    chmod((home / "confidential").c_str(), 0000);
    std::atomic<int> notified{0};
    auto wait = [&](FileIndex& index, std::string q, size_t count)
    {
        std::vector<FileHit> hits;
        index.Query("");
        index.Query(q);
        for (int i = 0; i < 500; i++)
        {
            if (index.Collect(hits) && hits.size() == count && !index.Pending()) return hits;
            std::this_thread::sleep_for(10ms);
        }
        std::ifstream status(SearchPaths::Cache() / "status");
        std::cerr << q << " hits=" << hits.size() << " " << status.rdbuf() << "\n";
        throw std::runtime_error("index timeout");
    };
    {
        FileIndex index([&] { ++notified; });
        opts.enabled = false;
        index.Configure(opts);
        index.Rebuild();
        index.Query("ignored");
        REQUIRE(!index.Active() && !index.Pending() && !fs::exists(SearchPaths::Cache()));
        opts.enabled = true;
        index.Configure(opts);
        REQUIRE(wait(index, "ikotest", 1).front().path == home / "src" / "KohikoTest.cpp");
        wait(index, "фера", 1);
        wait(index, "mus", 1);
        wait(index, "ignored", 0);
        if (getuid()) wait(index, "confidential", 0);
        for (int i = 0; i < 300; i++)
            index.Query(i % 2 ? "ko" : "music");
        wait(index, "ре", 1);
        std::ofstream(disk / "first.txt");
        wait(index, "first", 1);
        fs::rename(disk / "first.txt", home / "second.txt");
        wait(index, "second", 1);
        wait(index, "first", 0);
        fs::remove(home / "second.txt");
        wait(index, "second", 0);
        fs::rename(disk, base / "away");
        wait(index, "фера", 0);
        fs::rename(base / "away", disk);
        wait(index, "фера", 1);
        opts.disabled = disk;
        index.Configure(opts);
        wait(index, "music", 1);
        wait(index, "фера", 0);
        opts.defaults = false;
        index.Configure(opts);
        wait(index, "ignored", 5);
        opts.enabled = false;
        index.Configure(opts);
        for (int i = 0; index.Active() && i < 500; ++i) std::this_thread::sleep_for(10ms);
        REQUIRE(!index.Pending() && !index.Active());
        index.Rebuild();
        std::ofstream(custom / "while-off.txt");
        REQUIRE(!index.Active());
        opts.enabled = true;
        index.Configure(opts);
        wait(index, "music", 1);
        wait(index, "while-off", 1);
    }
    // Disable during actual directory traversal and abandon the worker's query.
    // Reading the watch list from this process avoids relying on a quiet CPU.
    auto watched = [](const fs::path& path)
    {
        struct stat st{};
        REQUIRE(!stat(path.c_str(), &st));
        std::ostringstream inode;
        inode << " ino:" << std::hex << st.st_ino << " ";
        for (const auto& fd : fs::directory_iterator("/proc/self/fdinfo"))
        {
            std::ifstream info(fd.path());
            std::string line;
            while (std::getline(info, line))
                if (line.starts_with("inotify ") && line.find(inode.str()) != std::string::npos) return true;
        }
        return false;
    };
    for (int i = 0; i < 3000; ++i) std::ofstream(home / ("photo-" + std::to_string(i)));
    {
        FileIndex index([&] { ++notified; });
        index.Configure(opts);
        for (int i = 0; i < 500 && !watched(home); ++i) std::this_thread::sleep_for(5ms);
        REQUIRE(watched(home));
        index.Query("photo");
        opts.enabled = false;
        index.Configure(opts);
        for (int i = 0; i < 500 && index.Active(); ++i) std::this_thread::sleep_for(5ms);
        REQUIRE(!index.Active() && !index.Pending() && !watched(home));
        std::vector<FileHit> hits;
        REQUIRE(index.Collect(hits) && hits.empty());
        std::ofstream(home / "paused.pdf");
        opts.enabled = true;
        index.Configure(opts);
        wait(index, "paused", 1);
        wait(index, "photo", 40);
    }
    auto db = SearchPaths::Cache() / "index.sqlite";
    REQUIRE(fs::file_size(db) > 0 && notified > 0);
    struct stat st{};
    REQUIRE(!stat(db.c_str(), &st) && !(st.st_mode & 077));
    fs::rename(custom / "music.ogg", custom / "recording.ogg");
    {
        FileIndex index([&] { ++notified; });
        index.Configure(opts);
        wait(index, "recording", 1);
        wait(index, "music", 0);
        index.Rebuild();
        wait(index, "recording", 1);
    }
    std::cout << "File search, policy, cancellation, persistence and live updates passed\n";
}
