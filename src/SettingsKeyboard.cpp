#include "SettingsWindow.h"

#include "KeyboardLayoutConfig.h"
#include "SettingsDialogs.h"
#include "UiDrawing.h"
#include "Utils.h"

#include <X11/XKBlib.h>
#include <algorithm>
#include <filesystem>
#include <glib.h>
#include <map>

namespace Kohiko
{
namespace
{
struct XkbCatalog
{
    std::vector<SettingsChoice> layouts, options;
    std::map<std::string, std::string> layoutNames;

    void Read(const std::filesystem::path& path)
    {
        struct Reader
        {
            XkbCatalog& catalog;
            std::vector<std::string> path;
            std::string layout, name, label, terms;
        } reader{*this, {}, {}, {}, {}, {}};
        const GMarkupParser parser{
            +[](GMarkupParseContext*, const gchar* name, const gchar**, const gchar**, gpointer data, GError**)
            {
                auto& r = *static_cast<Reader*>(data);
                r.path.emplace_back(name);
                if (r.path.back() == "configItem")
                {
                    r.name.clear();
                    r.label.clear();
                    r.terms.clear();
                }
            },
            +[](GMarkupParseContext*, const gchar* name, gpointer data, GError**)
            {
                auto& r = *static_cast<Reader*>(data);
                if (std::string_view(name) == "configItem" && r.path.size() >= 2 && !r.name.empty())
                {
                    r.name = Utils::Trim(r.name);
                    r.label = Utils::Trim(r.label);
                    const auto& parent = r.path[r.path.size() - 2];
                    if (parent == "layout")
                    {
                        r.layout = r.name;
                        auto& title = r.catalog.layoutNames[r.layout];
                        if (title.empty()) title = r.label;
                        r.catalog.layouts.push_back({r.layout, title, "Standard layout", {}, r.terms});
                    }
                    else if (parent == "variant" && !r.layout.empty())
                        r.catalog.layouts.push_back({r.layout + "," + r.name, r.catalog.layoutNames[r.layout],
                                                     r.label, {}, r.terms});
                    else if (parent == "option" && r.name.starts_with("grp:"))
                        r.catalog.options.push_back({r.name, r.label, {}, {}, {}});
                }
                if (std::string_view(name) == "layout") r.layout.clear();
                r.path.pop_back();
            },
            +[](GMarkupParseContext*, const gchar* text, gsize length, gpointer data, GError**)
            {
                auto& r = *static_cast<Reader*>(data);
                if (r.path.size() < 2) return;
                const auto& current = r.path.back();
                const auto& parent = r.path[r.path.size() - 2];
                if (parent == "configItem" && current == "name") r.name.append(text, length);
                if (parent == "configItem" && current == "description") r.label.append(text, length);
                if (current == "iso639Id" || current == "iso3166Id") r.terms += " " + std::string(text, length);
            },
            nullptr, nullptr};
        gchar* xml = nullptr;
        gsize size = 0;
        if (!g_file_get_contents(path.c_str(), &xml, &size, nullptr)) return;
        auto* context = g_markup_parse_context_new(&parser, G_MARKUP_TREAT_CDATA_AS_TEXT, &reader, nullptr);
        if (g_markup_parse_context_parse(context, xml, static_cast<gssize>(size), nullptr))
            g_markup_parse_context_end_parse(context, nullptr);
        g_markup_parse_context_free(context);
        g_free(xml);
    }
};

const XkbCatalog& Catalog(const std::string& configuredRules)
{
    std::string rules = configuredRules;
    static std::map<std::string, XkbCatalog> cache;
    if (!ValidKeyboardToken(rules)) rules = "evdev";
    auto [entry, inserted] = cache.try_emplace(rules);
    if (inserted)
    {
        const auto directory = std::filesystem::path("/usr/share/X11/xkb/rules");
        entry->second.Read(directory / (rules + ".xml"));
        if (entry->second.layouts.empty() && rules != "evdev") entry->second.Read(directory / "evdev.xml");
        entry->second.Read(directory / (rules + ".extras.xml"));
        auto& rows = entry->second.layouts;
        std::stable_sort(rows.begin(), rows.end(), [](const auto& a, const auto& b)
        {
            if (a.title != b.title) return a.title < b.title;
            const bool standardA = a.value.find(',') == std::string::npos, standardB = b.value.find(',') == std::string::npos;
            return standardA != standardB ? standardA : a.details < b.details;
        });
        std::vector<std::string> found;
        std::erase_if(rows, [&](const auto& item)
        {
            if (std::find(found.begin(), found.end(), item.value) != found.end()) return true;
            found.push_back(item.value);
            return false;
        });
    }
    return entry->second;
}

std::string LayoutKey(const KeyboardLayout& layout)
{
    return layout.variant.empty() ? layout.layout : layout.layout + "," + layout.variant;
}

std::string ShortcutLabel(std::string label)
{
    std::string expanded;
    for (auto character : label) expanded += character == '+' ? " + " : std::string(1, character);
    return expanded;
}

std::string JoinOptions(const std::vector<std::string>& options)
{
    std::string result;
    for (const auto& option : options)
    {
        if (!result.empty()) result += ',';
        result += option;
    }
    return result;
}
}

void SettingsWindow::DrawKeyboardLayouts(int x, int& y, int width)
{
    auto groups = ParseKeyboardLayouts(Setting("keyboard.layouts").currentValue, Setting("keyboard.variants").currentValue);
    const auto& catalog = Catalog(m_xkbRules);
    DrawText(x, y + 18, "Keyboard layouts", m_accentPixel);
    const bool available = groups.size() < XkbNumKbdGroups && !catalog.layouts.empty();
    InteractiveButton({x + width - 112, y, 112, 26}, "Add layout", [this] { ChangeKeyboardLayout(-1, 0); }, available);
    y += 34;
    if (groups.empty())
    {
        DrawText(x + 8, y + 19, "Use the current X11 keyboard layout", m_mutedPixel);
        y += 33;
    }
    for (int i = 0; i < static_cast<int>(groups.size()); ++i)
    {
        const auto key = LayoutKey(groups[i]);
        auto match = std::find_if(catalog.layouts.begin(), catalog.layouts.end(),
            [&](const auto& item) { return item.value == key; });
        auto label = match == catalog.layouts.end() ? key : match->title;
        const std::string variant = groups[i].variant.empty() ? "" :
            (match == catalog.layouts.end() ? groups[i].variant : match->details);
        const int actionLeft = x + width - 119;
        UiRound(m_display, m_frame, m_gc, {x, y, width, 42}, m_panelPixel, 7);
        while (!label.empty() && m_font.TextWidth(label) > actionLeft - x - 24)
            label.resize(Utils::Utf8PrevBoundary(label, label.size()));
        DrawText(x + 10, y + (variant.empty() ? 27 : 18), label, m_foregroundPixel);
        auto detail = variant;
        while (!detail.empty() && m_font.TextWidth(detail) > actionLeft - x - 24)
            detail.resize(Utils::Utf8PrevBoundary(detail, detail.size()));
        if (!detail.empty()) DrawText(x + 10, y + 35, detail, m_mutedPixel);
        InteractiveButton({actionLeft, y + 8, 32, 26}, "Up", [this, i] { ChangeKeyboardLayout(i, -1); }, i > 0);
        InteractiveButton({actionLeft + 35, y + 8, 48, 26}, "Down", [this, i] { ChangeKeyboardLayout(i, 1); },
                          i + 1 < static_cast<int>(groups.size()));
        InteractiveButton({actionLeft + 87, y + 8, 26, 26}, "×", [this, i] { ChangeKeyboardLayout(i, 2); },
                          groups.size() > 1);
        y += 46;
    }
    y += 8;
}

void SettingsWindow::ChangeKeyboardLayout(int index, int operation)
{
    auto rules = ReadKeyboardRules(m_display);
    if (!rules.rules.empty()) m_xkbRules = rules.rules;
    auto groups = ParseKeyboardLayouts(Setting("keyboard.layouts").currentValue, Setting("keyboard.variants").currentValue);
    if (index < 0 && groups.size() < XkbNumKbdGroups)
    {
        const auto& catalog = Catalog(m_xkbRules);
        auto choices = catalog.layouts;
        std::erase_if(choices, [&](const auto& item)
        {
            return std::any_of(groups.begin(), groups.end(), [&](const auto& group) { return LayoutKey(group) == item.value; });
        });
        auto choice = PickSettingsChoice(m_display, m_window, m_clip, "Add keyboard layout", std::move(choices));
        if (!choice) return;
        const auto pos = choice->find(',');
        groups.push_back({choice->substr(0, pos), pos == std::string::npos ? "" : choice->substr(pos + 1)});
    }
    else if (index >= 0 && index < static_cast<int>(groups.size()))
    {
        if (operation == 2 && groups.size() > 1) groups.erase(groups.begin() + index);
        else if (operation != 2 && index + operation >= 0 && index + operation < static_cast<int>(groups.size()))
            std::swap(groups[index], groups[index + operation]);
        else return;
    }
    else return;
    StageSetting("keyboard.layouts", SerializeKeyboardLayouts(groups));
    StageSetting("keyboard.variants", SerializeKeyboardLayouts(groups, true));
}

std::string SettingsWindow::KeyboardSwitchSummary(const Field& field) const
{
    const auto& catalog = Catalog(m_xkbRules);
    auto options = KeyboardSwitchOptions(field.currentValue);
    std::erase_if(options, [](const auto& option) { return !option.starts_with("grp:"); });
    if (options.empty()) return "Disabled";
    if (options.size() == 1)
        for (const auto& option : catalog.options)
            if (option.value == options.front()) return ShortcutLabel(option.title);
    return "Custom options";
}

void SettingsWindow::EditKeyboardSwitch(Field& field)
{
    const auto rules = ReadKeyboardRules(m_display);
    if (!rules.rules.empty()) m_xkbRules = rules.rules;
    const auto& catalog = Catalog(m_xkbRules);
    std::vector<SettingsChoice> choices{{{}, "Disabled", "Keep the configured layouts without a switching shortcut", {}, {}}};
    choices.push_back({"advanced", "Advanced options", "Edit multiple or custom XKB options", {}, {}});
    for (auto option : catalog.options)
    {
        option.title = ShortcutLabel(std::move(option.title));
        choices.push_back(std::move(option));
    }
    auto options = KeyboardSwitchOptions(field.currentValue);
    std::vector<std::string> switches;
    for (const auto& option : options)
        if (option.starts_with("grp:")) switches.push_back(option);
    auto choice = PickSettingsChoice(m_display, m_window, m_clip, "Layout switching shortcut", std::move(choices),
        switches.empty() ? "" : switches.size() == 1 ? switches.front() : "advanced");
    if (!choice) return;
    if (*choice == "advanced")
    {
        auto custom = EditSettingsText(m_display, m_window, m_clip, "Advanced XKB options", field.currentValue,
            "Separate options with commas. For example, grp:alt_shift_toggle,compose:ralt.",
            [](const std::string& value)
            {
                const auto tokens = KeyboardSwitchOptions(value);
                return std::all_of(tokens.begin(), tokens.end(), ValidKeyboardToken) ? "" : "Enter valid XKB option identifiers.";
            });
        if (custom) StageSetting(field.option->key, *custom);
        return;
    }
    std::erase_if(options, [](const auto& option) { return option.starts_with("grp:"); });
    if (!choice->empty()) options.push_back(*choice);
    StageSetting(field.option->key, JoinOptions(options));
}
}
