// What the search window finds and what it puts first: names, settings, the home folder's
// files, sums and units.
#include "shell_sum.h"
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>

namespace fs = std::filesystem;

TEST(Find, BestFirst) {
    const auto m = [](const char* typed, const char* name) { return find::match(find::folded(typed), find::folded(name)); };
    EXPECT_EQ(m("notes", "Notes"), 100);
    EXPECT_GT(m("no", "Notes"), m("no", "Piano"));
    EXPECT_GT(m("edit", "Text Editor"), m("edit", "Credits"));
    EXPECT_EQ(m("te", "Text Editor"), 90);
    EXPECT_EQ(m("vp", "Video Player"), 65);
    EXPECT_EQ(m("red", "holiday_red.png"), 75);
    EXPECT_EQ(m("2025 report", "report-2025.pdf"), 40);
    EXPECT_EQ(m("2025 rapport", "report-2025.pdf"), 0);
    EXPECT_EQ(m("휴가", "가족 휴가.txt"), 75);
    EXPECT_EQ(m("휴가", "가족 \u1112\u1172\u1100\u1161.txt"), 75);              // (as a Mac writes it)
    EXPECT_EQ(m("\u1112\u1161\u11AB", "한"), 100);
    EXPECT_EQ(m("café", "cafe\u0301"), 100);
    EXPECT_EQ(m("がっこう", "\u304B\u3099っこう"), 100);
    EXPECT_EQ(find::folded("VIE\u0323\u0302T"), "việt");
    EXPECT_EQ(find::folded("A\u1112\u1161\u11AB\u1100\u1173\u11AF ㅎㅏ \u1100 é"), "a한글 ㅎㅏ \u1100 é");
    EXPECT_EQ(find::folded("ÉÀÞ×Ÿ ŁÓDŹ ΑΆΏ ЁЖ Ҋ ƯẾ Ａ İı"), "éàþ×ÿ łódź αάώ ёж ҋ ưế ａ İı");
    for (char32_t c = 0x80; c < 0x10000; ++c) {      // as long as it was, and small only once
        const char32_t l = fbx::shared::lowerCase(c);
        ASSERT_EQ(l < 0x800, c < 0x800) << std::hex << static_cast<uint32_t>(c);
        ASSERT_EQ(fbx::shared::lowerCase(l), l) << std::hex << static_cast<uint32_t>(c);
        ASSERT_EQ(fbx::shared::lowerCase(fbx::shared::upperCase(l)), l) << std::hex << static_cast<uint32_t>(c);
    }
    EXPECT_EQ(fbx::shared::upperCase("éàþ×ÿ łódź ς αάώ ёж ưế ａ 가 ß"), "ÉÀÞ×Ÿ ŁÓDŹ ς ΑΆΏ ЁЖ ƯẾ Ａ 가 ß");
    EXPECT_EQ(fbx::shared::titleCase("élodie ÉCOLE\nжук a"), "Élodie École\nЖук A");
    EXPECT_EQ(find::folded("\xC3"), "\xC3");
    EXPECT_EQ(find::folded("\xE1\xBA"), "\xE1\xBA");
    EXPECT_EQ(m(" ", "x"), 0);
    EXPECT_EQ(m("", ""), 0);
}

TEST(Find, WhatsUsedMostMovesUpAmongAlike) {
    const int rare = find::match("ma", "maps") + find::oftenOpened(0), often = find::match("ma", "mail") + find::oftenOpened(40);
    EXPECT_GT(often, rare);
    // But not over what fits better.
    EXPECT_GT(find::match("maps", "maps"), find::match("map", "bitmap") + find::oftenOpened(100000));
}

TEST(Find, Settings) {
    const auto best = [](const char* typed) {
        const find::Setting* b = nullptr;
        int top = 0;
        for (const auto& s : find::kSettings) if (const int m = find::match(typed, s); m > top) { top = m; b = &s; }
        return std::string(b ? b->section : "nothing");
    };
    EXPECT_EQ(best("sound"), "sound");
    EXPECT_EQ(best("volume"), "volume");
    EXPECT_EQ(best("brightn"), "brightness");
    EXPECT_EQ(best("wifi"), "network");
    EXPECT_EQ(best("time zone"), "timezone");
    EXPECT_EQ(best("hangul"), "keyboard");
    EXPECT_EQ(best("24"), "hour12");
    EXPECT_EQ(best("screen reader"), "reader");
    EXPECT_EQ(best("lock"), "lock");
    EXPECT_EQ(best("zzz"), "nothing");
}

