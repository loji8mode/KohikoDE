#pragma once

#include <cstddef>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

namespace Kohiko
{

enum class EmojiCategory : int
{
    Recent = 0,
    SmileysPeople = 1,
    AnimalsNature = 2,
    FoodDrink = 3,
    Activities = 4,
    TravelPlaces = 5,
    Objects = 6,
    HeartsSymbols = 7,
    Flags = 8,
    Kaomoji = 9,
    Symbols = 10,
    Count = 11
};

struct EmojiItem
{
    int category = 1;
    std::string text;
    std::string enName;
    std::string ukName;
    std::string enNameFold;
    std::string ukNameFold;
    std::string searchFold;
};

struct EmojiCategoryDef
{
    EmojiCategory id;
    const char* label;
    const char* tooltip;
};

const std::vector<EmojiCategoryDef>& EmojiCategories();

// Lazy offline Unicode 16.0 + CLDR (EN/UK) emoji, kaomoji, and symbol catalog
// with bounded MRU recently-used persistence under Xdg::DataDir()/emoji_recent.
class EmojiCatalog
{
public:
    static constexpr size_t kMaxRecent = 48;

    bool EnsureLoaded(const std::filesystem::path& explicitPath = {});
    bool IsLoaded() const { return m_loaded; }

    size_t Size() const { return m_items.size(); }
    const std::vector<EmojiItem>& All() const { return m_items; }
    std::vector<size_t> ItemsInCategory(int category) const;
    std::vector<size_t> Search(const std::string& query, size_t maxResults = 512) const;

    void RecordRecent(const std::string& text);
    const std::vector<std::string>& RecentTexts() const { return m_recent; }
    std::vector<EmojiItem> RecentItems() const;

    void SetRecentPath(const std::filesystem::path& path);
    const std::filesystem::path& RecentPath() const { return m_recentPath; }
    void LoadRecent();
    void SaveRecent() const;

    // Resolves default emoji.tsv path using KOHIKO_EMOJI_DATA, executable-relative
    // paths, /usr/local/share/kohiko/emoji.tsv, and /usr/share/kohiko/emoji.tsv.
    static std::filesystem::path FindDatasetPath();

    // Case-folds UTF-8 via GLib (handles Cyrillic / Ukrainian cleanly).
    static std::string CaseFold(const std::string& utf8);

    // Returns true if UTF-8 text contains any Fitzpatrick modifier (U+1F3FB..U+1F3FF).
    static bool ContainsSkinToneModifier(const std::string& utf8);

    // Maps an existing/recent sequence (including legacy skin-tone variants)
    // to its valid unmodified catalog entry, or returns empty if invalid.
    std::string NormalizeRecentText(const std::string& utf8) const;

private:
    bool m_loaded = false;
    bool m_recentLoaded = false;
    std::vector<EmojiItem> m_items;
    std::vector<std::vector<size_t>> m_byCategory;
    std::unordered_map<std::string, size_t> m_textToIndex;
    std::unordered_map<std::string, size_t> m_strippedToIndex;
    std::vector<std::string> m_recent;
    std::filesystem::path m_recentPath;
};

} // namespace Kohiko
