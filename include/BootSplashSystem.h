#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace Kohiko
{

struct BootEntryInfo
{
    std::filesystem::path entryPath;
    std::string title;
    std::string linuxPath;
    std::vector<std::string> initrdPaths;
    std::filesystem::path initramfsPath; // resolved non-microcode initrd path
    bool hasSplash = false;
    bool hasQuiet = false;
    bool isDefault = false;
};

struct MkinitcpioPresetInfo
{
    std::string presetName;              // e.g. filename stem under /etc/mkinitcpio.d/
    std::filesystem::path presetPath;
    std::vector<std::string> presets;    // e.g. ["default"]
    std::filesystem::path defaultImage;  // resolved <preset>_image path
    std::filesystem::path fallbackImage; // optional fallback image path
};

struct BootSplashOptions
{
    std::filesystem::path root = "/";
    std::filesystem::path mockBinDir; // honored ONLY when unprivileged (tests)
    std::filesystem::path themeDir;
    std::string themeId;
    bool dryRun = false;
};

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
    bool handoffConfigured = false;
    std::string autologinUser;

    // Granular truthful state (never inferred from plymouthd.conf alone).
    bool themeSelected = false;
    bool hookConfigured = false;
    bool bootParamsConfigured = false;
    bool initramfsVerified = false;
    bool currentBootHasSplash = false;
    bool pendingReboot = false;
    bool transactionInProgress = false;
    bool partiallyConfigured = false;

    bool enabled = false;        // true ONLY when fully configured and verified
    bool stateFileExists = false;
    bool userDisabled = false;
    std::string activeThemeId;
    std::string activeThemeName;
    bool rebootRequired = false;
    bool supported = false;
    std::vector<std::string> incompleteComponents;
    std::string reason;
    std::filesystem::path helperPath;

    // Discovered multi-kernel details (for status/plan reporting).
    std::vector<BootEntryInfo> linuxEntries;
    std::vector<MkinitcpioPresetInfo> mkinitcpioPresets;
};

struct BootSplashSystem
{
    // Fast status probe (never spawns lsinitcpio). Checks initramfs against
    // recorded size/mtime stamps in boot-splash-state.conf.
    static BootSplashStatus Probe(const std::filesystem::path& root = "/");

    // Explicit probe that optionally invokes lsinitcpio on every targeted
    // initramfs image to verify real Plymouth + theme contents.
    static BootSplashStatus Probe(
        const std::filesystem::path& root,
        bool verifyInitramfs,
        const BootSplashOptions& opts);

    static std::filesystem::path FindHelperPath();

    // Dynamic discovery helpers (never hardcode kernel names).
    static std::vector<BootEntryInfo> DiscoverLinuxBootEntries(const std::filesystem::path& root);
    static std::vector<MkinitcpioPresetInfo> DiscoverMkinitcpioPresets(const std::filesystem::path& root);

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
    static bool FinishHandoff(const BootSplashOptions& opts, bool timedOut, std::string& outMessage);
    static bool RestoreVt(const std::string& ttyName, std::string& outMessage);
};

} // namespace Kohiko
