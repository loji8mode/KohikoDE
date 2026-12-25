#include "BootSplashSystem.h"
#include "BootSplashTheme.h"

#include <cstdlib>
#include <iostream>
#include <string>
#include <unistd.h>

int main(int argc, char** argv)
{
    if (::geteuid() == 0)
    {
        // Sanitize privileged environment; use absolute system tool paths only.
        ::setenv("PATH", "/usr/bin:/usr/sbin:/bin:/sbin", 1);
        ::unsetenv("LD_PRELOAD");
        ::unsetenv("LD_LIBRARY_PATH");
        ::unsetenv("IFS");
    }

    if (argc < 2)
    {
        std::cerr << "Usage: kohiko-bootsplash-helper <status|plan|apply|disable|rollback> [options]\n";
        return 2;
    }

    std::string cmd = argv[1];
    Kohiko::BootSplashOptions opts;
    for (int i = 2; i < argc; ++i)
    {
        std::string arg = argv[i];
        if (arg == "--root" && i + 1 < argc)
            opts.root = argv[++i];
        else if (arg == "--mock-bin" && i + 1 < argc)
            opts.mockBinDir = argv[++i];
        else if (arg == "--theme-dir" && i + 1 < argc)
            opts.themeDir = argv[++i];
        else if (arg == "--theme-id" && i + 1 < argc)
            opts.themeId = argv[++i];
        else if (arg == "--dry-run")
            opts.dryRun = true;
        else
        {
            std::cerr << "Unknown or incomplete argument: " << arg << "\n";
            return 2;
        }
    }

    if (::geteuid() == 0 && (opts.root != "/" || !opts.mockBinDir.empty()))
    {
        std::cerr << "kohiko-bootsplash-helper: --root and --mock-bin are disallowed when running as root\n";
        return 1;
    }

    if (cmd == "status")
    {
        auto st = Kohiko::BootSplashSystem::Probe(opts.root);
        std::cout << "plymouth=" << (st.plymouthAvailable ? "yes" : "no") << "\n"
                  << "script_plugin=" << (st.plymouthScriptPlugin ? "yes" : "no") << "\n"
                  << "bootloader=" << st.bootloader << "\n"
                  << "initramfs=" << st.initramfs << "\n"
                  << "supported=" << (st.supported ? "yes" : "no") << "\n"
                  << "configured=" << (st.stateFileExists ? "yes" : "no") << "\n"
                  << "enabled=" << (st.enabled ? "yes" : "no") << "\n"
                  << "user_disabled=" << (st.userDisabled ? "yes" : "no") << "\n"
                  << "active_theme_id=" << st.activeThemeId << "\n"
                  << "active_theme_name=" << st.activeThemeName << "\n"
                  << "reason=" << st.reason << "\n";
        return 0;
    }

    if (cmd == "plan")
    {
        auto st = Kohiko::BootSplashSystem::Probe(opts.root);
        if (!st.supported)
        {
            std::cout << "Boot splash activation would be skipped: " << st.reason << "\n";
            return 0;
        }
        std::cout << "Boot splash activation plan:\n"
                  << "  - Bootloader: " << st.bootloader << " (add quiet splash if missing; preserve unrelated options)\n"
                  << "  - Initramfs: " << st.initramfs << " (enable plymouth hook/module and rebuild)\n"
                  << "  - Theme: " << (opts.themeId.empty() ? std::string("kohiko") : opts.themeId) << "\n"
                  << "  - Plymouth config: /etc/plymouth/plymouthd.conf (Theme=kohiko-active)\n"
                  << "  - Backup & rollback: /var/lib/kohiko/boot-splash-backup/\n";
        if (!st.hasDisplayManager && st.hasConsoleAutologin)
            std::cout << "  - Console handoff: /etc/systemd/system/getty@tty1.service.d/61-kohiko-plymouth-handoff.conf\n";
        return 0;
    }

    std::string message;
    bool ok = false;
    if (cmd == "apply")
    {
        if (opts.themeDir.empty())
        {
            std::cerr << "apply requires --theme-dir <path>\n";
            return 2;
        }
        ok = Kohiko::BootSplashSystem::Apply(opts, message);
    }
    else if (cmd == "disable")
    {
        ok = Kohiko::BootSplashSystem::Disable(opts, message);
    }
    else if (cmd == "rollback")
    {
        ok = Kohiko::BootSplashSystem::Rollback(opts, message);
    }
    else
    {
        std::cerr << "Unknown command: " << cmd << "\n";
        return 2;
    }

    if (ok)
    {
        std::cout << message << "\n";
        return 0;
    }
    std::cerr << message << "\n";
    return 1;
}
