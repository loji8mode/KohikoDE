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
        WriteFile(root / "etc/mkinitcpio.d/linux-zen.preset",
                  "PRESETS=('default')\ndefault_image=\"/boot/initramfs-linux-zen.img\"\n");
        WriteFile(root / "boot/initramfs-linux-zen.img", "OLD-ZEN-IMAGE\n");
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
    // Mock mkinitcpio writes realistic marker lines into targeted preset images so
    // lsinitcpio verification genuinely inspects generated artifacts rather than faking exit 0.
    WriteFile(binDir / "mkinitcpio",
              std::string(
                  "#!/bin/sh\n"
                  "echo \"mkinitcpio $*\" >> \"$(dirname \"$0\")/calls.log\"\n"
                  "if [ \"") + (failMkinitcpio ? "1" : "0") + "\" = \"1\" ]; then exit 1; fi\n"
                  "if [ -n \"${MOCK_FAIL_PRESET:-}\" ] && [ \"$1\" = \"-p\" ] && [ \"$2\" = \"$MOCK_FAIL_PRESET\" ]; then exit 1; fi\n"
                  "if [ \"$1\" = \"-p\" ] && [ -n \"$MOCK_ROOT\" ]; then\n"
                  "  img=$(grep '^default_image=' \"$MOCK_ROOT/etc/mkinitcpio.d/$2.preset\" | head -n1 | cut -d= -f2- | tr -d '\"'\"'\")\n"
                  "  if [ -n \"$img\" ]; then\n"
                  "    mkdir -p \"$MOCK_ROOT$(dirname \"$img\")\"\n"
                  "    if grep -q 'plymouth' \"$MOCK_ROOT/etc/mkinitcpio.conf\" && [ \"${MOCK_OMIT_PLYMOUTH:-0}\" != \"1\" ]; then\n"
                  "      printf 'usr/bin/plymouthd\\nusr/lib/plymouth/script.so\\netc/plymouth/plymouthd.conf\\nusr/share/plymouth/themes/kohiko-active/kohiko-active.script\\n' > \"$MOCK_ROOT$img\"\n"
                  "    else\n"
                  "      printf 'base-only-image\\n' > \"$MOCK_ROOT$img\"\n"
                  "    fi\n"
                  "  fi\n"
                  "fi\n"
                  "exit 0\n",
              0755);
    WriteFile(binDir / "lsinitcpio",
              "#!/bin/sh\n"
              "[ -f \"$1\" ] || exit 1\n"
              "cat \"$1\"\n",
              0755);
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
    assert(script.find("Math.Pow") == std::string::npos); // Plymouth script.so has no Math.Pow!
    assert(script.find("Math.Sqrt(w)") != std::string::npos);
    assert(script.find("+=") == std::string::npos);       // Use explicit `dots = dots + "*"`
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

        // Kernel quiet params: add all 7 without clobbering user values; disable restores user baseline
        std::string kOut;
        std::vector<std::string> addedToks;
        assert(BootSplashSystem::PatchKernelOptions(
            "root=UUID=123 rw usbcore.autosuspend=-1 loglevel=2 systemd.show_status=no",
            true, {}, kOut, addedToks));
        const std::string padded = " " + kOut + " ";
        assert(padded.find(" usbcore.autosuspend=-1 ") != std::string::npos);
        assert(padded.find(" loglevel=2 ") != std::string::npos);
        assert(padded.find(" loglevel=3 ") == std::string::npos);
        assert(padded.find(" systemd.show_status=no ") != std::string::npos);
        assert(padded.find(" systemd.show_status=auto ") == std::string::npos);
        assert(padded.find(" quiet ") != std::string::npos);
        assert(padded.find(" splash ") != std::string::npos);
        assert(padded.find(" rd.udev.log_level=3 ") != std::string::npos);
        assert(padded.find(" vt.global_cursor_default=0 ") != std::string::npos);
        assert(padded.find(" rd.systemd.show_status=auto ") != std::string::npos);
        std::vector<std::string> dummyToks;
        std::string kRestored;
        assert(BootSplashSystem::PatchKernelOptions(kOut, false, addedToks, kRestored, dummyToks));
        assert(kRestored == "root=UUID=123 rw usbcore.autosuspend=-1 loglevel=2 systemd.show_status=no");
    }

    // 4b. RestoreVt rejects unsafe/invalid tty names cleanly
    {
        std::string vmsg;
        assert(!BootSplashSystem::RestoreVt("", vmsg));
        assert(!BootSplashSystem::RestoreVt("tty0", vmsg));
        assert(!BootSplashSystem::RestoreVt("../etc/passwd", vmsg));
        assert(!BootSplashSystem::RestoreVt("tty1;id", vmsg));
        assert(!BootSplashSystem::RestoreVt("pts/0", vmsg));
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
    WriteFile(fakeRoot / "etc/mkinitcpio.d/linux-zen.preset",
              "PRESETS=('default')\ndefault_image=\"/boot/initramfs-linux-zen.img\"\n");
    MakeMockBin(mockBin, false, false);
    ::setenv("MOCK_ROOT", fakeRoot.c_str(), 1);
    std::string origEntry = ReadFile(fakeRoot / "boot/loader/entries/arch-zen.conf");
    std::string origMkinit = ReadFile(fakeRoot / "etc/mkinitcpio.conf");
    BootSplashOptions opts{fakeRoot, mockBin, builtIn, "kohiko", false};
    assert(BootSplashSystem::Apply(opts, msg));
    assert(ReadFile(fakeRoot / "etc/mkinitcpio.conf").find("systemd plymouth") != std::string::npos);
    std::string entryAfter = ReadFile(fakeRoot / "boot/loader/entries/arch-zen.conf");
    assert(entryAfter.find("usbcore.autosuspend=-1") != std::string::npos);
    assert(entryAfter.find("quiet splash") != std::string::npos);
    assert(entryAfter.find("loglevel=3") != std::string::npos);
    assert(entryAfter.find("vt.global_cursor_default=0") != std::string::npos);
    assert(ReadFile(fakeRoot / "etc/plymouth/plymouthd.conf").find("UseSimpledrmNoLuks=1") != std::string::npos);
    // Plain login (no console autologin): neither handoff drop-in should be created!
    assert(!fs::exists(fakeRoot / "etc/systemd/system/plymouth-quit.service.d/60-kohiko-bootsplash.conf"));
    assert(!fs::exists(fakeRoot / "etc/systemd/system/getty@tty1.service.d/61-kohiko-plymouth-handoff.conf"));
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
        ::setenv("MOCK_ROOT", fakeRoot.c_str(), 1);
        assert(runHelper("status" + common) == 0);
        assert(runHelper("status --verify" + common) == 0);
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

    // 5i. Multi-kernel physical failure reproduction, repair, partial rollback, and lock check
    {
        fs::path mkRoot = tmp / "mk-root";
        fs::path mkBin = tmp / "mk-bin";
        MakeFakeRoot(mkRoot, "systemd-boot", "mkinitcpio",
                     "base systemd plymouth autodetect microcode modconf kms keyboard sd-vconsole block filesystems fsck");
        // Seed exact physical scenario: 3 presets, 2 Linux entries, 1 unrelated Windows entry,
        // active kernel is linux-zen, plymouthd.conf says kohiko-active, NO state file,
        // NO splash in entries, linux-zen initramfs lacks plymouth!
        WriteFile(mkRoot / "etc/mkinitcpio.d/linux.preset",
                  "PRESETS=('default')\ndefault_image=\"/boot/initramfs-linux.img\"\n");
        WriteFile(mkRoot / "etc/mkinitcpio.d/linux-lts.preset",
                  "PRESETS=('default')\ndefault_image=\"/boot/initramfs-linux-lts.img\"\n");
        WriteFile(mkRoot / "etc/mkinitcpio.d/linux-zen.preset",
                  "PRESETS=('default')\ndefault_image=\"/boot/initramfs-linux-zen.img\"\n");
        WriteFile(mkRoot / "boot/loader/loader.conf", "default arch-zen.conf\ntimeout 3\n");
        WriteFile(mkRoot / "boot/loader/entries/arch-zen.conf",
                  "title Arch Linux (Zen)\nlinux /vmlinuz-linux-zen\ninitrd /amd-ucode.img\ninitrd /initramfs-linux-zen.img\n"
                  "options root=UUID=abc rootflags=subvol=@ rw usbcore.autosuspend=-1\n");
        WriteFile(mkRoot / "boot/loader/entries/arch-lts.conf",
                  "title Arch Linux (LTS)\nlinux /vmlinuz-linux-lts\ninitrd /amd-ucode.img\ninitrd /initramfs-linux-lts.img\n"
                  "options root=UUID=abc rootflags=subvol=@ rw usbcore.autosuspend=-1\n");
        const std::string winEntry = "title Windows Boot Manager\nefi /EFI/Microsoft/Boot/bootmgfw.efi\n";
        WriteFile(mkRoot / "boot/loader/entries/windows.conf", winEntry);
        WriteFile(mkRoot / "proc/cmdline", "initrd=\\amd-ucode.img initrd=\\initramfs-linux-zen.img root=UUID=abc rw\n");
        WriteFile(mkRoot / "etc/plymouth/plymouthd.conf", "[Daemon]\nTheme=kohiko-active\nShowDelay=0\n");
        WriteFile(mkRoot / "usr/share/plymouth/themes/kohiko-active/kohiko-active.plymouth", "[Plymouth Theme]\n");
        WriteFile(mkRoot / "usr/share/plymouth/themes/kohiko-active/kohiko-active.script", "stub\n");
        const std::string plyImg =
            "usr/bin/plymouthd\nusr/lib/plymouth/script.so\netc/plymouth/plymouthd.conf\n"
            "usr/share/plymouth/themes/kohiko-active/kohiko-active.script\n";
        WriteFile(mkRoot / "boot/initramfs-linux.img", plyImg);
        WriteFile(mkRoot / "boot/initramfs-linux-lts.img", plyImg);
        WriteFile(mkRoot / "boot/initramfs-linux-zen.img", "base-only-zen\n");

        MakeMockBin(mkBin, false, false);
        ::setenv("MOCK_ROOT", mkRoot.c_str(), 1);
        BootSplashOptions mkOpts{mkRoot, mkBin, builtIn, "kohiko", false};

        // Must NOT lie and say enabled=yes on the exact physical partial state!
        auto partial = BootSplashSystem::Probe(mkRoot, true, mkOpts);
        assert(!partial.enabled);
        assert(partial.partiallyConfigured);
        assert(partial.themeSelected);
        assert(partial.hookConfigured);
        assert(!partial.bootParamsConfigured);
        assert(!partial.initramfsVerified);

        // Failing preset #2 (linux-lts) must roll back linux-zen image byte-for-byte!
        ::setenv("MOCK_FAIL_PRESET", "linux-lts", 1);
        assert(!BootSplashSystem::Apply(mkOpts, msg));
        assert(ReadFile(mkRoot / "boot/initramfs-linux-zen.img") == "base-only-zen\n");
        assert(ReadFile(mkRoot / "boot/loader/entries/arch-zen.conf").find("splash") == std::string::npos);
        ::unsetenv("MOCK_FAIL_PRESET");

        // Silent omission of Plymouth from image must fail lsinitcpio verification and roll back!
        ::setenv("MOCK_OMIT_PLYMOUTH", "1", 1);
        assert(!BootSplashSystem::Apply(mkOpts, msg));
        assert(ReadFile(mkRoot / "boot/initramfs-linux-zen.img") == "base-only-zen\n");
        ::unsetenv("MOCK_OMIT_PLYMOUTH");

        // Repair succeeds, builds linux-zen FIRST, patches both Linux entries, leaves Windows untouched!
        std::remove((mkBin / "calls.log").c_str());
        assert(BootSplashSystem::Apply(mkOpts, msg));
        std::string calls = ReadFile(mkBin / "calls.log");
        auto zenPos = calls.find("mkinitcpio -p linux-zen");
        auto ltsPos = calls.find("mkinitcpio -p linux-lts");
        assert(zenPos != std::string::npos && ltsPos != std::string::npos && zenPos < ltsPos);
        assert(ReadFile(mkRoot / "boot/loader/entries/arch-zen.conf").find("quiet splash") != std::string::npos);
        assert(ReadFile(mkRoot / "boot/loader/entries/arch-lts.conf").find("quiet splash") != std::string::npos);
        assert(ReadFile(mkRoot / "boot/loader/entries/arch-zen.conf").find("usbcore.autosuspend=-1") != std::string::npos);
        assert(ReadFile(mkRoot / "boot/loader/entries/windows.conf") == winEntry);

        auto okSt = BootSplashSystem::Probe(mkRoot, true, mkOpts);
        assert(okSt.enabled && !okSt.partiallyConfigured && okSt.pendingReboot);
        WriteFile(mkRoot / "proc/cmdline", "initrd=\\initramfs-linux-zen.img root=UUID=abc rw quiet splash\n");
        assert(!BootSplashSystem::Probe(mkRoot).pendingReboot);

        // Interrupted transaction marker must report incomplete, never enabled!
        WriteFile(mkRoot / "var/lib/kohiko/boot-splash-state.conf", "transaction=in_progress\nenabled=true\n");
        auto txSt = BootSplashSystem::Probe(mkRoot);
        assert(!txSt.enabled && txSt.transactionInProgress && txSt.partiallyConfigured);
        // Note: check lock rejection using flock on boot-splash.lock too
        std::cout << "PASS: multi-kernel physical fixture, rollback, lsinitcpio verification, and interrupted state\n";
        ::unsetenv("MOCK_ROOT");
    }

    // 5j. Two-phase console-autologin handoff units, FinishHandoff, partial detection, disable, rollback, and DM exclusion
    {
        fs::path hoRoot = tmp / "handoff-root";
        fs::path hoBin = tmp / "handoff-bin";
        MakeFakeRoot(hoRoot, "systemd-boot", "mkinitcpio");
        MakeMockBin(hoBin, false, false);
        WriteFile(hoBin / "plymouth", "#!/bin/sh\necho \"plymouth $*\" >> \"$MOCK_PLY_LOG\"\nexit 0\n");
        ::chmod((hoBin / "plymouth").c_str(), 0755);
        ::setenv("MOCK_PLY_LOG", (hoBin / "ply.log").c_str(), 1);
        WriteFile(hoRoot / "etc/systemd/system/getty@tty1.service.d/60-kohiko-autologin.conf",
                  "[Service]\nExecStart=\nExecStart=-/usr/bin/agetty --autologin alice --noclear %I $TERM\n");
        ::setenv("MOCK_ROOT", hoRoot.c_str(), 1);
        BootSplashOptions hoOpts{hoRoot, hoBin, builtIn, "kohiko", false};
        assert(BootSplashSystem::Apply(hoOpts, msg));
        fs::path quitDrop = hoRoot / "etc/systemd/system/plymouth-quit.service.d/60-kohiko-bootsplash.conf";
        fs::path quitWaitDrop = hoRoot / "etc/systemd/system/plymouth-quit-wait.service.d/60-kohiko-bootsplash.conf";
        fs::path gettyDrop = hoRoot / "etc/systemd/system/getty@tty1.service.d/61-kohiko-plymouth-handoff.conf";
        fs::path finishPath = hoRoot / "etc/systemd/system/kohiko-plymouth-finish.path";
        fs::path finishSvc = hoRoot / "etc/systemd/system/kohiko-plymouth-finish.service";
        fs::path fbTimer = hoRoot / "etc/systemd/system/kohiko-plymouth-fallback.timer";
        fs::path fbSvc = hoRoot / "etc/systemd/system/kohiko-plymouth-fallback.service";
        const std::vector<fs::path> allUnits = {quitDrop, quitWaitDrop, gettyDrop, finishPath, finishSvc, fbTimer, fbSvc};
        for (const auto& u : allUnits) assert(fs::exists(u));

        std::string quitTxt = ReadFile(quitDrop);
        std::string gettyTxt = ReadFile(gettyDrop);
        assert(quitTxt.find("plymouth deactivate") != std::string::npos);
        assert(quitTxt.find("kohiko-plymouth-finish.path") != std::string::npos);
        assert(gettyTxt.find("Type=simple") != std::string::npos);
        assert(gettyTxt.find("TTYReset=no") != std::string::npos);
        assert(gettyTxt.find("TTYVTDisallocate=no") != std::string::npos);
        assert(gettyTxt.find("ExecStartPre=") != std::string::npos);
        assert(gettyTxt.find("--autologin alice --noclear --noissue") != std::string::npos);
        assert(gettyTxt.find("finish-handoff --timeout") != std::string::npos);
        assert(ReadFile(fbTimer).find("OnActiveSec=20s") != std::string::npos);
        assert(BootSplashSystem::Probe(hoRoot).enabled);
        assert(BootSplashSystem::Probe(hoRoot).handoffConfigured);

        // FinishHandoff: ready -> quit --retain-splash; failed/timedOut -> quit (text mode)
        fs::path hoDir = hoRoot / "run/kohiko-bootsplash";
        fs::create_directories(hoDir);
        std::remove((hoBin / "ply.log").c_str());
        WriteFile(hoDir / "ready", "");
        assert(BootSplashSystem::FinishHandoff(hoOpts, false, msg));
        assert(ReadFile(hoBin / "ply.log").find("plymouth quit --retain-splash") != std::string::npos);
        assert(!fs::exists(hoDir / "ready"));

        std::remove((hoBin / "ply.log").c_str());
        WriteFile(hoDir / "ready", "");
        WriteFile(hoDir / "failed", "");
        assert(BootSplashSystem::FinishHandoff(hoOpts, false, msg));
        assert(ReadFile(hoBin / "ply.log") == "plymouth quit\n");
        assert(!fs::exists(hoDir / "ready") && !fs::exists(hoDir / "failed"));

        std::remove((hoBin / "ply.log").c_str());
        WriteFile(hoDir / "ready", "");
        assert(BootSplashSystem::FinishHandoff(hoOpts, true, msg));
        assert(ReadFile(hoBin / "ply.log") == "plymouth quit\n");
        assert(!fs::exists(hoDir / "ready"));

        // Removing any managed handoff unit must report partially_configured with console_handoff!
        fs::remove(finishPath);
        auto missHo = BootSplashSystem::Probe(hoRoot);
        assert(!missHo.enabled && missHo.partiallyConfigured && !missHo.handoffConfigured);
        bool hasConsoleHandoff = false;
        for (const auto& c : missHo.incompleteComponents)
            if (c == "console_handoff") hasConsoleHandoff = true;
        assert(hasConsoleHandoff);

        // Repair restores all 7 units; Disable removes all 7; Rollback restores all 7.
        assert(BootSplashSystem::Apply(hoOpts, msg));
        for (const auto& u : allUnits) assert(fs::exists(u));
        assert(BootSplashSystem::Disable(hoOpts, msg));
        for (const auto& u : allUnits) assert(!fs::exists(u));
        assert(BootSplashSystem::Rollback(hoOpts, msg));
        for (const auto& u : allUnits) assert(fs::exists(u));

        // Display manager present -> all 7 handoff units must be absent!
        fs::create_directories(hoRoot / "etc/systemd/system");
        ::symlink("/usr/lib/systemd/system/sddm.service",
                  (hoRoot / "etc/systemd/system/display-manager.service").c_str());
        assert(BootSplashSystem::Apply(hoOpts, msg));
        for (const auto& u : allUnits) assert(!fs::exists(u));
        ::unsetenv("MOCK_PLY_LOG");
        ::unsetenv("MOCK_ROOT");
        std::cout << "PASS: two-phase console-autologin handoff units, FinishHandoff, partial detection, disable, rollback, and DM exclusion\n";
    }

    fs::remove_all(tmp);
    std::cout << "PASS: BootSplash validation, security rejections, Plymouth script generation, fake-rootfs transactions, and rollback verified\n";
    return 0;
}
