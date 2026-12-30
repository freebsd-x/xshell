// Unit tests for xshell pure helper functions (shell_helpers.h).
// No globals, no I/O, no XBus — runs anywhere gtest is available.

#include "xshell/file_filter.h"
#include "shell_helpers.h"
#include <gtest/gtest.h>

// ── parseTimerInput ───────────────────────────────────────────────────────────

TEST(ParseTimerInputTest, Empty) {
    EXPECT_EQ(parseTimerInput(""), 0);
}

TEST(ParseTimerInputTest, SecondsUnit) {
    EXPECT_EQ(parseTimerInput("30s"), 30);
    EXPECT_EQ(parseTimerInput("90s"), 90);
}

TEST(ParseTimerInputTest, MinutesUnit) {
    EXPECT_EQ(parseTimerInput("10m"), 600);
    EXPECT_EQ(parseTimerInput("1m"),  60);
    EXPECT_EQ(parseTimerInput("60m"), 3600);
}

TEST(ParseTimerInputTest, HoursUnit) {
    EXPECT_EQ(parseTimerInput("1h"),  3600);
    EXPECT_EQ(parseTimerInput("2h"),  7200);
}

TEST(ParseTimerInputTest, CompoundHoursMinutes) {
    EXPECT_EQ(parseTimerInput("1h30m"), 5400);
    EXPECT_EQ(parseTimerInput("2h5m"),  7500);
}

TEST(ParseTimerInputTest, CompoundHoursMinutesSeconds) {
    EXPECT_EQ(parseTimerInput("1h2m3s"), 3600 + 120 + 3);
}

TEST(ParseTimerInputTest, ColonStyleMMSS) {
    // "1:30" → 1*60 + 30 = 90
    EXPECT_EQ(parseTimerInput("1:30"), 90);
}

TEST(ParseTimerInputTest, ColonStyleHHMM) {
    // "10:00" → 10*60 = 600
    EXPECT_EQ(parseTimerInput("10:00"), 600);
    // "1:05" → 65
    EXPECT_EQ(parseTimerInput("1:05"), 65);
}

TEST(ParseTimerInputTest, BareNumberTreatedAsSeconds) {
    // No unit suffix → treated as seconds by the 's' default
    EXPECT_EQ(parseTimerInput("45"), 45);
}

TEST(ParseTimerInputTest, InvalidStringReturnsZero) {
    EXPECT_EQ(parseTimerInput("abc"),  0);
    EXPECT_EQ(parseTimerInput("xyz"),  0);
}

// ── fmtCountdown ─────────────────────────────────────────────────────────────

TEST(FmtCountdownTest, Zero) {
    EXPECT_EQ(fmtCountdown(0), "Done");
}

TEST(FmtCountdownTest, Negative) {
    EXPECT_EQ(fmtCountdown(-1), "Done");
}

TEST(FmtCountdownTest, SecondsBelowMinute) {
    EXPECT_EQ(fmtCountdown(1),  "1s");
    EXPECT_EQ(fmtCountdown(59), "59s");
}

TEST(FmtCountdownTest, ExactlyOneMinute) {
    EXPECT_EQ(fmtCountdown(60), "1m 00s");
}

TEST(FmtCountdownTest, MinutesAndSeconds) {
    EXPECT_EQ(fmtCountdown(90),   "1m 30s");
    EXPECT_EQ(fmtCountdown(3599), "59m 59s");
}

TEST(FmtCountdownTest, ExactlyOneHour) {
    EXPECT_EQ(fmtCountdown(3600), "1h 00m 00s");
}

TEST(FmtCountdownTest, HoursMinutesSeconds) {
    EXPECT_EQ(fmtCountdown(3661), "1h 01m 01s");
    EXPECT_EQ(fmtCountdown(7384), "2h 03m 04s");
}

TEST(FmtCountdownTest, LeadingZeroPaddingOnMinutesAndSeconds) {
    // 3600 + 5 = 1h 00m 05s
    EXPECT_EQ(fmtCountdown(3605), "1h 00m 05s");
}

// ── parseCalInput ─────────────────────────────────────────────────────────────

TEST(ParseCalInputTest, EmptyReturnsFalse) {
    std::string t; int h = 0, m = 0; bool tom = false;
    EXPECT_FALSE(parseCalInput("", t, h, m, tom));
}

TEST(ParseCalInputTest, NoTimeTokenReturnsFalse) {
    std::string t; int h = 0, m = 0; bool tom = false;
    EXPECT_FALSE(parseCalInput("Lunch with Alice", t, h, m, tom));
}

TEST(ParseCalInputTest, SimplePm) {
    std::string t; int h = 0, m = 0; bool tom = false;
    ASSERT_TRUE(parseCalInput("Call at 3pm", t, h, m, tom));
    EXPECT_EQ(t, "Call");
    EXPECT_EQ(h, 15);
    EXPECT_EQ(m, 0);
    EXPECT_FALSE(tom);
}

TEST(ParseCalInputTest, SimpleAm) {
    std::string t; int h = 0, m = 0; bool tom = false;
    ASSERT_TRUE(parseCalInput("Standup at 9am", t, h, m, tom));
    EXPECT_EQ(t, "Standup");
    EXPECT_EQ(h, 9);
    EXPECT_EQ(m, 0);
    EXPECT_FALSE(tom);
}

