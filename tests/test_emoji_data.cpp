#include "EmojiData.h"
#include "EmojiPicker.h"

#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>

using namespace Kohiko;

int main()
{
    const auto dataset = EmojiCatalog::FindDatasetPath();
    assert(!dataset.empty() && "emoji.tsv must be found");

    EmojiCatalog catalog;
    auto tempTemplate = (std::filesystem::temp_directory_path() / "kohiko-test-emoji-XXXXXX").string();
    assert(mkdtemp(tempTemplate.data()));
    const auto tempDir = std::filesystem::path(tempTemplate);
    const auto tmpRecent = tempDir / "new-profile" / "emoji_recent";
    catalog.SetRecentPath(tmpRecent);

    assert(catalog.EnsureLoaded(dataset));
    assert(catalog.Size() >= 4000);

    // Every non-Recent category (1..10) must be populated.
    for (int cat = 1; cat <= 10; ++cat)
    {
        auto items = catalog.ItemsInCategory(cat);
        assert(!items.empty());
    }
    assert(EmojiCategories().size() == 11);
    assert(catalog.ItemsInCategory(static_cast<int>(EmojiCategory::Kaomoji)).size() >= 100);
    assert(catalog.ItemsInCategory(static_cast<int>(EmojiCategory::Symbols)).size() >= 200);
    assert(catalog.ItemsInCategory(static_cast<int>(EmojiCategory::Flags)).size() >= 200);

    // Verify required sequences (ZWJ, skin tone, flag, variation selector, kaomoji, symbol).
    auto hasExact = [&](const std::string& s)
    {
        for (const auto& item : catalog.All())
            if (item.text == s) return true;
        return false;
    };
    assert(hasExact("\xF0\x9F\x87\xBA\xF0\x9F\x87\xA6")); // 🇺🇦
    assert(hasExact("\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x91\xA7\xE2\x80\x8D\xF0\x9F\x91\xA6")); // 👨‍👩‍👧‍👦
    assert(hasExact("\xF0\x9F\x91\x8D\xF0\x9F\x8F\xBD")); // 👍🏽
    assert(hasExact("\xE2\x9D\xA4\xEF\xB8\x8F")); // ❤️
    assert(hasExact(":3"));
    assert(hasExact(":P"));
    assert(hasExact("xD"));
    assert(hasExact("(\xE2\x89\xA7\xE2\x96\xBD\xE2\x89\xA6)")); // (≧▽≦)
    assert(hasExact("(\xE2\x95\xA5\xEF\xB9\x8F\xE2\x95\xA5)")); // (╥﹏╥)
    assert(hasExact("\xC2\xAF\\_(\xE3\x83\x84)_/\xC2\xAF")); // ¯\_(ツ)_/¯
    assert(hasExact("\xCE\xA9")); // Ω
    assert(hasExact("\xE2\x82\xB4")); // ₴

    // Bilingual English and Ukrainian search (case-insensitive).
    assert(!catalog.Search("cat").empty());
    assert(!catalog.Search("ukraine").empty());
    assert(!catalog.Search("shrug").empty());
    assert(!catalog.Search("omega").empty());
    assert(!catalog.Search("\xD0\xBA\xD1\x96\xD1\x82").empty());         // кіт
    assert(!catalog.Search("\xD0\xA3\xD0\x9A\xD0\xA0\xD0\x90\xD0\x87\xD0\x9D\xD0\x90").empty()); // УКРАЇНА
    assert(!catalog.Search("\xD0\xB3\xD1\x80\xD0\xB8\xD0\xB2\xD0\xBD\xD1\x8F").empty()); // гривня
    assert(!catalog.Search("\xD0\xBE\xD0\xBC\xD0\xB5\xD0\xB3\xD0\xB0").empty()); // омега
    assert(catalog.Search("zzzznonexistentquery12345").empty());

    // Bounded MRU recently-used persistence and deduplication.
    for (int i = 0; i < 60; ++i)
        catalog.RecordRecent("item-" + std::to_string(i));
    assert(catalog.RecentTexts().size() == EmojiCatalog::kMaxRecent);
    assert(catalog.RecentTexts().front() == "item-59");

    catalog.RecordRecent("\xF0\x9F\x87\xBA\xF0\x9F\x87\xA6");
    catalog.RecordRecent("item-58");
    catalog.RecordRecent("\xF0\x9F\x87\xBA\xF0\x9F\x87\xA6");
    assert(catalog.RecentTexts().size() == EmojiCatalog::kMaxRecent);
    assert(catalog.RecentTexts()[0] == "\xF0\x9F\x87\xBA\xF0\x9F\x87\xA6");
    assert(catalog.RecentTexts()[1] == "item-58");
    int uaCount = 0;
    for (const auto& t : catalog.RecentTexts())
        if (t == "\xF0\x9F\x87\xBA\xF0\x9F\x87\xA6") ++uaCount;
    assert(uaCount == 1);

    // Reload into a fresh catalog instance and confirm persistence.
    EmojiCatalog reloaded;
    reloaded.SetRecentPath(tmpRecent);
    assert(reloaded.EnsureLoaded(dataset));
    assert(reloaded.RecentTexts().size() == EmojiCatalog::kMaxRecent);
    assert(reloaded.RecentTexts()[0] == "\xF0\x9F\x87\xBA\xF0\x9F\x87\xA6");
    std::filesystem::remove_all(tempDir);

    // Pointer placement & edge clamping (single and secondary monitor).
    Rect mon1{0, 26, 1280, 694};
    Rect p1 = EmojiPicker::PlaceNearPointer({200, 150}, mon1);
    assert(p1.x >= mon1.x && p1.Right() <= mon1.Right());
    assert(p1.y >= mon1.y && p1.Bottom() <= mon1.Bottom());
    // Must open near pointer, not centered.
    assert(std::abs(p1.x - 212) <= 2 && std::abs(p1.y - 168) <= 2);

    Rect small{1280, 26, 300, 210};
    Rect compact = EmojiPicker::PlaceNearPointer({1579, 235}, small);
    assert(compact.x >= small.x && compact.y >= small.y);
    assert(compact.Right() + 2 <= small.Right() && compact.Bottom() + 2 <= small.Bottom());

    // Near bottom-right corner flips inside monitor area.
    Rect p2 = EmojiPicker::PlaceNearPointer({1270, 710}, mon1);
    assert(p2.x >= mon1.x && p2.Right() <= mon1.Right());
    assert(p2.y >= mon1.y && p2.Bottom() <= mon1.Bottom());

    // Secondary monitor.
    Rect mon2{1920, 26, 1280, 774};
    Rect p3 = EmojiPicker::PlaceNearPointer({3190, 790}, mon2);
    assert(p3.x >= mon2.x && p3.Right() <= mon2.Right());
    assert(p3.y >= mon2.y && p3.Bottom() <= mon2.Bottom());

    std::cout << "PASS: EmojiData loaded " << catalog.Size()
              << " entries, EN/UK search, MRU persistence, edge & multi-monitor placement verified\n";
    return 0;
}
