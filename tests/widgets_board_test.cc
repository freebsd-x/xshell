#include "widgets_board.h"

#include <gtest/gtest.h>

using namespace board;

TEST(WidgetsBoard, TheFirstTimeAllSevenAreThere) {
    const auto items = parse("");
    EXPECT_EQ(items.size(), 7u);
    for (Kind k : kAll) EXPECT_TRUE(has(items, k)) << nameOf(k);
    EXPECT_TRUE(parse("-").empty());
    EXPECT_EQ(text({}), "-");
}

TEST(WidgetsBoard, KeptAsTextAndReadBack) {
    std::vector<Item> items{{Kind::Clock, Size::Small}, {Kind::Weather, Size::Large}, {Kind::Notes, Size::Medium}};
    EXPECT_EQ(text(items), "clock:s,weather:l,notes:m");
    EXPECT_EQ(parse(text(items)), items);
}

TEST(WidgetsBoard, WhatIsNotOneOrComesTwiceIsLeftOut) {
    const auto items = parse("clock:s,news:m,clock:l,,system");
    ASSERT_EQ(items.size(), 2u);
    EXPECT_EQ(items[0], (Item{Kind::Clock, Size::Small}));
    EXPECT_EQ(items[1], (Item{Kind::System, Size::Medium}));
}

TEST(WidgetsBoard, AddRemoveResizeMove) {
    std::vector<Item> items{{Kind::Clock, Size::Small}};
    add(items, Kind::Notes);
    add(items, Kind::Notes);
    EXPECT_EQ(items.size(), 2u);
    resize(items, Kind::Notes, Size::Large);
    EXPECT_EQ(items[1].size, Size::Large);
    move(items, 1, 0);
    EXPECT_EQ(items[0].kind, Kind::Notes);
    move(items, 0, 9);                               // (nowhere: left as it is)
    EXPECT_EQ(items[0].kind, Kind::Notes);
    remove(items, Kind::Notes);
    EXPECT_FALSE(has(items, Kind::Notes));
}

TEST(WidgetsBoard, SmallOnesGoSideBySide) {
    const auto spots = layout({{Kind::Clock, Size::Small}, {Kind::System, Size::Small}, {Kind::Photos, Size::Large},
                               {Kind::Notes, Size::Small}, {Kind::Music, Size::Medium}});
    ASSERT_EQ(spots.size(), 5u);
    EXPECT_EQ(spots[0], (Spot{0, 0, 1, 1}));
    EXPECT_EQ(spots[1], (Spot{1, 0, 1, 1}));
    EXPECT_EQ(spots[2], (Spot{0, 1, 2, 2}));
    EXPECT_EQ(spots[3], (Spot{0, 3, 1, 1}));         // alone: the right half stays empty
    EXPECT_EQ(spots[4], (Spot{0, 4, 2, 1}));
}

TEST(WidgetsBoard, WhatAScreenReaderSays) {
    EXPECT_EQ(weatherSays(12, 54, false, "Cloudy"), "Weather, 12 degrees, cloudy");
    EXPECT_EQ(weatherSays(12, 54, true, ""), "Weather, 54 degrees");
    EXPECT_EQ(systemSays(12, 40, 71, 80), "System, processor 12 percent, memory 40 percent, disk 71 percent, battery 80 percent");
    EXPECT_EQ(systemSays(1, 2, 3, -1), "System, processor 1 percent, memory 2 percent, disk 3 percent");
}

TEST(WidgetsBoard, Percentages) {
    EXPECT_EQ(percent(100, 1000, 150, 1100), 50);
    EXPECT_EQ(percent(100, 1000, 100, 1000), 0);     // (no time between)
    EXPECT_EQ(percent(200, 1000, 100, 1100), 0);     // (went back)
    EXPECT_EQ(share(1, 3), 33);
    EXPECT_EQ(share(5, 0), 0);
    EXPECT_EQ(share(9, 4), 100);
}

TEST(WidgetsBoard, ClocksElsewhere) {
    EXPECT_EQ(cityOf("Asia/Seoul"), "Seoul");
    EXPECT_EQ(cityOf("America/Argentina/Buenos_Aires"), "Buenos Aires");
    const int64_t noon = 1797508800;                 // 2026-12-17 12:00 UTC
    EXPECT_EQ(clockAt(noon, 9 * 3600, false), "21:00");
    EXPECT_EQ(clockAt(noon, 9 * 3600, true), "9:00 PM");
    EXPECT_EQ(clockAt(noon, -12 * 3600, true), "12:00 AM");
    EXPECT_EQ(clockAt(noon + 5 * 60, 0, false), "12:05");
    EXPECT_EQ(dayThere(noon, 13 * 3600, 0), "Tomorrow");
    EXPECT_EQ(dayThere(noon, -13 * 3600, 0), "Yesterday");
    EXPECT_EQ(dayThere(noon, 3600, 0), "Today");
}

TEST(WidgetsBoard, TheNextEvents) {
    const int today = 20804;
    const std::vector<Event> all{{today, 8 * 60, 9 * 60, false, "over"}, {today, 0, 0, true, "all day"},
                                 {today + 1, 9 * 60, 10 * 60, false, "tomorrow"}, {today, 14 * 60, 15 * 60, false, "later"},
                                 {today - 1, 9 * 60, 10 * 60, false, "yesterday"}, {today, 23 * 60, 60, false, "past midnight"}};
    const auto next = upcoming(all, today, 10 * 60, 3);
    ASSERT_EQ(next.size(), 3u);
    EXPECT_EQ(next[0].title, "all day");
    EXPECT_EQ(next[1].title, "later");
    EXPECT_EQ(next[2].title, "past midnight");
    EXPECT_EQ(upcoming(all, today, 10 * 60, 9).back().title, "tomorrow");
}

TEST(WidgetsBoard, ArrowsGoToTheNearestThatWay) {
    const auto spots = layout({{Kind::Clock, Size::Small}, {Kind::System, Size::Small}, {Kind::Photos, Size::Large},
                               {Kind::Notes, Size::Medium}});
    EXPECT_EQ(step(spots, 0, 1, 0), 1u);
    EXPECT_EQ(step(spots, 1, -1, 0), 0u);
    EXPECT_EQ(step(spots, 0, 0, 1), 2u);
    EXPECT_EQ(step(spots, 2, 0, 1), 3u);
    EXPECT_EQ(step(spots, 3, 0, 1), 3u);             // (the last: it stays)
    EXPECT_EQ(step(spots, 2, 0, -1), 0u);            // (a tie: the first)
    EXPECT_EQ(step(spots, 9, 0, 1), 0u);             // (none yet: the first)
}
