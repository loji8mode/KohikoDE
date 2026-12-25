#include "EmojiData.h"
#include "EmojiPicker.h"
#include "XConnection.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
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
    assert(catalog.Size() == 2293);

    // Zero Fitzpatrick skin-tone modifiers (U+1F3FB..U+1F3FF) anywhere in the catalog.
    for (const auto& item : catalog.All())
        assert(!EmojiCatalog::ContainsSkinToneModifier(item.text));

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

    // Verify required sequences (unmodified ZWJ, flag, variation selector, kaomoji, symbol).
    auto hasExact = [&](const std::string& s)
    {
        for (const auto& item : catalog.All())
            if (item.text == s) return true;
        return false;
    };
    assert(hasExact("\xF0\x9F\x87\xBA\xF0\x9F\x87\xA6")); // 🇺🇦
    assert(hasExact("\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x91\xA7\xE2\x80\x8D\xF0\x9F\x91\xA6")); // 👨‍👩‍👧‍👦
    assert(hasExact("\xF0\x9F\xA7\x91\xE2\x80\x8D\xF0\x9F\x92\xBB")); // 🧑‍💻
    assert(hasExact("\xF0\x9F\x8F\xB3\xEF\xB8\x8F\xE2\x80\x8D\xF0\x9F\x8C\x88")); // 🏳️‍🌈
    assert(hasExact("\xF0\x9F\x91\x8D")); // 👍
    assert(!hasExact("\xF0\x9F\x91\x8D\xF0\x9F\x8F\xBD")); // 👍🏽 removed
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

    // Bounded MRU recently-used persistence and deduplication using valid catalog items.
    const auto& allItems = catalog.All();
    for (size_t i = 0; i < 60; ++i)
        catalog.RecordRecent(allItems[i].text);
    assert(catalog.RecentTexts().size() == EmojiCatalog::kMaxRecent);
    assert(catalog.RecentTexts().front() == allItems[59].text);

    // Recording a legacy skin-tone variant normalizes & deduplicates to unmodified base.
    catalog.RecordRecent("\xF0\x9F\x87\xBA\xF0\x9F\x87\xA6"); // 🇺🇦
    catalog.RecordRecent("\xF0\x9F\x91\x8D\xF0\x9F\x8F\xBD"); // 👍🏽 -> 👍
    catalog.RecordRecent("\xF0\x9F\x87\xBA\xF0\x9F\x87\xA6"); // 🇺🇦
    catalog.RecordRecent("\xF0\x9F\x91\x8D\xF0\x9F\x8F\xBB"); // 👍🏻 -> 👍 (already present, moves to front)
    catalog.RecordRecent("INVALID_NOT_IN_CATALOG");
    assert(catalog.RecentTexts().size() == EmojiCatalog::kMaxRecent);
    assert(catalog.RecentTexts()[0] == "\xF0\x9F\x91\x8D"); // 👍
    assert(catalog.RecentTexts()[1] == "\xF0\x9F\x87\xBA\xF0\x9F\x87\xA6"); // 🇺🇦
    int thumbCount = 0;
    for (const auto& t : catalog.RecentTexts())
        if (t == "\xF0\x9F\x91\x8D") ++thumbCount;
    assert(thumbCount == 1);

    // Reload into a fresh catalog instance and confirm persistence.
    EmojiCatalog reloaded;
    reloaded.SetRecentPath(tmpRecent);
    assert(reloaded.EnsureLoaded(dataset));
    assert(reloaded.RecentTexts().size() == EmojiCatalog::kMaxRecent);
    assert(reloaded.RecentTexts()[0] == "\xF0\x9F\x91\x8D");
    assert(reloaded.RecentTexts()[1] == "\xF0\x9F\x87\xBA\xF0\x9F\x87\xA6");

    // Migrate legacy emoji_recent with skin tones, multi-tone ZWJ forms, dupes & invalid bytes.
    const auto migrateFile = tempDir / "migrate_recent";
    {
        std::ofstream out(migrateFile, std::ios::binary);
        out << "\xF0\x9F\x91\x8D\xF0\x9F\x8F\xBD\n"; // 👍🏽 -> 👍
        out << "\xF0\x9F\x91\x8D\xF0\x9F\x8F\xBB\n"; // 👍🏻 -> dup 👍
        out << "\xF0\x9F\xAB\xB1\xF0\x9F\x8F\xBB\xE2\x80\x8D\xF0\x9F\xAB\xB2\xF0\x9F\x8F\xBC\n"; // 🫱🏻‍🫲🏼 -> 🤝
        out << "corrupt-entry\n";
        out << "\xFF\xFE\n"; // invalid UTF-8
        out << "\xF0\x9F\x91\xA9\xF0\x9F\x8F\xBB\xE2\x80\x8D\xF0\x9F\xA4\x9D\xE2\x80\x8D\xF0\x9F\x91\xA8\xF0\x9F\x8F\xBC\n"; // 👩🏻‍🤝‍👨🏼 -> 👫
        out << "\xCE\xA9\n"; // Ω
        out << ":3\n"; // :3
    }
    EmojiCatalog migrated;
    migrated.SetRecentPath(migrateFile);
    assert(migrated.EnsureLoaded(dataset));
    assert(migrated.RecentTexts().size() == 5);
    assert(migrated.RecentTexts()[0] == "\xF0\x9F\x91\x8D"); // 👍
    assert(migrated.RecentTexts()[1] == "\xF0\x9F\xA4\x9D"); // 🤝
    assert(migrated.RecentTexts()[2] == "\xF0\x9F\x91\xAB"); // 👫
    assert(migrated.RecentTexts()[3] == "\xCE\xA9");         // Ω
    assert(migrated.RecentTexts()[4] == ":3");
    for (const auto& t : migrated.RecentTexts())
        assert(!EmojiCatalog::ContainsSkinToneModifier(t));
    // Verify migrated file on disk was persisted cleanly.
    std::ifstream checkIn(migrateFile);
    std::vector<std::string> diskLines;
    std::string l;
    while (std::getline(checkIn, l))
        if (!l.empty()) diskLines.push_back(l);
    assert(diskLines == migrated.RecentTexts());
    std::filesystem::remove_all(tempDir);

    // Top-right work-area placement & edge clamping (single, compact, secondary, negative coords).
    Rect mon1{0, 26, 1280, 694};
    Rect p1 = EmojiPicker::PlaceTopRight(mon1);
    assert(p1.x >= mon1.x && p1.Right() + 2 * EmojiPicker::kBorderWidth <= mon1.Right());
    assert(p1.y >= mon1.y && p1.Bottom() + 2 * EmojiPicker::kBorderWidth <= mon1.Bottom());
    // Must be in the top-right corner of the work area (respecting bar top y=26 and margin=10).
    assert(p1.x == mon1.Right() - EmojiPicker::kWidth - 2 * EmojiPicker::kBorderWidth - 10);
    assert(p1.y == mon1.y + 10);

    Rect small{1280, 26, 300, 210};
    Rect compact = EmojiPicker::PlaceTopRight(small);
    assert(compact.x >= small.x && compact.y >= small.y);
    assert(compact.Right() + 2 * EmojiPicker::kBorderWidth <= small.Right());
    assert(compact.Bottom() + 2 * EmojiPicker::kBorderWidth <= small.Bottom());

    Rect mon2{1920, 26, 1280, 774};
    Rect p2 = EmojiPicker::PlaceTopRight(mon2);
    assert(p2.x == mon2.Right() - EmojiPicker::kWidth - 2 * EmojiPicker::kBorderWidth - 10);
    assert(p2.y == mon2.y + 10);

    // Negative monitor coordinates (e.g. left secondary monitor).
    Rect negMon{-1920, 26, 1920, 1054};
    Rect pNeg = EmojiPicker::PlaceTopRight(negMon);
    assert(pNeg.x >= negMon.x && pNeg.Right() + 2 * EmojiPicker::kBorderWidth <= negMon.Right());
    assert(pNeg.x == negMon.Right() - EmojiPicker::kWidth - 2 * EmojiPicker::kBorderWidth - 10);
    assert(pNeg.y == negMon.y + 10);

    // Position persistence & recovery (disconnected monitor, resolution shrink, negative coords, invalid file).
    auto geomDirTemplate = (std::filesystem::temp_directory_path() / "kohiko-test-emoji-geom-XXXXXX").string();
    assert(mkdtemp(geomDirTemplate.data()));
    const auto geomDir = std::filesystem::path(geomDirTemplate);
    const auto geomFile = geomDir / "emoji_geometry";
    {
        XConnection fakeConn;
        EmojiPicker picker(fakeConn);
        picker.SetGeometryPath(geomFile.string());

        // No saved position -> top-right default on fallback monitor.
        picker.EnsureVisible({{"DP-1", mon1}, {"DP-2", mon2}}, "DP-1", mon1);
        assert(!picker.HasSavedPosition());
        assert(picker.Geometry().x == p1.x && picker.Geometry().y == p1.y);
        assert(picker.MonitorName() == "DP-1");

        // Save position on negative-coordinate monitor.
        picker.SetPosition({-500, 120}, "LEFT-1", true);
        assert(picker.HasSavedPosition());
        assert(std::filesystem::exists(geomFile));

        // Reload into a fresh EmojiPicker and confirm exact negative-coordinate restoration.
        EmojiPicker reloaded(fakeConn);
        reloaded.SetGeometryPath(geomFile.string());
        reloaded.EnsureVisible({{"LEFT-1", negMon}, {"DP-1", mon1}}, "DP-1", mon1);
        assert(reloaded.HasSavedPosition());
        assert(reloaded.Geometry().x == -500 && reloaded.Geometry().y == 120);
        assert(reloaded.MonitorName() == "LEFT-1");

        // Monitor shrinks so saved position falls partially off-edge -> clamped inside.
        Rect shrunk{-600, 26, 600, 400};
        reloaded.EnsureVisible({{"LEFT-1", shrunk}, {"DP-1", mon1}}, "DP-1", mon1);
        assert(reloaded.Geometry().x >= shrunk.x);
        assert(reloaded.Geometry().Right() + 2 * EmojiPicker::kBorderWidth <= shrunk.Right());
        assert(reloaded.Geometry().y >= shrunk.y);
        assert(reloaded.Geometry().Bottom() + 2 * EmojiPicker::kBorderWidth <= shrunk.Bottom());

        // Saved monitor disconnected -> recovers cleanly to fallback top-right.
        EmojiPicker disconnected(fakeConn);
        disconnected.SetGeometryPath(geomFile.string());
        disconnected.EnsureVisible({{"DP-1", mon1}}, "DP-1", mon1);
        assert(disconnected.Geometry().x == p1.x && disconnected.Geometry().y == p1.y);
        assert(disconnected.MonitorName() == "DP-1");

        // Corrupt geometry file -> ignored safely, falls back to top-right.
        {
            std::ofstream out(geomFile);
            out << "not-numbers here\n";
        }
        EmojiPicker corrupt(fakeConn);
        corrupt.SetGeometryPath(geomFile.string());
        corrupt.EnsureVisible({{"DP-1", mon1}}, "DP-1", mon1);
        assert(!corrupt.HasSavedPosition());
        assert(corrupt.Geometry().x == p1.x && corrupt.Geometry().y == p1.y);

        // Failed copy (no X11 display connection) must NOT fire confirmation callback.
        int copiedCallbacks = 0;
        corrupt.SetOnCopied([&](const std::string&, const std::string&, int, std::shared_ptr<cairo_surface_t>) {
            ++copiedCallbacks;
        });
        assert(!corrupt.CopyItem(catalog.All()[0]));
        assert(copiedCallbacks == 0);
        assert(!corrupt.OwnsClipboard());
        assert(corrupt.LastAction() == "copy_failed");
    }
    std::filesystem::remove_all(geomDir);

    std::cout << "PASS: EmojiData loaded " << catalog.Size()
              << " entries, EN/UK search, MRU persistence, top-right placement, persistence & recovery verified\n";
    return 0;
}
