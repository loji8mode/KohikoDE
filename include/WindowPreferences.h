#pragma once
#include "Types.h"
#include <map>
#include <string>
#include <vector>

namespace Kohiko
{
class ManagedWindow;

// A direct size choice is shared by both policies. Everything else is
// independent evidence used only by Adaptive. XIDs never go to disk.
class WindowPreferences
{
public:
    using Choices = std::map<std::string, std::string>;
    WindowPreferences();
    static std::string Key(const ManagedWindow& window);
    static std::string Dimensions(const Rect& rect);
    static Rect ParseSize(const std::string& size);
    static Choices Position(Rect rect, Rect area, int border, bool tiled);
    bool Record(const std::string& key, WindowID id, const Choices& choices);
    void Forget(WindowID id);
    std::string Predict(const std::string& key, const std::string& field) const;
    bool UseLegacy(const std::string& key, const std::string& field) const;
    std::string Command(const std::string& request);

private:
    struct Sample { WindowID id; std::string value; };
    using History = std::vector<Sample>;
    using Fields = std::map<std::string, History>;
    struct Estimate { std::string value; int percent = 0; };
    static Estimate Evaluate(const History& history);
    bool Save() const;
    bool Load();
    std::map<std::string, Fields> m_entries;
    bool m_writable = true;
};
}
