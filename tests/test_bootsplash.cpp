#include "BootSplashSystem.h"
#include "BootSplashTheme.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>

namespace fs = std::filesystem;
using namespace Kohiko;

static std::string ReadFile(const fs::path& p)
{
    std::ifstream in(p);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

static void WriteFile(const fs::path& p, const std::string& content, mode_t mode = 0644)
{
    fs::create_directories(p.parent_path());
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out << content;
    out.close();
    ::chmod(p.c_str(), mode);
}

static void WriteMinimalPng(const fs::path& p, uint32_t w, uint32_t h)
{
    // Valid PNG signature + IHDR chunk (sufficient for header validator).
    unsigned char buf[33] = {
        0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A,
        0, 0, 0, 13, 'I', 'H', 'D', 'R',
        static_cast<unsigned char>((w >> 24) & 0xFF),
        static_cast<unsigned char>((w >> 16) & 0xFF),
        static_cast<unsigned char>((w >> 8) & 0xFF),
        static_cast<unsigned char>(w & 0xFF),
        static_cast<unsigned char>((h >> 24) & 0xFF),
        static_cast<unsigned char>((h >> 16) & 0xFF),
        static_cast<unsigned char>((h >> 8) & 0xFF),
        static_cast<unsigned char>(h & 0xFF),
        8, 2, 0, 0, 0,
        0, 0, 0, 0
    };
    fs::create_directories(p.parent_path());
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(buf), sizeof(buf));
    out.close();
    ::chmod(p.c_str(), 0644);
}

static void MakeFakeRoot(const fs::path& root, const std::string& bootloader, const std::string& initramfs,
                         const std::string& hooks = "base systemd autodetect modconf kms keyboard sd-vconsole block filesystems fsck",
                         bool plymouthPresent = true)
{
    fs::remove_all(root);
    fs::create_directories(root);
    if (plymouthPresent)
    {
        WriteFile(root / "usr/bin/plymouth", "#!/bin/sh\nexit 0\n", 0755);
        WriteFile(root / "usr/lib/plymouth/script.so", "stub", 0644);
    }
    if (initramfs == "mkinitcpio")
    {
        WriteFile(root / "usr/bin/mkinitcpio", "#!/bin/sh\nexit 0\n", 0755);
        WriteFile(root / "etc/mkinitcpio.conf",
                  "MODULES=()\nBINARIES=()\nFILES=()\nHOOKS=(" + hooks + ")\n");
    }
    else if (initramfs == "dracut")
    {
        WriteFile(root / "usr/bin/dracut", "#!/bin/sh\nexit 0\n", 0755);
        fs::create_directories(root / "etc/dracut.conf.d");
    }
    if (bootloader == "systemd-boot")
    {
        WriteFile(root / "boot/loader/entries/arch-zen.conf",
                  "title Arch Linux (Zen)\nlinux /vmlinuz-linux-zen\n"
                  "initrd /amd-ucode.img\ninitrd /initramfs-linux-zen.img\n"
                  "options root=UUID=1234-5678 rootflags=subvol=@ rw usbcore.autosuspend=-1\n");
    }
    else if (bootloader == "grub")
    {
        WriteFile(root / "usr/bin/grub-mkconfig", "#!/bin/sh\nexit 0\n", 0755);
        WriteFile(root / "etc/default/grub",
                  "GRUB_TIMEOUT=5\nGRUB_CMDLINE_LINUX_DEFAULT=\"loglevel=3 rootdelay=2\"\n");
        fs::create_directories(root / "boot/grub");
    }
}

static void MakeMockBin(const fs::path& binDir, bool failMkinitcpio = false, bool failDracut = false)
{
    fs::remove_all(binDir);
    fs::create_directories(binDir);
    WriteFile(binDir / "mkinitcpio",
              std::string("#!/bin/sh\necho mkinitcpio-ran\nexit ") + (failMkinitcpio ? "1\n" : "0\n"), 0755);
    WriteFile(binDir / "dracut",
              std::string("#!/bin/sh\necho dracut-ran\nexit ") + (failDracut ? "1\n" : "0\n"), 0755);
    WriteFile(binDir / "grub-mkconfig", "#!/bin/sh\necho grub-ran\nexit 0\n", 0755);
}

