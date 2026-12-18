#include "AppIndex.h"
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <unistd.h>

namespace fs = std::filesystem;
using namespace Kohiko;

int main()
{
    std::string base = (fs::temp_directory_path() / "kohiko-index-XXXXXX").string();
    if (!mkdtemp(base.data())) return 2;
    fs::path root(base);
    auto data = root / "data", system = root / "system";
    auto user = data / "applications", shared = system / "applications";
    fs::create_directories(user);
    fs::create_directories(shared);
    setenv("HOME", base.c_str(), 1);
    setenv("XDG_DATA_HOME", data.c_str(), 1);
    setenv("XDG_DATA_DIRS", system.c_str(), 1);
    setenv("XDG_CACHE_HOME", (root / "cache").c_str(), 1);
    setenv("XDG_CURRENT_DESKTOP", "Kohiko", 1);
    setenv("LANGUAGE", "uk", 1);
    auto write = [](fs::path path, std::string name, std::string exec, std::string extra = "") {
        std::ofstream(path) << "[Desktop Entry]\nType=Application\nName=" << name << "\nExec=" << exec << "\n" << extra;
    };
    write(shared / "mask.desktop", "Masked", "/bin/true");
    std::ofstream(user / "mask.desktop") << "[Desktop Entry]\nHidden=true\n";
    write(user / "bad.desktop", "Missing", "/bin/false", "TryExec=/does/not/exist\n");
    write(user / "test.desktop", "Test", "/bin/echo %U --tail", "Name[uk]=Тест\n");
    write(user / "other.desktop", "Second", "/bin/echo --other");
    write(user / "invisible.desktop", "Other DE", "/bin/date", "OnlyShowIn=Other;\n");
    fs::create_directories(user / "nested");
    write(root / "export.desktop", "Linked", "/bin/ls");
    fs::create_symlink(root / "export.desktop", user / "nested/link.desktop");
    auto apps = AppIndex::Build(false, false);
    auto find = [&](std::string id) {
        return std::find_if(apps.begin(), apps.end(), [&](auto& app) { return app.desktopId == id; });
    };
    int failures = 0;
    auto check = [&](bool ok, const char* name) {
        std::cout << (ok ? "PASS " : "FAIL ") << name << '\n';
        failures += !ok;
    };
    check(find("mask") == apps.end(), "user tombstone masks system entry");
    check(find("bad") == apps.end(), "unavailable TryExec");
    check(find("invisible") == apps.end(), "desktop filtering");
    check(find("nested-link") != apps.end(), "lexical ID of linked export");
    auto test = find("test");
    check(test != apps.end() && test->name == "Тест", "localized name");
    check(test != apps.end() && test->exec == "/bin/echo %U --tail", "retain complete Exec");
    check(find("other") != apps.end() && test != apps.end(), "distinct IDs sharing a binary");
    auto stamps = AppIndex::CurrentDirStamps();
    AppIndex::SaveCache(apps, stamps);
    check(AppIndex::IsFresh(stamps), "initial cache");
    std::vector<IndexedApp> cached;
    std::vector<AppIndex::DirStamp> saved;
    check(AppIndex::LoadCache(cached, saved) && cached.size() == apps.size() && saved == stamps &&
          cached.front().sourcePath == apps.front().sourcePath, "cache file round trip");
    write(user / "test.desktop", "Edited", "/bin/echo %U");
    check(!AppIndex::IsFresh(stamps), "in-place edit invalidates cache");
    apps = AppIndex::Catalog(false, false);
    check(find("test") != apps.end() && find("test")->name == "Edited", "refresh edited metadata");
    fs::remove(user / "mask.desktop");
    apps = AppIndex::Catalog(false, false);
    check(find("mask") != apps.end(), "removing tombstone exposes lower priority entry");
    setenv("XDG_CURRENT_DESKTOP", "Other", 1);
    apps = AppIndex::Catalog(false, false);
    check(find("invisible") != apps.end(), "cache separated by desktop context");
    fs::remove_all(root);
    return failures != 0;
}
