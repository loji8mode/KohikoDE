#include "SettingsWindow.h"

#include "SettingsDialogs.h"
#include "ShortcutEditor.h"
#include "UiDrawing.h"
#include "Utils.h"

#include <algorithm>

namespace Kohiko
{
SettingsWindow::Field& SettingsWindow::Setting(const std::string& key)
{
    return *std::find_if(m_fields.begin(), m_fields.end(), [&](const Field& field) { return field.option->key == key; });
}

void SettingsWindow::StageSetting(const std::string& key, std::string value)
{
    auto& field = Setting(key);
    field.currentValue = std::move(value);
    ValidateField(field);
}

void SettingsWindow::InteractiveButton(Rect rect, const std::string& label, std::function<void()> action, bool enabled)
{
    DrawButton(rect, label, enabled, false);
    if (enabled) m_interactiveActions.push_back({rect, std::move(action)});
}

void SettingsWindow::InteractiveIconButton(Rect rect, const std::string& iconName, const std::string& label,
                                           std::function<void()> action, bool enabled)
{
    unsigned long background = !enabled ? m_panelPixel : m_fieldPixel;
    UiRound(m_display, m_frame, m_gc, rect, background, 7);
    unsigned long textPixel = !enabled ? m_mutedPixel : m_foregroundPixel;
    constexpr int iconSize = 15;
    constexpr int gap = 7;
    auto text = label;
    const int avail = std::max(0, rect.width - 16 - iconSize - gap);
    if (m_font.TextWidth(text) > avail)
    {
        while (!text.empty() && m_font.TextWidth(text + "…") > avail)
            text.resize(Utils::Utf8PrevBoundary(text, text.size()));
        if (!text.empty()) text += "…";
    }
    const int totalW = iconSize + gap + m_font.TextWidth(text);
    const int startX = rect.x + (rect.width - totalW) / 2;
    const Rect iconBox{startX, rect.y + (rect.height - iconSize) / 2, iconSize, iconSize};
    UiSymbol(m_display, m_frame, m_gc, iconBox, iconName, textPixel);
    DrawText(startX + iconSize + gap, rect.y + rect.height / 2 + m_font.Ascent() / 2, text, textPixel);
    if (enabled) m_interactiveActions.push_back({rect, std::move(action)});
}

int SettingsWindow::SettingsWorkspaceCount()
{
    try { return std::clamp(std::stoi(Setting("workspace.count").currentValue), 1, 64); }
    catch (...) { return 4; }
}

bool SettingsWindow::IsInteractiveField(const Field& field) const
{
    const auto& key = field.option->key;
    return key == "bar.clock_format" || key == "bar.date_format" || key == "keyboard.layout_toggle" ||
           key == "mouse.swap" || key == "mouse.resize";
}

std::string SettingsWindow::InteractiveSummary(const Field& field) const
{
    if (field.option->key == "keyboard.layout_toggle") return KeyboardSwitchSummary(field);
    if (field.option->key.starts_with("mouse.")) return BindingLabel(field.currentValue, true);
    const auto presets = ClockFormats(field.option->key == "bar.date_format");
    auto example = FormatSettingsTime(field.currentValue);
    if (std::find(presets.begin(), presets.end(), field.currentValue) == presets.end())
        return example.empty() ? "Custom format" : "Custom · " + example;
    return example;
}

void SettingsWindow::EditInteractiveField(Field& field)
{
    if (field.option->key == "keyboard.layout_toggle")
    {
        EditKeyboardSwitch(field);
        ClearFocus();
        return;
    }
    if (field.option->key.starts_with("mouse."))
    {
        EditMouseBinding(field);
        ClearFocus();
        return;
    }
    const bool date = field.option->key == "bar.date_format";
    const std::string title = date ? "Date format" : "Clock format";
    std::vector<SettingsChoice> choices;
    const auto presets = ClockFormats(date);
    for (auto preset : presets)
        choices.push_back({std::string(preset), {}, {}, {}, {}});
    choices.push_back({{}, "Custom format", {}, {}, {}});
    const bool custom = std::find(presets.begin(), presets.end(), field.currentValue) == presets.end();
    auto choice = PickSettingsChoice(m_display, m_window, m_clip, title, std::move(choices),
                                     custom ? "" : field.currentValue, {}, true);
    if (choice && choice->empty())
    {
        const std::string help = date ? "%A weekday   %d day   %B month name   %Y year\n%m month   %a short weekday   %b short month   %% percent"
            : "%H 24-hour   %I 12-hour   %M minutes   %S seconds\n%p AM/PM   %Z time zone   %% percent";
        choice = EditSettingsText(m_display, m_window, m_clip, "Custom " + std::string(date ? "date" : "clock") + " format",
            field.currentValue, help, ValidateClockFormat,
            [](const std::string& format) { return FormatSettingsTime(format); });
    }
    if (!choice) return;
    field.currentValue = *choice;
    ValidateField(field);
    ClearFocus();
}
}