int main()
{
    std::string tmpl = (fs::temp_directory_path() / "kohiko-test-bootsplash-XXXXXX").string();
    assert(::mkdtemp(tmpl.data()));
    const fs::path tmp(tmpl);

    // 1. Validate built-in default theme & Plymouth script generation.
    const fs::path builtIn = fs::current_path() / "assets/boot-splash/themes/kohiko";
    BootSplashTheme def;
    std::string err;
    assert(BootSplashThemeEngine::LoadAndValidate(builtIn, true, def, err));
    assert(def.id == "kohiko");
    assert(def.bgMode == "ambient");
    assert(def.animMode == "bsp_tiles");
    assert(def.glows.size() == 2);
    assert(def.tiles.size() == 3);
    assert(def.bgFps == 15 && def.animFps == 30);

    const fs::path plyOut = tmp / "ply-gen";
    assert(BootSplashThemeEngine::GeneratePlymouthTheme(def, plyOut, "kohiko-active", err));
    std::string desc = ReadFile(plyOut / "kohiko-active.plymouth");
    std::string script = ReadFile(plyOut / "kohiko-active.script");
    assert(desc.find("ModuleName=script") != std::string::npos);
    assert(script.find("Plymouth.SetRefreshFunction") != std::string::npos);
    assert(script.find("Plymouth.SetDisplayPasswordFunction") != std::string::npos);
    assert(script.find("tile-0.png") != std::string::npos);
    assert(script.find("%") != std::string::npos); // modulo tick throttle (no fake percent text)
    assert(script.find("Loading ") == std::string::npos);
    assert(fs::exists(plyOut / "glows_glow-blue.png"));
    assert(fs::exists(plyOut / "animation_tile-0.png"));

    // 2. Validate minimal static example theme & custom import/remove workflow.
    const fs::path exampleDir = fs::current_path() / "docs/examples/minimal-boot-splash-theme";
    BootSplashTheme ex;
    assert(BootSplashThemeEngine::LoadAndValidate(exampleDir, false, ex, err));
    assert(ex.bgMode == "static" && ex.animMode == "none");

    const fs::path userThemes = tmp / "user-themes";
    std::string importedId;
    assert(BootSplashThemeEngine::ImportTheme(exampleDir, userThemes, importedId, err));
    assert(importedId == "minimal-static");

    // Archive imports (.tar.gz and .zip)
    const fs::path tgzPath = tmp / "sample.tar.gz";
    const fs::path zipPath = tmp / "sample.zip";
    std::string rcCmd1 = "bsdtar -czf '" + tgzPath.string() + "' -C '" + exampleDir.parent_path().string() + "' minimal-boot-splash-theme";
    assert(std::system(rcCmd1.c_str()) == 0);
    assert(BootSplashThemeEngine::ImportTheme(tgzPath, userThemes, importedId, err));
    assert(importedId == "minimal-static");

    std::string rcCmd2 = "bsdtar -a -cf '" + zipPath.string() + "' -C '" + exampleDir.parent_path().string() + "' minimal-boot-splash-theme";
    assert(std::system(rcCmd2.c_str()) == 0);
    assert(BootSplashThemeEngine::ImportTheme(zipPath, userThemes, importedId, err));
    assert(importedId == "minimal-static");

    // Listing & built-in removal protection
    auto list = BootSplashThemeEngine::ListInstalledThemes(builtIn, userThemes);
    assert(list.size() == 2);
    assert(!BootSplashThemeEngine::RemoveUserTheme("kohiko", userThemes, err));
    assert(BootSplashThemeEngine::RemoveUserTheme("minimal-static", userThemes, err));
    assert(BootSplashThemeEngine::ListInstalledThemes(builtIn, userThemes).size() == 1);

    // 3. Security rejection tests
    // 3a. Reserved id 'kohiko'
    {
        fs::path bad = tmp / "bad-reserved";
        WriteMinimalPng(bad / "bg.png", 64, 64);
        WriteFile(bad / "theme.json", R"({"schema_version":1,"id":"kohiko","background":{"mode":"static","image":"bg.png"}})");
        assert(!BootSplashThemeEngine::ImportTheme(bad, userThemes, importedId, err));
    }
    // 3b. Invalid JSON & bad schema
    {
        fs::path bad = tmp / "bad-json";
        WriteFile(bad / "theme.json", "{not valid json");
        assert(!BootSplashThemeEngine::LoadAndValidate(bad, false, ex, err));
        WriteFile(bad / "theme.json", R"({"schema_version":99,"id":"bad"})");
        assert(!BootSplashThemeEngine::LoadAndValidate(bad, false, ex, err));
    }
    // 3c. Corrupt PNG
    {
        fs::path bad = tmp / "bad-png";
        WriteFile(bad / "bg.png", "not-a-png");
        WriteFile(bad / "theme.json", R"({"schema_version":1,"id":"corrupt-png","background":{"mode":"static","image":"bg.png"}})");
        assert(!BootSplashThemeEngine::LoadAndValidate(bad, false, ex, err));
    }
    // 3d. Oversized PNG dimensions (IHDR bomb)
    {
        fs::path bad = tmp / "bad-big";
        WriteMinimalPng(bad / "bg.png", 10000, 10000);
        WriteFile(bad / "theme.json", R"({"schema_version":1,"id":"big-png","background":{"mode":"static","image":"bg.png"}})");
        assert(!BootSplashThemeEngine::LoadAndValidate(bad, false, ex, err));
    }
    // 3e. >64 MiB total decoded RGBA memory via multiple large valid PNGs
    {
        fs::path bad = tmp / "bad-mem";
        WriteMinimalPng(bad / "bg.png", 3840, 2160);       // 31.64 MiB
        WriteMinimalPng(bad / "preview.png", 3840, 2160);  // 31.64 MiB
        WriteMinimalPng(bad / "wordmark.png", 1024, 1024); //  4.00 MiB -> 67.28 MiB > 64 MiB
        WriteFile(bad / "theme.json",
                  R"({"schema_version":1,"id":"mem-bomb","background":{"mode":"static","image":"bg.png"},"wordmark":{"image":"wordmark.png"},"fallback":{"preview":"preview.png"}})");
        assert(!BootSplashThemeEngine::LoadAndValidate(bad, false, ex, err));
    }
    // 3f. >60 animation frames
    {
        fs::path bad = tmp / "bad-frames";
        std::ostringstream arr;
        for (int i = 0; i < 61; ++i)
        {
            std::string fn = "f" + std::to_string(i) + ".png";
            WriteMinimalPng(bad / fn, 8, 8);
            if (i) arr << ",";
            arr << "\"" << fn << "\"";
        }
        WriteFile(bad / "theme.json",
                  R"({"schema_version":1,"id":"too-many-frames","animation":{"mode":"frames","frames":[)" + arr.str() + "]}}");
        assert(!BootSplashThemeEngine::LoadAndValidate(bad, false, ex, err));
    }
    // 3g. Executable file, disallowed .script file, symlink, path traversal
    {
        fs::path bad = tmp / "bad-script";
        WriteMinimalPng(bad / "bg.png", 64, 64);
        WriteFile(bad / "evil.script", "boom");
        WriteFile(bad / "theme.json", R"({"schema_version":1,"id":"evil-script","background":{"mode":"static","image":"bg.png"}})");
        assert(!BootSplashThemeEngine::LoadAndValidate(bad, false, ex, err));

        fs::remove(bad / "evil.script");
        ::chmod((bad / "bg.png").c_str(), 0755);
        assert(!BootSplashThemeEngine::LoadAndValidate(bad, false, ex, err));

        ::chmod((bad / "bg.png").c_str(), 0644);
        ::symlink("/etc/passwd", (bad / "link.png").c_str());
        assert(!BootSplashThemeEngine::LoadAndValidate(bad, false, ex, err));

        fs::remove(bad / "link.png");
        WriteFile(bad / "theme.json", R"({"schema_version":1,"id":"trav","background":{"mode":"static","image":"../etc/passwd.png"}})");
        assert(!BootSplashThemeEngine::LoadAndValidate(bad, false, ex, err));
    }
    // 3h. Malicious path traversal inside archive
    {
        fs::path evilArchive = tmp / "evil.tar";
        std::string py =
            "import io, tarfile\n"
            "with tarfile.open('" + evilArchive.string() + "', 'w') as t:\n"
            "  data = b'bad'\n"
            "  ti = tarfile.TarInfo('../escape.png')\n"
            "  ti.size = len(data)\n"
            "  t.addfile(ti, io.BytesIO(data))\n";
        assert(std::system(("python3 -c \"" + py + "\"").c_str()) == 0);
        assert(!BootSplashThemeEngine::ImportTheme(evilArchive, userThemes, importedId, err));
    }

    // 4. Pure config patcher tests (systemd, udev, unrelated options preservation)
    {
        std::string out;
        bool changed = false, added = false;
        assert(BootSplashSystem::PatchMkinitcpioHooks(
            "HOOKS=(base systemd autodetect kms block)\n", true, false, out, changed, added, err));
        assert(changed && added);
        assert(out == "HOOKS=(base systemd plymouth autodetect kms block)\n");

        // Idempotent second enable
        assert(BootSplashSystem::PatchMkinitcpioHooks(out, true, false, out, changed, added, err));
        assert(!changed && !added);

        // udev hook variant
        assert(BootSplashSystem::PatchMkinitcpioHooks(
            "HOOKS=(base udev autodetect block)\n", true, false, out, changed, added, err));
        assert(changed && out == "HOOKS=(base udev plymouth autodetect block)\n");

        // Disable removes plymouth cleanly
        assert(BootSplashSystem::PatchMkinitcpioHooks(out, false, true, out, changed, added, err));
        assert(changed && out == "HOOKS=(base udev autodetect block)\n");
    }

    // 5. Fake-rootfs end-to-end integration tests
    const fs::path fakeRoot = tmp / "rootfs";
    const fs::path mockBin = tmp / "mockbin";
    std::string msg;

    // 5a. Plymouth absent / unsupported
    MakeFakeRoot(fakeRoot, "systemd-boot", "mkinitcpio", "base systemd kms", false);
    auto st = BootSplashSystem::Probe(fakeRoot);
    assert(!st.supported && !st.plymouthAvailable);

    // 5b. systemd-boot + mkinitcpio enable/idempotency/disable round-trip
    MakeFakeRoot(fakeRoot, "systemd-boot", "mkinitcpio");
    MakeMockBin(mockBin, false, false);
    std::string origEntry = ReadFile(fakeRoot / "boot/loader/entries/arch-zen.conf");
    std::string origMkinit = ReadFile(fakeRoot / "etc/mkinitcpio.conf");
    BootSplashOptions opts{fakeRoot, mockBin, builtIn, "kohiko", false};
    assert(BootSplashSystem::Apply(opts, msg));
    assert(ReadFile(fakeRoot / "etc/mkinitcpio.conf").find("systemd plymouth") != std::string::npos);
    std::string entryAfter = ReadFile(fakeRoot / "boot/loader/entries/arch-zen.conf");
    assert(entryAfter.find("usbcore.autosuspend=-1") != std::string::npos);
    assert(entryAfter.find("quiet splash") != std::string::npos);
    assert(BootSplashSystem::Probe(fakeRoot).enabled);
    assert(BootSplashSystem::Probe(fakeRoot).stateFileExists);
    assert(!BootSplashSystem::Probe(fakeRoot).userDisabled);
    assert(BootSplashSystem::Probe(fakeRoot).activeThemeId == "kohiko");

    // Idempotent repeat apply
    assert(BootSplashSystem::Apply(opts, msg));
    assert(ReadFile(fakeRoot / "boot/loader/entries/arch-zen.conf") == entryAfter);

    // Disable restores visible logs, removes plymouth hook we added, marks userDisabled, preserves theme id
    assert(BootSplashSystem::Disable(opts, msg));
    assert(!BootSplashSystem::Probe(fakeRoot).enabled);
    assert(BootSplashSystem::Probe(fakeRoot).stateFileExists);
    assert(BootSplashSystem::Probe(fakeRoot).userDisabled);
    assert(BootSplashSystem::Probe(fakeRoot).activeThemeId == "kohiko");
    assert(ReadFile(fakeRoot / "etc/mkinitcpio.conf") == origMkinit);
    assert(ReadFile(fakeRoot / "boot/loader/entries/arch-zen.conf") == origEntry);

    // 5c. Failed initramfs regeneration -> byte-for-byte automatic rollback!
    MakeFakeRoot(fakeRoot, "systemd-boot", "mkinitcpio");
    MakeMockBin(mockBin, /*failMkinitcpio=*/true, false);
    origEntry = ReadFile(fakeRoot / "boot/loader/entries/arch-zen.conf");
    origMkinit = ReadFile(fakeRoot / "etc/mkinitcpio.conf");
    assert(!BootSplashSystem::Apply(opts, msg));
    assert(ReadFile(fakeRoot / "etc/mkinitcpio.conf") == origMkinit);
    assert(ReadFile(fakeRoot / "boot/loader/entries/arch-zen.conf") == origEntry);
    assert(!BootSplashSystem::Probe(fakeRoot).enabled);

    // 5d. GRUB + dracut enable/disable
    MakeFakeRoot(fakeRoot, "grub", "dracut");
    MakeMockBin(mockBin, false, false);
    assert(BootSplashSystem::Apply(opts, msg));
    assert(fs::exists(fakeRoot / "etc/dracut.conf.d/60-kohiko-bootsplash.conf"));
    assert(ReadFile(fakeRoot / "etc/default/grub").find("quiet splash") != std::string::npos);
    assert(ReadFile(fakeRoot / "etc/default/grub").find("rootdelay=2") != std::string::npos);
    assert(BootSplashSystem::Disable(opts, msg));
    assert(!fs::exists(fakeRoot / "etc/dracut.conf.d/60-kohiko-bootsplash.conf"));
    assert(ReadFile(fakeRoot / "etc/default/grub").find("splash") == std::string::npos);
    assert(ReadFile(fakeRoot / "etc/default/grub").find("rootdelay=2") != std::string::npos);

    // 5e. Manual rollback restores snapshot
    MakeFakeRoot(fakeRoot, "systemd-boot", "mkinitcpio");
    MakeMockBin(mockBin, false, false);
    origEntry = ReadFile(fakeRoot / "boot/loader/entries/arch-zen.conf");
    origMkinit = ReadFile(fakeRoot / "etc/mkinitcpio.conf");
    assert(BootSplashSystem::Apply(opts, msg));
    assert(BootSplashSystem::Rollback(opts, msg));
    assert(ReadFile(fakeRoot / "etc/mkinitcpio.conf") == origMkinit);
    assert(ReadFile(fakeRoot / "boot/loader/entries/arch-zen.conf") == origEntry);

    // 5f. Animated frames-mode theme validation + Plymouth fr_img[0..3] generation
    {
        fs::path framesTheme = tmp / "frames-theme";
        WriteMinimalPng(framesTheme / "bg.png", 64, 64);
        for (int i = 0; i < 4; ++i)
            WriteMinimalPng(framesTheme / ("f" + std::to_string(i) + ".png"), 32, 32);
        WriteFile(framesTheme / "theme.json",
                  R"({"schema_version":1,"id":"anim-frames","name":"Anim Frames","background":{"mode":"static","image":"bg.png"},"animation":{"mode":"frames","fps":24,"period_ms":1000,"frames":["f0.png","f1.png","f2.png","f3.png"]}})");
        BootSplashTheme ft;
        assert(BootSplashThemeEngine::LoadAndValidate(framesTheme, false, ft, err));
        assert(ft.animMode == "frames" && ft.frames.size() == 4);
        fs::path ftOut = tmp / "ply-frames";
        assert(BootSplashThemeEngine::GeneratePlymouthTheme(ft, ftOut, "kohiko-frames", err));
        std::string fScript = ReadFile(ftOut / "kohiko-frames.script");
        assert(fScript.find("fr_img[0]") != std::string::npos);
        assert(fScript.find("fr_img[3]") != std::string::npos);
        assert(fScript.find("fr_spr.SetImage") != std::string::npos);
    }

    // 5g. Permission failure on read-only fake rootfs returns false cleanly (non-root only)
    if (::geteuid() != 0)
    {
        MakeFakeRoot(fakeRoot, "systemd-boot", "mkinitcpio");
        MakeMockBin(mockBin, false, false);
        ::chmod((fakeRoot / "etc").c_str(), 0555);
        bool permOk = BootSplashSystem::Apply(opts, msg);
        ::chmod((fakeRoot / "etc").c_str(), 0755);
        assert(!permOk);
        assert(!BootSplashSystem::Probe(fakeRoot).enabled);
    }

    // 5h. Direct CLI smoke test of kohiko-bootsplash-helper (status, dry-run, apply, disable, rollback)
    fs::path helperBin = fs::current_path() / "kohiko-bootsplash-helper";
    if (!fs::is_regular_file(helperBin))
        helperBin = fs::current_path().parent_path() / "kohiko-bootsplash-helper";
    if (fs::is_regular_file(helperBin))
    {
        MakeFakeRoot(fakeRoot, "systemd-boot", "mkinitcpio");
        MakeMockBin(mockBin, false, false);
        auto runHelper = [&](const std::string& args) {
            return std::system(("'" + helperBin.string() + "' " + args + " >/dev/null 2>&1").c_str());
        };
        std::string common = " --root '" + fakeRoot.string() + "' --mock-bin '" + mockBin.string() + "'";
        assert(runHelper("status" + common) == 0);
        assert(runHelper("plan --theme-id kohiko" + common) == 0);
        assert(runHelper("apply --theme-dir '" + builtIn.string() + "' --theme-id kohiko --dry-run" + common) == 0);
        assert(!BootSplashSystem::Probe(fakeRoot).enabled);
        assert(runHelper("apply --theme-dir '" + builtIn.string() + "' --theme-id kohiko" + common) == 0);
        assert(BootSplashSystem::Probe(fakeRoot).enabled);
        assert(runHelper("disable" + common) == 0);
        assert(!BootSplashSystem::Probe(fakeRoot).enabled);
        assert(runHelper("rollback" + common) == 0);
        assert(BootSplashSystem::Probe(fakeRoot).enabled);
    }

    fs::remove_all(tmp);
    std::cout << "PASS: BootSplash validation, security rejections, Plymouth script generation, fake-rootfs transactions, and rollback verified\n";
    return 0;
}