TEST(Find, FilesOfTheWholeHome) {
    char dir[] = "/tmp/find_test.XXXXXX";
    ASSERT_NE(::mkdtemp(dir), nullptr);
    const fs::path home(dir);
    const auto put = [&](const char* p) { fs::create_directories((home / p).parent_path()); std::ofstream(home / p) << "x"; };
    put("a/b/c/d/e/f/g/deep report.txt");
    put("Documents/Report.txt");
    put(".hidden/report.txt");
    put("보고서.txt");
    put("\u1106\u1162\u11A8/\u1109\u1161\u110C\u1175\u11AB B.txt");              // "맥/사진 B.txt", from a Mac
    fs::create_directory_symlink(home, home / "round");

    find::FileIndex files;
    files.read(home.string(), 64, 10000);
    auto r = files.find("report", 10);
    ASSERT_EQ(r.size(), 2u);
    EXPECT_EQ(r[0].path, (home / "Documents/Report.txt").string());
    EXPECT_EQ(r[1].path, (home / "a/b/c/d/e/f/g/deep report.txt").string());
    EXPECT_EQ(files.find("보고", 10).size(), 1u);
    r = files.find("사진 b", 10);
    ASSERT_EQ(r.size(), 1u);
    EXPECT_EQ(r[0].path, (home / "\u1106\u1162\u11A8/\u1109\u1161\u110C\u1175\u11AB B.txt").string());   // (its own name, to open it by)
    r = files.find("documents", 10);
    ASSERT_EQ(r.size(), 1u);
    EXPECT_TRUE(r[0].folder);
    EXPECT_EQ(files.find("report", 1).size(), 1u);

    files.read(home.string(), 1, 10000);                 // only what's nearest
    EXPECT_TRUE(files.find("report", 10).empty());
    files.read(home.string(), 64, 3);                    // a full home
    EXPECT_EQ(files.size(), 3u);
    files.read((home / "no such").string(), 64, 10);
    EXPECT_EQ(files.size(), 0u);
    fs::remove_all(home);
}

TEST(Sum, Sums) {
    const auto v = [](const char* t) { const auto r = sum::of(t); return r ? r->value : std::string("-"); };
    EXPECT_EQ(v("2+2"), "4");
    EXPECT_EQ(sum::of("2+2")->shown, "2+2 = 4");
    EXPECT_EQ(v("-2^2"), "-4");
    EXPECT_EQ(v("200+10%"), "220");
    EXPECT_EQ(v("sqrt(16)"), "4");
    EXPECT_EQ(v("8÷4"), "2");
    EXPECT_EQ(v("10-3-2"), "5");
    EXPECT_EQ(v("100/5/2"), "10");
    for (const char* no : {"", "2026", "-5", "2+", "report-3", "1/0", "2026-12-16", "02-123-4567", "a+b", "c++", "2026/12/30", "30/12/2026", "+82-10-1234-5678", "010-1234-5678", "555-123-4567", "1-800-123-4567"}) EXPECT_EQ(v(no), "-") << no;
}

TEST(Sum, Units) {
    const auto s = [](const char* t) { const auto r = sum::of(t); return r ? r->shown : std::string("-"); };
    EXPECT_TRUE(s("5 km in miles").starts_with("5 km = 3.10685596")) << s("5 km in miles");
    EXPECT_EQ(s("5km to m"), "5 km = 5000 m");
    EXPECT_TRUE(s("100 F in C").starts_with("100 °F = 37.77")) << s("100 F in C");
    EXPECT_EQ(s("12 inches in ft"), "12 in = 1 ft");
    EXPECT_EQ(s("2*3 GB in MB"), "6 GB = 6000 MB");
    EXPECT_EQ(s("10 fl oz to ml").substr(0, 15), "10 fl oz = 295.");
    EXPECT_EQ(s("5 km in kg"), "-");
    EXPECT_EQ(s("notes in folder"), "-");
    EXPECT_EQ(s("10 in to cm"), "10 in = 25.4 cm");
}
