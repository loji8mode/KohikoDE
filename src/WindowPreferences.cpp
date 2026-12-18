#include "WindowPreferences.h"
#include "AtomicFile.h"
#include "ManagedWindow.h"
#include "Xdg.h"

#include <algorithm>
#include <charconv>
#include <cctype>
#include <cmath>
#include <fstream>
#include <sstream>

namespace Kohiko
{
namespace
{
constexpr size_t MaxKeys = 512;
constexpr size_t MaxSamples = 12;
constexpr auto Header = "# kohiko-window-preferences v1";

std::string Encode(const std::string& s)
{
    std::string result;
    const char hex[] = "0123456789ABCDEF";
    for (unsigned char c : s)
    {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.')
            result += c;
        else
        {
            result += '%';
            result += hex[c >> 4];
            result += hex[c & 15];
        }
        if (result.size() > 256)
            break;
    }
    return result;
}

bool ValidKey(const std::string& key)
{
    return key.size() <= 256 && key.find('/') != 0 && std::count(key.begin(), key.end(), '/') == 3 &&
        key.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_./%") ==
            std::string::npos;
}

int Number(std::string_view value)
{
    int result = 0;
    auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), result);
    return error == std::errc{} && end == value.data() + value.size() && result > 0 && result <= 65535
        ? result : 0;
}

bool Valid(const std::string& field, const std::string& value)
{
    if (field == "size" || field == "dimensions")
        return WindowPreferences::ParseSize(value).width > 0;
    if (field == "workspace") return Number(value) != 0;
    if (field == "mode") return value == "floating" || value == "tiled";
    if (field == "x" || field == "tile-x")
        return value == "left" || value == "center" || value == "right";
    if (field == "y" || field == "tile-y")
        return value == "top" || value == "center" || value == "bottom";
    return field == "monitor" && !value.empty() && value.size() <= 80 &&
        value.find_first_of(" \r\n\t") == std::string::npos;
}

bool LegacyField(const std::string& field)
{
    return field == "workspace" || field == "tile-x" || field == "tile-y";
}
}

std::string WindowPreferences::Key(const ManagedWindow& w)
{
    const auto& app = w.ClassName().empty() ? w.InstanceName() : w.ClassName();
    if (app.empty())
        return {};
    auto type = w.WindowType().empty() ? "normal" : w.WindowType();
    if (w.Parent()) type += "-transient";
    auto key = Encode(app) + "/" + Encode(w.InstanceName()) + "/" + Encode(w.Role()) + "/" + Encode(type);
    return ValidKey(key) ? key : std::string{};
}

std::string WindowPreferences::Dimensions(const Rect& rect)
{
    return std::to_string(rect.width) + "x" + std::to_string(rect.height);
}

Rect WindowPreferences::ParseSize(const std::string& size)
{
    auto x = size.find('x');
    if (x == std::string::npos)
        return {};
    int w = Number(size.substr(0, x)), h = Number(size.substr(x + 1));
    return w && h ? Rect{0, 0, w, h} : Rect{};
}

WindowPreferences::Choices WindowPreferences::Position(Rect rect, Rect area, int border, bool tiled)
{
    Choices values;
    auto axis = [&](std::string field, int start, int span, int available,
                    const char* low, const char* high) {
        int travel = available - span - 2 * border;
        if (travel <= 0)
            return; // no choice along a fully occupied axis
        values[(tiled ? "tile-" : "") + field] =
            3 * start < travel ? low : 3 * start > 2 * travel ? high : "center";
    };
    axis("x", rect.x - area.x, rect.width, area.width, "left", "right");
    axis("y", rect.y - area.y, rect.height, area.height, "top", "bottom");
    return values;
}

WindowPreferences::Estimate WindowPreferences::Evaluate(const History& history)
{
    std::map<std::string, double> scores;
    double total = 0, weight = 1;
    for (auto it = history.rbegin(); it != history.rend(); ++it)
    {
        scores[it->value] += weight;
        total += weight;
        weight *= 0.8;
    }
    if (scores.empty())
        return {};
    auto best = std::max_element(scores.begin(), scores.end(),
        [](const auto& a, const auto& b) { return a.second < b.second; });
    const auto& winner = best->first;
    const double share = best->second / total;
    const auto count = std::count_if(history.begin(), history.end(),
        [&](const Sample& sample) { return sample.value == winner; });
    // Consistency and independent observations both matter.
    const double confidence = share * std::min(1.0, count / 3.0);
    return {count >= 3 && share >= 0.70 ? winner : "", int(std::lround(confidence * 100))};
}

std::string WindowPreferences::Predict(const std::string& key, const std::string& field) const
{
    auto entry = m_entries.find(key);
    if (entry == m_entries.end()) return {};
    auto found = entry->second.find(field);
    if (found == entry->second.end() || found->second.empty()) return {};
    return field == "size" ? found->second.back().value : Evaluate(found->second).value;
}

