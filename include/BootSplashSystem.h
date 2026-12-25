#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace Kohiko
{

struct BootSplashStatus
{
    bool plymouthAvailable = false;
    bool plymouthScriptPlugin = false;
    std::string bootloader;      // "systemd-boot", "grub", "unsupported"
    std::string initramfs;       // "mkinitcpio", "dracut", "unsupported"
    bool mkinitcpioUsesSystemd = false;
    bool mkinitcpioHasKms = false;
    bool hasDisplayManager = false;
    bool hasConsoleAutologin = false;
    bool enabled = false;
    bool stateFileExists = false;
    bool userDisabled = false;
    std::string activeThemeId;
    std::string activeThemeName;
    bool rebootRequired = false;
    bool supported = false;
    std::string reason;
    std::filesystem::path helperPath;
};

struct BootSplashOptions
{
    std::filesystem::path root = "/";
    std::filesystem::path mockBinDir; // honored ONLY when unprivileged (tests)
    std::filesystem::path themeDir;
    std::string themeId;
    bool dryRun = false;
};

struct BootSplashSystem
{
    static BootSplashStatus Probe(const std::filesystem::path& root = "/");
    static std::filesystem::path FindHelperPath();

    // Pure unit-testable configuration patchers (preserve unrelated settings).
    static bool PatchMkinitcpioHooks(
        const std::string& content,
        bool enable,
        bool removeOnDisable,
        std::string& outContent,
        bool& outChanged,
        bool& outAddedPlymouth,
        std::string& outError);

    static bool PatchKernelOptions(
        const std::string& optionsLine,
        bool enable,
        const std::vector<std::string>& previouslyAdded,
        std::string& outLine,
        std::vector<std::string>& outAddedTokens);

    static bool PatchGrubDefault(
        const std::string& content,
        bool enable,
        const std::vector<std::string>& previouslyAdded,
        std::string& outContent,
        std::vector<std::string>& outAddedTokens,
        bool& outChanged);

    static bool Apply(const BootSplashOptions& opts, std::string& outMessage);
    static bool Disable(const BootSplashOptions& opts, std::string& outMessage);
    static bool Rollback(const BootSplashOptions& opts, std::string& outMessage);
};

} // namespace Kohiko
