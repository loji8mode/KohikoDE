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
        std::cerr << "Usage: kohiko-bootsplash-helper <status|plan|apply|disable|rollback|finish-handoff|restore-vt> [options]\n";
        return 2;
    }

    std::string cmd = argv[1];
    Kohiko::BootSplashOptions opts;
    bool verify = false;
    bool timedOut = false;
    std::string restoreTty = "tty1";
    for (int i = 2; i < argc; ++i)
    {
        std::string arg = argv[i];
        if (cmd == "restore-vt" && i == 2 && !arg.starts_with("--"))
            restoreTty = arg;
        else if (arg == "--timeout")
            timedOut = true;
        else if (arg == "--root" && i + 1 < argc)
            opts.root = argv[++i];
        else if (arg == "--mock-bin" && i + 1 < argc)
            opts.mockBinDir = argv[++i];
        else if (arg == "--theme-dir" && i + 1 < argc)
            opts.themeDir = argv[++i];
        else if (arg == "--theme-id" && i + 1 < argc)
            opts.themeId = argv[++i];
        else if (arg == "--dry-run")
            opts.dryRun = true;
        else if (arg == "--verify")
            verify = true;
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
        auto st = Kohiko::BootSplashSystem::Probe(opts.root, verify, opts);
        std::string inc;
        for (std::size_t i = 0; i < st.incompleteComponents.size(); ++i)
        {
            if (i) inc += ',';
            inc += st.incompleteComponents[i];
        }
        std::cout << "plymouth=" << (st.plymouthAvailable ? "yes" : "no") << "\n"
                  << "script_plugin=" << (st.plymouthScriptPlugin ? "yes" : "no") << "\n"
                  << "bootloader=" << st.bootloader << "\n"
                  << "initramfs=" << st.initramfs << "\n"
                  << "supported=" << (st.supported ? "yes" : "no") << "\n"
                  << "configured=" << (st.stateFileExists ? "yes" : "no") << "\n"
                  << "transaction_in_progress=" << (st.transactionInProgress ? "yes" : "no") << "\n"
                  << "theme_selected=" << (st.themeSelected ? "yes" : "no") << "\n"
                  << "hook_configured=" << (st.hookConfigured ? "yes" : "no") << "\n"
                  << "boot_params_configured=" << (st.bootParamsConfigured ? "yes" : "no") << "\n"
                  << "initramfs_verified=" << (st.initramfsVerified ? "yes" : "no") << "\n"
                  << "current_boot_splash=" << (st.currentBootHasSplash ? "yes" : "no") << "\n"
                  << "pending_reboot=" << (st.pendingReboot ? "yes" : "no") << "\n"
                  << "partially_configured=" << (st.partiallyConfigured ? "yes" : "no") << "\n"
                  << "enabled=" << (st.enabled ? "yes" : "no") << "\n"
                  << "handoff_configured=" << (st.handoffConfigured ? "yes" : "no") << "\n"
                  << "user_disabled=" << (st.userDisabled ? "yes" : "no") << "\n"
                  << "active_theme_id=" << st.activeThemeId << "\n"
                  << "active_theme_name=" << st.activeThemeName << "\n"
                  << "incomplete=" << inc << "\n"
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
                  << "  - Bootloader: " << st.bootloader << " (add quiet splash if missing; preserve unrelated options)\n";
        for (const auto& e : st.linuxEntries)
        {
            std::cout << "    * Entry: " << e.entryPath.filename().string()
                      << (e.isDefault ? " (default/active)" : "")
                      << " -> " << e.initramfsPath.filename().string()
                      << (e.hasSplash ? " [splash present]" : " [will add splash]") << "\n";
        }
        std::cout << "  - Initramfs: " << st.initramfs << " (enable plymouth hook/module and rebuild active kernel first)\n";
        if (st.initramfs == "mkinitcpio" && !st.mkinitcpioHasKms)
            std::cout << "    * Note: 'kms' hook is not in HOOKS (recommended for early DRM graphics)\n";
        std::cout << "  - Theme: " << (opts.themeId.empty() ? std::string("kohiko") : opts.themeId) << "\n"
                  << "  - Kernel quiet params: quiet splash loglevel=3 rd.udev.log_level=3 vt.global_cursor_default=0 systemd.show_status=auto rd.systemd.show_status=auto (preserving existing values)\n"
                  << "  - Plymouth config: /etc/plymouth/plymouthd.conf (Theme=kohiko-active, ShowDelay=0, UseSimpledrmNoLuks=1)\n"
                  << "  - Backup & rollback: /var/lib/kohiko/boot-splash-backup/\n";
        if (!st.hasDisplayManager && st.hasConsoleAutologin)
            std::cout << "  - Console handoff (two-phase): plymouth-quit.service.d/60-kohiko-bootsplash.conf (plymouth deactivate)\n"
                      << "                                 plymouth-quit-wait.service.d/60-kohiko-bootsplash.conf\n"
                      << "                                 getty@tty1.service.d/61-kohiko-plymouth-handoff.conf (Type=simple, TTYReset=no, --noissue)\n"
                      << "                                 kohiko-plymouth-finish.{path,service} + kohiko-plymouth-fallback.{timer,service} (20s)\n"
                      << "                                 Use `exec kohiko-startx` in your login profile for flicker-free Xorg handoff.\n";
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
    else if (cmd == "finish-handoff")
    {
        ok = Kohiko::BootSplashSystem::FinishHandoff(opts, timedOut, message);
    }
    else if (cmd == "restore-vt")
    {
        ok = Kohiko::BootSplashSystem::RestoreVt(restoreTty, message);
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