bool WindowPreferences::UseLegacy(const std::string& key, const std::string& field) const
{
    auto entry = m_entries.find(key);
    return entry == m_entries.end() || !entry->second.contains(field);
}

bool WindowPreferences::Record(const std::string& key, WindowID id, const Choices& choices)
{
    if (!m_writable || !ValidKey(key) || choices.empty() ||
        (m_entries.size() >= MaxKeys && !m_entries.contains(key)))
        return false;
    for (const auto& [field, value] : choices)
        if (!Valid(field, value))
            return false;
    for (const auto& [field, value] : choices)
    {
        auto& history = m_entries[key][field];
        if (field == "size")
            history.clear();
        else if (id)
            std::erase_if(history, [id](const Sample& s) { return s.id == id; });
        if (history.size() == MaxSamples)
            history.erase(history.begin());
        history.push_back({id, value});
    }
    return Save();
}

void WindowPreferences::Forget(WindowID id)
{
    for (auto& [key, fields] : m_entries)
        for (auto& [field, history] : fields)
            for (auto& sample : history)
                if (sample.id == id)
                    sample.id = None;
}

WindowPreferences::WindowPreferences()
{
    if (!Load())
    {
        m_writable = false;
        m_entries.clear();
        std::fprintf(stderr, "Kohiko: invalid or unreadable window_preferences, preserving file.\n");
    }
}

bool WindowPreferences::Load()
{
    auto path = Xdg::DataDir() / "window_preferences";
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) return !ec;
    if (std::filesystem::file_size(path, ec) > 4 * 1024 * 1024 || ec) return false;
    std::ifstream file(path);
    std::string line;
    if (!std::getline(file, line) || line != Header) return false;
    while (std::getline(file, line))
    {
        std::istringstream row(line);
        std::string key, field, value;
        if (!(row >> key >> field) || !ValidKey(key) || m_entries[key].contains(field) ||
            m_entries.size() > MaxKeys)
            return false;
        auto& history = m_entries[key][field];
        while (row >> value)
        {
            if (!Valid(field, value) || history.size() >= (field == "size" ? 1 : MaxSamples))
                return false;
            history.push_back({None, value});
        }
        if (history.empty() && !LegacyField(field)) return false;
    }
    return !file.bad();
}

bool WindowPreferences::Save() const
{
    std::ostringstream data;
    data << Header << '\n';
    for (const auto& [key, fields] : m_entries)
        for (const auto& [field, history] : fields)
        {
            data << key << ' ' << field;
            for (const auto& sample : history)
                data << ' ' << sample.value;
            data << '\n';
        }
    if (m_writable && AtomicWrite(Xdg::DataDir() / "window_preferences", data.str()))
        return true;
    std::fprintf(stderr, "Kohiko: could not save window_preferences.\n");
    return false;
}

std::string WindowPreferences::Command(const std::string& request)
{
    std::istringstream input(request);
    std::string verb, action, key, field, value, surplus;
    input >> verb >> action >> key >> field >> value >> surplus;
    if (action.empty() || action == "list")
    {
        std::ostringstream out;
        for (const auto& [id, fields] : m_entries)
        {
            if (!key.empty() && key != id) continue;
            for (const auto& [name, history] : fields)
            {
                auto result = Evaluate(history);
                if (name == "size") result = {history.back().value, 100};
                out << id << ' ' << name << ' ' << (result.value.empty() ? "-" : result.value)
                    << ' ' << result.percent << "% " << history.size() << '\n';
            }
        }
        return out.str();
    }
    if (!m_writable) return "error: preference store is read-only";
    if (key.empty() || !surplus.empty()) return "error: invalid preference command";
    if (action == "reset-size" && field.empty())
    {
        for (auto& [id, fields] : m_entries)
            if (id == key || id.starts_with(key + "/"))
            {
                fields.erase("size");
                fields.erase("dimensions");
            }
        std::erase_if(m_entries, [](const auto& pair) { return pair.second.empty(); });
    }
    else if (!ValidKey(key) || (m_entries.size() >= MaxKeys && !m_entries.contains(key)))
        return "error: invalid key or preference limit reached";
    else if (action == "set" && Valid(field, value))
        m_entries[key][field] = History(field == "size" ? 1 : 3, {None, value});
    else if (action == "delete" && !field.empty() && value.empty() && m_entries.contains(key))
    {
        if (LegacyField(field)) m_entries[key][field].clear();
        else if (!m_entries[key].erase(field)) return "error: unknown field";
        if (m_entries[key].empty()) m_entries.erase(key);
    }
    else if (action == "reset" && field.empty())
    {
        // Empty histories mask legacy class votes without deleting data
        // shared by a different role of the same application.
        m_entries[key] = {{"workspace", {}}, {"tile-x", {}}, {"tile-y", {}}};
    }
    else
        return "error: expected list, set KEY FIELD VALUE, delete KEY FIELD, reset KEY or reset-size APP";
    return Save() ? "ok" : "error: save failed";
}
}