TEST(ParseCalInputTest, Noon12pm) {
    std::string t; int h = 0, m = 0; bool tom = false;
    ASSERT_TRUE(parseCalInput("Lunch 12pm", t, h, m, tom));
    EXPECT_EQ(h, 12); // 12pm stays 12
    EXPECT_EQ(m, 0);
}

TEST(ParseCalInputTest, Midnight12am) {
    std::string t; int h = 0, m = 0; bool tom = false;
    ASSERT_TRUE(parseCalInput("Run 12am", t, h, m, tom));
    EXPECT_EQ(h, 0); // 12am → 0
}

TEST(ParseCalInputTest, WithColonTime) {
    std::string t; int h = 0, m = 0; bool tom = false;
    ASSERT_TRUE(parseCalInput("Meeting at 14:30", t, h, m, tom));
    EXPECT_EQ(t, "Meeting");
    EXPECT_EQ(h, 14);
    EXPECT_EQ(m, 30);
}

TEST(ParseCalInputTest, TomorrowFlag) {
    std::string t; int h = 0, m = 0; bool tom = false;
    ASSERT_TRUE(parseCalInput("Doctor tomorrow at 10am", t, h, m, tom));
    EXPECT_TRUE(tom);
    EXPECT_EQ(t, "Doctor");
    EXPECT_EQ(h, 10);
}

TEST(ParseCalInputTest, TitleIsEventWhenOnlyTimeGiven) {
    std::string t; int h = 0, m = 0; bool tom = false;
    ASSERT_TRUE(parseCalInput("15:00", t, h, m, tom));
    EXPECT_EQ(t, "Event");
}

TEST(ParseCalInputTest, AmbiguousBareDigitIsIgnored) {
    // Bare "3" (no am/pm, no colon, h < 10) should not be accepted as a time
    std::string t; int h = 0, m = 0; bool tom = false;
    EXPECT_FALSE(parseCalInput("meeting at 3", t, h, m, tom));
}

TEST(ParseCalInputTest, TwoDigitBareHourIsAccepted) {
    // "10" >= 10, so it's accepted even without am/pm
    std::string t; int h = 0, m = 0; bool tom = false;
    ASSERT_TRUE(parseCalInput("Review 10", t, h, m, tom));
    EXPECT_EQ(h, 10);
}

// ── dndCountdownStr ───────────────────────────────────────────────────────────

TEST(DndCountdownStrTest, HoursAndMinutes) {
    EXPECT_EQ(dndCountdownStr(90),  "DND ends in 1h 30m");
    EXPECT_EQ(dndCountdownStr(121), "DND ends in 2h 1m");
}

TEST(DndCountdownStrTest, ExactHours) {
    EXPECT_EQ(dndCountdownStr(60),  "DND ends in 1h");
    EXPECT_EQ(dndCountdownStr(120), "DND ends in 2h");
}

TEST(DndCountdownStrTest, MinutesOnly) {
    EXPECT_EQ(dndCountdownStr(1),  "DND ends in 1m");
    EXPECT_EQ(dndCountdownStr(45), "DND ends in 45m");
    EXPECT_EQ(dndCountdownStr(59), "DND ends in 59m");
}

TEST(DndCountdownStrTest, FullDay) {
    // Maximum wrap-around value: 24*60 - 1 = 1439 minutes
    EXPECT_EQ(dndCountdownStr(1439), "DND ends in 23h 59m");
}

TEST(PageRange, Parses) {
    uint32_t f = 0, t = 0;
    auto is = [&](const char* s, uint32_t pages, uint32_t from, uint32_t to) {
        EXPECT_TRUE(parsePageRange(s, pages, f, t)) << s;
        EXPECT_EQ(f, from) << s;
        EXPECT_EQ(t, to) << s;
    };
    is("3", 0, 3, 3);
    is(" 2 - 5 ", 9, 2, 5);
    is("4-", 9, 4, 0xFFFF);
    is("2-50", 9, 2, 50);       // (to the last one)
    for (const char* s : {"", " ", "0", "0-3", "-3", "5-2", "a", "2-b", "1,3", "2-3-4", "99999999999"})
        EXPECT_FALSE(parsePageRange(s, 0, f, t)) << s;
    EXPECT_FALSE(parsePageRange("10", 9, f, t));
}

TEST(FileFilter, ListsTheKindsAskedFor) {
    using fbx::xshell::fileWanted;
    for (const char* all : {"", " ", "*/*", "*/*,inode/directory"}) EXPECT_TRUE(fileWanted("a.bin", all)) << all;
    EXPECT_TRUE(fileWanted("Photo.JPG", "image/*"));
    EXPECT_FALSE(fileWanted("notes.txt", "image/*"));
    EXPECT_FALSE(fileWanted("png", "image/*"));
    EXPECT_TRUE(fileWanted("report.hwp", ".pdf, .HWP"));
    EXPECT_FALSE(fileWanted("report.doc", ".pdf,.hwp"));
    EXPECT_FALSE(fileWanted(".pdf", ".pdf"));
    EXPECT_TRUE(fileWanted("a.jpeg", "image/png,image/jpeg"));
    EXPECT_FALSE(fileWanted("a.gif", "image/png,image/jpeg"));
    EXPECT_TRUE(fileWanted("a.gif", "application/x-never-heard-of"));   // (rather all than none)
    EXPECT_FALSE(fileWanted("a.txt", "inode/directory"));
}
