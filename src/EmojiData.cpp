#include "EmojiData.h"

#include "AtomicFile.h"
#include "Xdg.h"

#include <glib.h>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <unordered_map>

namespace Kohiko
{
namespace
{
std::vector<std::string> SplitTab(const std::string& line)
{
    std::vector<std::string> cols;
    size_t pos = 0;
    while (pos <= line.size())
    {
        size_t next = line.find('\t', pos);
        if (next == std::string::npos)
        {
            cols.push_back(line.substr(pos));
            break;
        }
        cols.push_back(line.substr(pos, next - pos));
        pos = next + 1;
    }
    return cols;
}

std::vector<std::string> SplitQueryTokens(const std::string& folded)
{
    std::vector<std::string> tokens;
    size_t pos = 0;
    while (pos < folded.size())
    {
        while (pos < folded.size() && (folded[pos] == ' ' || folded[pos] == '\t' || folded[pos] == '\n' || folded[pos] == '\r'))
            ++pos;
        if (pos >= folded.size()) break;
        size_t end = pos;
        while (end < folded.size() && folded[end] != ' ' && folded[end] != '\t' && folded[end] != '\n' && folded[end] != '\r')
            ++end;
        tokens.push_back(folded.substr(pos, end - pos));
        pos = end;
    }
    return tokens;
}

std::string StripCodepoints(const std::string& utf8, bool stripSkinTones, bool stripFe0f)
{
    std::string out;
    out.reserve(utf8.size());
    const char* p = utf8.data();
    const char* end = p + utf8.size();
    while (p < end)
    {
        const gunichar cp = g_utf8_get_char(p);
        const char* next = g_utf8_next_char(p);
        const bool skip = (stripSkinTones && cp >= 0x1F3FB && cp <= 0x1F3FF) ||
                          (stripFe0f && cp == 0xFE0F);
        if (!skip)
            out.append(p, static_cast<size_t>(next - p));
        p = next;
    }
    return out;
}

const std::unordered_map<std::string, std::string>& MultiToneFallbacks()
{
    // The 6 Unicode multi-person multi-skin-tone ZWJ families have no single
    // unmodified ZWJ entry; map them to their canonical unmodified equivalents.
    static const std::unordered_map<std::string, std::string> kMap = {
        {"\xF0\x9F\xAB\xB1\xE2\x80\x8D\xF0\x9F\xAB\xB2", "\xF0\x9F\xA4\x9D"},                                       // 🫱‍🫲 -> 🤝
        {"\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\xA4\x9D\xE2\x80\x8D\xF0\x9F\x91\xA9", "\xF0\x9F\x91\xAD"},           // 👩‍🤝‍👩 -> 👭
        {"\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\xA4\x9D\xE2\x80\x8D\xF0\x9F\x91\xA8", "\xF0\x9F\x91\xAB"},           // 👩‍🤝‍👨 -> 👫
        {"\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\xA4\x9D\xE2\x80\x8D\xF0\x9F\x91\xA8", "\xF0\x9F\x91\xAC"},           // 👨‍🤝‍👨 -> 👬
        {"\xF0\x9F\xA7\x91\xE2\x80\x8D\xE2\x9D\xA4\xE2\x80\x8D\xF0\x9F\x92\x8B\xE2\x80\x8D\xF0\x9F\xA7\x91", "\xF0\x9F\x92\x8F"}, // 🧑‍❤️‍💋‍🧑 -> 💏
        {"\xF0\x9F\xA7\x91\xE2\x80\x8D\xE2\x9D\xA4\xE2\x80\x8D\xF0\x9F\xA7\x91", "\xF0\x9F\x92\x91"},               // 🧑‍❤️‍🧑 -> 💑
    };
    return kMap;
}

} // namespace

const std::vector<EmojiCategoryDef>& EmojiCategories()
{
    static const std::vector<EmojiCategoryDef> kCategories = {
        {EmojiCategory::Recent,        "\xF0\x9F\x95\x92", "Recently used"},
        {EmojiCategory::SmileysPeople, "\xF0\x9F\x98\x80", "Smileys and people"},
        {EmojiCategory::AnimalsNature, "\xF0\x9F\x90\xB1", "Animals and nature"},
        {EmojiCategory::FoodDrink,     "\xF0\x9F\x8D\x95", "Food and drink"},
        {EmojiCategory::Activities,    "\xE2\x9A\xBD",     "Activities"},
        {EmojiCategory::TravelPlaces,  "\xF0\x9F\x9A\x80", "Travel and places"},
        {EmojiCategory::Objects,       "\xF0\x9F\x92\xA1", "Objects"},
        {EmojiCategory::HeartsSymbols, "\xE2\x9D\xA4\xEF\xB8\x8F", "Hearts and symbols"},
        {EmojiCategory::Flags,         "\xF0\x9F\x87\xBA\xF0\x9F\x87\xA6", "Flags"},
        {EmojiCategory::Kaomoji,       ":3",               "Kaomoji and emoticons"},
        {EmojiCategory::Symbols,       "\xCE\xA9",         "Unicode symbols"},
    };
    return kCategories;
}

std::string EmojiCatalog::CaseFold(const std::string& utf8)
{
    if (utf8.empty()) return {};
    char* folded = g_utf8_casefold(utf8.data(), static_cast<gssize>(utf8.size()));
    if (!folded) return utf8;
    std::string out(folded);
    g_free(folded);
    return out;
}

bool EmojiCatalog::ContainsSkinToneModifier(const std::string& utf8)
{
    if (utf8.empty() || !g_utf8_validate(utf8.data(), static_cast<gssize>(utf8.size()), nullptr))
        return false;
    const char* p = utf8.data();
    const char* end = p + utf8.size();
    while (p < end)
    {
        const gunichar cp = g_utf8_get_char(p);
        if (cp >= 0x1F3FB && cp <= 0x1F3FF)
            return true;
        p = g_utf8_next_char(p);
    }
    return false;
}

std::string EmojiCatalog::NormalizeRecentText(const std::string& utf8) const
{
    if (utf8.empty() || !g_utf8_validate(utf8.data(), static_cast<gssize>(utf8.size()), nullptr))
        return {};

    if (!ContainsSkinToneModifier(utf8))
    {
        if (m_textToIndex.contains(utf8))
            return utf8;
        if (!m_loaded)
            return utf8;
    }

    const std::string noTone = StripCodepoints(utf8, /*stripSkinTones=*/true, /*stripFe0f=*/false);
    if (!m_loaded)
        return noTone;

    if (auto it = m_textToIndex.find(noTone); it != m_textToIndex.end())
        return m_items[it->second].text;

    const std::string noToneNoFe0f = StripCodepoints(noTone, /*stripSkinTones=*/false, /*stripFe0f=*/true);
    if (auto it = m_strippedToIndex.find(noToneNoFe0f); it != m_strippedToIndex.end())
        return m_items[it->second].text;

    const auto& fallbacks = MultiToneFallbacks();
    if (auto fb = fallbacks.find(noToneNoFe0f); fb != fallbacks.end())
    {
        if (auto it = m_textToIndex.find(fb->second); it != m_textToIndex.end())
            return m_items[it->second].text;
        const std::string fbStripped = StripCodepoints(fb->second, /*stripSkinTones=*/false, /*stripFe0f=*/true);
        if (auto it = m_strippedToIndex.find(fbStripped); it != m_strippedToIndex.end())
            return m_items[it->second].text;
    }

    return {};
}

std::filesystem::path EmojiCatalog::FindDatasetPath()
{
    namespace fs = std::filesystem;
    if (const char* env = std::getenv("KOHIKO_EMOJI_DATA"); env && *env)
    {
        std::error_code ec;
        if (fs::is_regular_file(env, ec))
            return env;
    }

    std::error_code ec;
    fs::path exe = fs::read_symlink("/proc/self/exe", ec).parent_path();
    const std::vector<fs::path> candidates = {
        exe / "assets/emoji/emoji.tsv",
        exe.parent_path() / "assets/emoji/emoji.tsv",
        exe.parent_path() / "share/kohiko/emoji.tsv",
        fs::path("/usr/local/share/kohiko/emoji.tsv"),
        fs::path("/usr/share/kohiko/emoji.tsv"),
    };
    for (const auto& candidate : candidates)
    {
        if (!candidate.empty() && fs::is_regular_file(candidate, ec))
            return candidate;
    }
    return {};
}

bool EmojiCatalog::EnsureLoaded(const std::filesystem::path& explicitPath)
{
    if (m_loaded) return true;

    auto path = explicitPath.empty() ? FindDatasetPath() : explicitPath;
    if (path.empty()) return false;

    std::ifstream in(path);
    if (!in) return false;

    m_items.clear();
    m_textToIndex.clear();
    m_strippedToIndex.clear();
    m_byCategory.assign(static_cast<size_t>(EmojiCategory::Count), {});
    m_items.reserve(2500);
    m_textToIndex.reserve(2500);
    m_strippedToIndex.reserve(2500);

    std::string line;
    while (std::getline(in, line))
    {
        if (line.empty()) continue;
        auto cols = SplitTab(line);
        if (cols.size() < 6) continue;
        int cat = std::atoi(cols[0].c_str());
        if (cat < 1 || cat >= static_cast<int>(EmojiCategory::Count)) continue;
        if (cols[1].empty() || ContainsSkinToneModifier(cols[1])) continue;
        if (m_textToIndex.contains(cols[1])) continue;

        EmojiItem item;
        item.category = cat;
        item.text = std::move(cols[1]);
        item.enName = std::move(cols[2]);
        std::string enKw = std::move(cols[3]);
        item.ukName = std::move(cols[4]);
        std::string ukKw = std::move(cols[5]);

        item.enNameFold = CaseFold(item.enName);
        item.ukNameFold = CaseFold(item.ukName);
        std::string blob;
        blob.reserve(item.text.size() + item.enName.size() + enKw.size() + item.ukName.size() + ukKw.size() + 6);
        blob += item.text;
        blob += ' ';
        blob += item.enName;
        blob += ' ';
        blob += enKw;
        blob += ' ';
        blob += item.ukName;
        blob += ' ';
        blob += ukKw;
        item.searchFold = CaseFold(blob);

        size_t idx = m_items.size();
        m_textToIndex.emplace(item.text, idx);
        m_strippedToIndex.emplace(StripCodepoints(item.text, false, true), idx);
        m_byCategory[static_cast<size_t>(cat)].push_back(idx);
        m_items.push_back(std::move(item));
    }

    m_loaded = !m_items.empty();
    if (!m_recentLoaded)
    {
        if (m_recentPath.empty())
            m_recentPath = Xdg::DataDir() / "emoji_recent";
        LoadRecent();
        m_recentLoaded = true;
    }
    return m_loaded;
}

std::vector<size_t> EmojiCatalog::ItemsInCategory(int category) const
{
    if (category < 0 || category >= static_cast<int>(m_byCategory.size()))
        return {};
    return m_byCategory[static_cast<size_t>(category)];
}

std::vector<size_t> EmojiCatalog::Search(const std::string& query, size_t maxResults) const
{
    std::string folded = CaseFold(query);
    auto tokens = SplitQueryTokens(folded);
    if (tokens.empty()) return {};

    struct Match { size_t index; int score; };
    std::vector<Match> matches;
    matches.reserve(256);

    for (size_t i = 0; i < m_items.size(); ++i)
    {
        const auto& item = m_items[i];
        bool ok = true;
        for (const auto& tok : tokens)
        {
            if (item.searchFold.find(tok) == std::string::npos)
            {
                ok = false;
                break;
            }
        }
        if (!ok) continue;

        int score = 100;
        if (item.text == query || item.enNameFold == folded || item.ukNameFold == folded)
            score = 0;
        else if (item.enNameFold.rfind(tokens[0], 0) == 0 || item.ukNameFold.rfind(tokens[0], 0) == 0)
            score = 10;
        else if (item.enNameFold.find(folded) != std::string::npos || item.ukNameFold.find(folded) != std::string::npos)
            score = 25;
        // Prefer base (non-skin-tone-modified) entries slightly when tied.
        if (item.text.size() > 8 && item.category <= 8)
            score += 5;

        matches.push_back({i, score});
    }

    std::stable_sort(matches.begin(), matches.end(), [](const Match& a, const Match& b) {
        if (a.score != b.score) return a.score < b.score;
        return a.index < b.index;
    });

    if (matches.size() > maxResults)
        matches.resize(maxResults);

    std::vector<size_t> out;
    out.reserve(matches.size());
    for (const auto& m : matches) out.push_back(m.index);
    return out;
}

void EmojiCatalog::RecordRecent(const std::string& text)
{
    if (text.empty()) return;
    if (!m_recentLoaded)
    {
        if (m_recentPath.empty())
            m_recentPath = Xdg::DataDir() / "emoji_recent";
        LoadRecent();
        m_recentLoaded = true;
    }
    std::string normalized = NormalizeRecentText(text);
    if (normalized.empty())
        return;
    m_recent.erase(std::remove(m_recent.begin(), m_recent.end(), normalized), m_recent.end());
    m_recent.insert(m_recent.begin(), std::move(normalized));
    if (m_recent.size() > kMaxRecent)
        m_recent.resize(kMaxRecent);
    SaveRecent();
}

std::vector<EmojiItem> EmojiCatalog::RecentItems() const
{
    std::vector<EmojiItem> result;
    result.reserve(m_recent.size());
    for (const auto& text : m_recent)
    {
        if (auto it = m_textToIndex.find(text); it != m_textToIndex.end())
            result.push_back(m_items[it->second]);
    }
    return result;
}

void EmojiCatalog::SetRecentPath(const std::filesystem::path& path)
{
    m_recentPath = path;
    m_recentLoaded = false;
}

void EmojiCatalog::LoadRecent()
{
    m_recent.clear();
    if (m_recentPath.empty()) return;
    std::ifstream in(m_recentPath);
    if (!in) return;

    std::vector<std::string> rawLines;
    std::string line;
    bool modified = false;
    while (std::getline(in, line))
    {
        if (!line.empty() && line.back() == '\r')
        {
            line.pop_back();
            modified = true;
        }
        if (line.empty())
        {
            modified = true;
            continue;
        }
        rawLines.push_back(line);
        std::string normalized = NormalizeRecentText(line);
        if (normalized.empty())
        {
            modified = true;
            continue;
        }
        if (normalized != line)
            modified = true;
        if (std::find(m_recent.begin(), m_recent.end(), normalized) != m_recent.end())
        {
            modified = true;
            continue;
        }
        if (m_recent.size() < kMaxRecent)
            m_recent.push_back(std::move(normalized));
        else
            modified = true;
    }

    if (m_loaded && modified && (m_recent != rawLines))
        SaveRecent();
}

void EmojiCatalog::SaveRecent() const
{
    if (m_recentPath.empty()) return;
    std::error_code ec;
    if (m_recentPath.has_parent_path())
        std::filesystem::create_directories(m_recentPath.parent_path(), ec);
    if (ec) return;
    std::string out;
    for (const auto& item : m_recent)
    {
        out += item;
        out += '\n';
    }
    AtomicWrite(m_recentPath, out);
}

std::string StripCodepoints(const std::string& utf8, bool stripSkinTones, bool stripFe0f)
{
    std::string out;
    out.reserve(utf8.size());
    const char* p = utf8.data();
    const char* end = p + utf8.size();
    while (p < end)
    {
        const gunichar cp = g_utf8_get_char(p);
        const char* next = g_utf8_next_char(p);
        const bool skip = (stripSkinTones && cp >= 0x1F3FB && cp <= 0x1F3FF) ||
                          (stripFe0f && cp == 0xFE0F);
        if (!skip)
            out.append(p, static_cast<size_t>(next - p));
        p = next;
    }
    return out;
}

const std::unordered_map<std::string, std::string>& MultiToneFallbacks()
{
    // The 6 Unicode multi-person multi-skin-tone ZWJ families have no single
    // unmodified ZWJ entry; map them to their canonical unmodified equivalents.
    static const std::unordered_map<std::string, std::string> kMap = {
        {"\xF0\x9F\xAB\xB1\xE2\x80\x8D\xF0\x9F\xAB\xB2", "\xF0\x9F\xA4\x9D"},                                       // 🫱‍🫲 -> 🤝
        {"\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\xA4\x9D\xE2\x80\x8D\xF0\x9F\x91\xA9", "\xF0\x9F\x91\xAD"},           // 👩‍🤝‍👩 -> 👭
        {"\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\xA4\x9D\xE2\x80\x8D\xF0\x9F\x91\xA8", "\xF0\x9F\x91\xAB"},           // 👩‍🤝‍👨 -> 👫
        {"\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\xA4\x9D\xE2\x80\x8D\xF0\x9F\x91\xA8", "\xF0\x9F\x91\xAC"},           // 👨‍🤝‍👨 -> 👬
        {"\xF0\x9F\xA7\x91\xE2\x80\x8D\xE2\x9D\xA4\xE2\x80\x8D\xF0\x9F\x92\x8B\xE2\x80\x8D\xF0\x9F\xA7\x91", "\xF0\x9F\x92\x8F"}, // 🧑‍❤️‍💋‍🧑 -> 💏
        {"\xF0\x9F\xA7\x91\xE2\x80\x8D\xE2\x9D\xA4\xE2\x80\x8D\xF0\x9F\xA7\x91", "\xF0\x9F\x92\x91"},               // 🧑‍❤️‍🧑 -> 💑
    };
    return kMap;
}

} // namespace Kohiko
