#include "OperationWorker.h"
#include "SettingsWindow.h"

#include "BootSplashPreview.h"
#include "BootSplashSystem.h"
#include "BootSplashTheme.h"
#include "SettingsDialogs.h"
#include "UiDrawing.h"
#include "Utils.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace Kohiko
{
namespace
{
int RunStatusCommand(const std::vector<std::string>& args, std::string& outMsg)
{
    int pfd[2];
    if (::pipe(pfd) != 0) { outMsg = "failed to create pipe"; return -1; }
    pid_t pid = ::fork();
    if (pid < 0) { ::close(pfd[0]); ::close(pfd[1]); outMsg = "fork failed"; return -1; }
    if (pid == 0)
    {
        ::close(pfd[0]);
        ::dup2(pfd[1], STDOUT_FILENO);
        ::dup2(pfd[1], STDERR_FILENO);
        ::close(pfd[1]);
        std::vector<char*> argv;
        for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(nullptr);
        ::execvp(argv[0], argv.data());
        ::_exit(127);
    }
    ::close(pfd[1]);
    outMsg.clear();
    char buf[1024];
    while (true)
    {
        ssize_t n = ::read(pfd[0], buf, sizeof(buf));
        if (n <= 0) break;
        if (outMsg.size() < 4096) outMsg.append(buf, static_cast<std::size_t>(n));
    }
    ::close(pfd[0]);
    int status = 0;
    ::waitpid(pid, &status, 0);
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128;
}

void SpawnDetached(const std::vector<std::string>& args)
{
    pid_t pid = ::fork();
    if (pid == 0)
    {
        if (::fork() == 0)
        {
            std::vector<char*> argv;
            for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
            argv.push_back(nullptr);
            ::execvp(argv[0], argv.data());
            ::_exit(127);
        }
        ::_exit(0);
    }
    if (pid > 0)
    {
        int status = 0;
        ::waitpid(pid, &status, 0);
    }
}

const BootSplashTheme* FindThemeById(const std::vector<BootSplashTheme>& list, const std::string& id)
{
    for (const auto& t : list)
        if (t.id == id) return &t;
    return list.empty() ? nullptr : &list.front();
}

} // namespace

void SettingsWindow::RefreshBootSplashState()
{
    m_bootSplashStatus = BootSplashSystem::Probe("/");
    m_bootSplashThemes = BootSplashThemeEngine::ListInstalledThemes();
    m_bootSplashStateLoaded = true;
}

void SettingsWindow::EnsureBootSplashPreviewLoaded(const BootSplashTheme* theme)
{
    if (!theme)
    {
        m_bootSplashPreview.reset();
        m_bootSplashPreviewId.clear();
        return;
    }
    if (m_bootSplashPreview && m_bootSplashPreviewId == theme->id)
        return;
    m_bootSplashPreview = LoadBootSplashPreviewAssets(*theme);
    m_bootSplashPreviewId = theme->id;
}

void SettingsWindow::DrawBootSplash(int x, int& y, int width)
{
    if (!m_bootSplashStateLoaded)
        RefreshBootSplashState();

    y += 14;
    DrawText(x, y + 18, "Boot Splash", m_accentPixel);
    y += 28;

    Field& enabledField = Setting("bootsplash.enabled");
    Field& themeField = Setting("bootsplash.theme");
    const bool desiredEnabled = enabledField.currentValue == "true";
    std::string selectedId = themeField.currentValue.empty() ? "kohiko" : themeField.currentValue;
    const BootSplashTheme* selectedTheme = FindThemeById(m_bootSplashThemes, selectedId);
    if (selectedTheme) selectedId = selectedTheme->id;
    EnsureBootSplashPreviewLoaded(selectedTheme);

    const bool needsRepair = m_bootSplashStatus.supported && m_bootSplashStatus.partiallyConfigured;
    const bool pendingChange = m_bootSplashStatus.supported && (
        needsRepair ||
        (desiredEnabled != m_bootSplashStatus.enabled) ||
        (desiredEnabled && selectedId != m_bootSplashStatus.activeThemeId));

    // Status summary card: clearly distinguish dependencies, active system state,
    // incomplete/partial state, pending changes, reboot requirement, and last error.
    const Rect statusCard{x, y, width, 66};
    UiRound(m_display, m_frame, m_gc, statusCard, m_panelPixel, 7);
    const std::string plymouthState = m_bootSplashStatus.plymouthAvailable
        ? (m_bootSplashStatus.plymouthScriptPlugin ? "Installed" : "Missing script plugin")
        : "Not installed";
    std::string line1 = "Plymouth: " + plymouthState +
        "  ·  Boot: " + m_bootSplashStatus.bootloader +
        " / " + m_bootSplashStatus.initramfs;
    std::string line2;
    unsigned long line2Color = m_mutedPixel;
    if (!m_bootSplashStatus.supported)
    {
        line2 = m_bootSplashStatus.reason.empty()
            ? "Unsupported boot configuration — visible boot logs preserved."
            : m_bootSplashStatus.reason;
        line2Color = m_accentPixel;
    }
    else if (m_bootSplashApplying)
    {
        line2 = "Updating initramfs and boot entries — do not reboot until complete...";
        line2Color = m_accentPixel;
    }
    else if (!m_bootSplashLastError.empty())
    {
        line2 = "Last update failed: " + m_bootSplashLastError;
        line2Color = m_errorPixel;
    }
    else if (m_bootSplashStatus.partiallyConfigured)
    {
        line2 = "Incomplete setup (" +
            (m_bootSplashStatus.reason.empty() ? std::string("repair required") : m_bootSplashStatus.reason) +
            ")";
        line2Color = m_errorPixel;
    }
    else
    {
        const std::string themeLabel = m_bootSplashStatus.activeThemeName.empty()
            ? m_bootSplashStatus.activeThemeId
            : m_bootSplashStatus.activeThemeName;
        if (m_bootSplashStatus.enabled)
        {
            if (m_bootSplashRebootRequired || m_bootSplashStatus.pendingReboot)
            {
                line2 = "Configured: " + themeLabel + "  ·  Reboot required";
                line2Color = m_accentPixel;
            }
            else
            {
                line2 = "Active: " + themeLabel;
            }
        }
        else
        {
            line2 = "Inactive (visible boot logs)";
            if (m_bootSplashRebootRequired || m_bootSplashStatus.pendingReboot)
            {
                line2 += "  ·  Reboot required";
                line2Color = m_accentPixel;
            }
            else if (pendingChange)
            {
                line2 += "  ·  Pending changes";
                line2Color = m_accentPixel;
            }
        }
    }
    while (!line2.empty() && m_font.TextWidth(line2) > width - 24)
        line2.resize(Utils::Utf8PrevBoundary(line2, line2.size()));
    DrawText(x + 12, y + 25, line1, m_foregroundPixel);
    DrawText(x + 12, y + 48, line2, line2Color);
    y += 76;

    // Enable toggle row (disabled when Plymouth/boot config is unavailable so the
    // UI never misleads the user into thinking boot splash is active).
    const Rect toggleRow{x, y, width, 38};
    UiRound(m_display, m_frame, m_gc, toggleRow, m_panelPixel, 7);
    const bool toggleEditable = m_bootSplashStatus.supported && !m_bootSplashApplying;
    const bool displayedToggle = m_bootSplashStatus.supported ? desiredEnabled : false;
    DrawText(x + 12, y + 24, "Enable branded boot splash", toggleEditable ? m_foregroundPixel : m_mutedPixel);
    const Rect sw{toggleRow.Right() - 56, y + 8, 44, 22};
    DrawSwitch(sw, displayedToggle);
    if (toggleEditable)
    {
        m_interactiveActions.push_back({toggleRow, [this, desiredEnabled]
        {
            StageSetting("bootsplash.enabled", desiredEnabled ? "false" : "true");
            m_bootSplashLastError.clear();
            Redraw();
        }});
    }
    y += 46;

    // Preview + controls row
    const int thumbW = std::max(160, std::min(240, width / 2));
    const int thumbH = thumbW * 9 / 16;
    const Rect thumb{x, y, thumbW, thumbH};
    UiRound(m_display, m_frame, m_gc, thumb, m_panelPixel, 7);
    if (thumb.y >= m_contentRect.y && thumb.Bottom() <= m_contentRect.Bottom())
    {
        if (auto* cr = UiPaintFrame::Context(m_frame); cr && m_bootSplashPreview)
            RenderBootSplashFrame(cr, thumb.Shrunk(3), *m_bootSplashPreview, 0.0, true);
    }

    const int rightX = thumb.Right() + 12;
    const int rightW = std::max(120, width - thumbW - 12);
    const std::string themeLabel = selectedTheme ? selectedTheme->name : "KohikoDE Default";
    InteractiveButton({rightX, y, rightW, 30}, "Theme: " + themeLabel, [this, selectedId]
    {
        std::vector<SettingsChoice> choices;
        for (const auto& t : m_bootSplashThemes)
        {
            choices.push_back({
                t.id,
                t.name,
                t.builtIn ? "Built-in default" : ("Custom · " + t.author),
                "preferences-desktop-theme",
                t.description
            });
        }
        if (auto picked = PickSettingsChoice(m_display, m_window, m_clip, "Select boot splash theme",
                                             std::move(choices), selectedId))
        {
            StageSetting("bootsplash.theme", *picked);
            m_bootSplashPreviewId.clear();
            Redraw();
        }
    });

    const int half = (rightW - 6) / 2;
    InteractiveButton({rightX, y + 36, half, 28}, "Live preview", [this, selectedTheme]
    {
        if (selectedTheme)
            ShowBootSplashPreview(m_display, m_window, *selectedTheme);
    }, selectedTheme != nullptr);

    InteractiveButton({rightX + half + 6, y + 36, half, 28}, "Restore default", [this]
    {
        StageSetting("bootsplash.theme", BootSplashTheme::kBuiltInId);
        m_bootSplashPreviewId.clear();
        ShowStatus("Default KohikoDE boot splash theme selected.");
        Redraw();
    }, selectedId != BootSplashTheme::kBuiltInId);

    InteractiveButton({rightX, y + 70, half, 28}, "Import theme", [this]
    {
        auto path = EditSettingsText(
            m_display, m_window, m_clip,
            "Import custom boot splash theme",
            "",
            "Enter the path to a theme folder or .tar.gz / .tar / .zip archive. Scripts and symlinks are rejected.");
        if (!path || Utils::Trim(*path).empty()) return;
        std::string newId, err;
        if (BootSplashThemeEngine::ImportTheme(Utils::Trim(*path), BootSplashThemeEngine::UserThemesDir(), newId, err))
        {
            RefreshBootSplashState();
            StageSetting("bootsplash.theme", newId);
            m_bootSplashPreviewId.clear();
            ShowStatus("Imported boot splash theme '" + newId + "'.");
        }
        else
        {
            ShowStatus("Import rejected: " + err);
        }
        Redraw();
    });

    const bool canRemove = selectedTheme && !selectedTheme->builtIn;
    InteractiveButton({rightX + half + 6, y + 70, half, 28}, "Remove theme", [this, selectedId]
    {
        std::string err;
        if (BootSplashThemeEngine::RemoveUserTheme(selectedId, BootSplashThemeEngine::UserThemesDir(), err))
        {
            RefreshBootSplashState();
            StageSetting("bootsplash.theme", BootSplashTheme::kBuiltInId);
            m_bootSplashPreviewId.clear();
            ShowStatus("Removed custom theme '" + selectedId + "'.");
        }
        else
        {
            ShowStatus("Cannot remove theme: " + err);
        }
        Redraw();
    }, canRemove);

    InteractiveButton({rightX, y + 104, rightW, 28}, "Open theme creation guide", [this]
    {
        auto guide = BootSplashThemeEngine::FindGuidePath();
        if (guide.empty())
        {
            ShowStatus("Boot splash guide (docs/BOOT_SPLASH.md) not found.");
            return;
        }
        SpawnDetached({"xdg-open", guide.string()});
        ShowStatus("Opened " + guide.filename().string());
    });

    y += std::max(thumbH, 136) + 10;

    // Explicit privileged apply button (never runs Settings as root).
    const bool canApply = m_bootSplashStatus.supported &&
                          !m_bootSplashStatus.helperPath.empty() &&
                          !m_bootSplashApplying &&
                          pendingChange;
    const bool effectiveEnable = desiredEnabled || (needsRepair && !m_bootSplashStatus.userDisabled);
    const std::string applyLabel = m_bootSplashApplying
        ? "Applying changes..."
        : (needsRepair && effectiveEnable ? "Repair boot splash" : "Apply changes");
    InteractiveIconButton({x, y, width, 32}, "shield-check", applyLabel, [this, effectiveEnable, selectedTheme]
    {
        if (!selectedTheme || m_bootSplashStatus.helperPath.empty() || m_settingsWorker->Fd() < 0) return;
        std::vector<std::string> cmd = {"pkexec", m_bootSplashStatus.helperPath.string()};
        if (effectiveEnable)
        {
            cmd.push_back("apply");
            cmd.push_back("--theme-dir");
            cmd.push_back(selectedTheme->rootDir.string());
            cmd.push_back("--theme-id");
            cmd.push_back(selectedTheme->id);
        }
        else
        {
            cmd.push_back("disable");
        }
        m_bootSplashApplying = true;
        m_bootSplashLastError.clear();
        ShowStatus("Waiting for authorization to update boot splash...");
        Redraw();
        auto outMsg = std::make_shared<std::string>();
        m_settingsWorker->Submit("bootsplash-apply",
            [cmd, outMsg]
            {
                int rc = RunStatusCommand(cmd, *outMsg);
                return OperationResult{rc == 0, Utils::Trim(*outMsg)};
            },
            [this](const OperationResult& res)
            {
                m_bootSplashApplying = false;
                RefreshBootSplashState();
                if (res.ok && (m_bootSplashStatus.enabled || m_bootSplashStatus.userDisabled))
                {
                    m_bootSplashRebootRequired = m_bootSplashStatus.pendingReboot;
                    m_bootSplashLastError.clear();
                    ShowStatus(res.message.empty() ? "Boot splash updated. Reboot to see changes." : res.message);
                }
                else
                {
                    m_bootSplashLastError = res.message.empty()
                        ? "Update cancelled, incomplete, or failed."
                        : res.message;
                    ShowStatus(m_bootSplashLastError);
                }
                Redraw();
            });
    }, canApply);
    y += 38;
    std::string hint;
    if (!m_bootSplashStatus.supported)
        hint = "Theme previews and imports work without Plymouth. Install Plymouth on a supported boot setup to apply.";
    else if (m_bootSplashApplying)
        hint = "Rebuilding and verifying initramfs images for all detected kernels. Keep this window open.";
    else if (needsRepair && effectiveEnable)
        hint = "Requires administrator authorization to rebuild and verify all boot entries and initramfs images.";
    else if (!pendingChange)
        hint = "No pending boot splash changes.";
    else if (effectiveEnable)
        hint = "Requires administrator authorization to update initramfs and bootloader settings.";
    else
        hint = "Requires administrator authorization. Disabling restores visible boot logs without removing Plymouth.";
    while (!hint.empty() && m_font.TextWidth(hint) > width - 8)
        hint.resize(Utils::Utf8PrevBoundary(hint, hint.size()));
    DrawText(x + 4, y + 12, hint, m_mutedPixel);
    y += 24;
}

} // namespace Kohiko
