// The taskbar's and Alt+Tab's windows (shell_windows.h).
#include "../src/shell_windows.h"
#include <gtest/gtest.h>

using namespace fbx::xshell::bar;
using Keys = std::vector<std::string>;

static fbx::shared::WindowRow rowOf(uint32_t i, uint32_t n, uint32_t list, uint32_t id) {
    fbx::shared::WindowRow r{};
    r.index_ = i; r.count_ = n; r.list_ = list; r.window_ = id; r.surface_id_ = id + 100; r.w_ = 800; r.h_ = 600;
    std::strcpy(r.title_, "a window");
    return r;
}

TEST(WindowRows, OnlyAWholeListCounts) {
    Rows rows;
    EXPECT_FALSE(rows.take(rowOf(0, 2, 1, 5)));
    const auto two = rows.take(rowOf(1, 2, 1, 6));
    ASSERT_TRUE(two);
    ASSERT_EQ(2u, two->size());
    EXPECT_EQ(6u, (*two)[1].window);
    EXPECT_EQ(106u, (*two)[1].id);
    EXPECT_FALSE(rows.take(rowOf(0, 3, 2, 5)));
    EXPECT_FALSE(rows.take(rowOf(0, 2, 3, 7)));      // a newer one took over
    EXPECT_FALSE(rows.take(rowOf(1, 3, 2, 6)));
    EXPECT_EQ(2u, rows.take(rowOf(1, 2, 3, 8))->size());
    EXPECT_TRUE(rows.take(fbx::shared::WindowRow{})->empty());
}

TEST(WindowGroups, OneIconForEachAppInTheUsersOrder) {
    Keys order;
    const Keys pinned{"files", "mail"};
    std::vector<Win> open{{7, 7, false, 1, 1, "notes", "b"}, {3, 3, false, 1, 1, "files", "home"}, {2, 2, false, 1, 1, "notes", "a"}};
    auto g = groups(order, pinned, open);
    EXPECT_EQ((Keys{"files", "mail", "notes"}), order);
    EXPECT_TRUE(g[2].front);
    EXPECT_FALSE(g[0].front);
    EXPECT_EQ(2u, g[2].windows[0].window);           // the one opened first
    open[2].id = 99;                                 // it shows another surface: in its place still
    EXPECT_EQ(99u, groups(order, pinned, open)[2].windows[0].id);
    EXPECT_EQ(Does::Open, click(g[1]));
    EXPECT_EQ(Does::Raise, click(g[0]));
    EXPECT_EQ(Does::Choose, click(g[2]));
    moveTo(order, 2, 0);
    EXPECT_EQ((Keys{"notes", "files", "mail"}), order);
    open = {{3, 3, false, 1, 1, "files", "home"}};
    g = groups(order, pinned, open);
    EXPECT_EQ((Keys{"files", "mail"}), order);       // not open and not pinned
    EXPECT_EQ(Does::Minimize, click(g[0]));
    open[0].minimized = true;
    EXPECT_EQ(Does::Raise, click(groups(order, pinned, open)[0]));
}

TEST(WindowGroups, SuperAndItsNumberGoesThroughAnAppsWindows) {
    Keys order;
    const Keys pinned{"files", "mail"};
    // (The one used last first; the notes were opened 2, 5, 7.)
    std::vector<Win> open{{3, 3, false, 1, 1, "files", "home"}, {5, 5, false, 1, 1, "notes", "b"}, {7, 7, false, 1, 1, "notes", "c"}, {2, 2, true, 1, 1, "notes", "a"}};
    const auto press = [&](size_t i) { return byKey(groups(order, pinned, open)[i], open); };
    EXPECT_EQ(Does::Open, press(1).does);
    EXPECT_EQ(Does::Minimize, press(0).does);        // its only one, in front
    EXPECT_EQ(3u, press(0).id);
    const auto raise = [&](uint32_t id) {
        const auto at = std::ranges::find(open, id, &Win::id);
        std::rotate(open.begin(), at, at + 1);
        open.front().minimized = false;
    };
    for (const uint32_t next : {5u, 7u, 2u, 5u}) {   // the one used last, then on, and round
        const ByKey k = press(2);
        EXPECT_EQ(Does::Raise, k.does);
        EXPECT_EQ(next, k.id);
        raise(k.id);
    }
    EXPECT_EQ(Does::Raise, press(0).does);
}

TEST(WindowGroups, AProgramTheDesktopDoesntKnowGoesByItsTitle) {
    EXPECT_EQ("~Chromium", keyOf({1, 1, false, 1, 1, "", "A - B - Chromium"}));
    EXPECT_EQ("~xterm", keyOf({1, 1, false, 1, 1, "", "xterm"}));
    EXPECT_EQ("~Window", keyOf({1, 1, false, 1, 1, "", ""}));
}

TEST(PinnedApps, AreKeptInPiecesThatFit) {
    Keys ids;
    for (int i = 0; i < 12; ++i) ids.push_back("com.freebsdx.application" + std::to_string(i));
    const auto pieces = inPieces(ids, 127);
    ASSERT_GT(pieces.size(), 1u);
    Keys back;
    for (const auto& p : pieces) { EXPECT_LE(p.size(), 127u); addPiece(back, p); }
    EXPECT_EQ(ids, back);
    addPiece(back, "com.freebsdx.application3,,new");
    EXPECT_EQ(13u, back.size());
}

TEST(WindowPictures, KeepTheirShape) {
    const auto p = pictureOf({1, 1, false, 1200, 600, "", ""}, 220, 136);
    EXPECT_FLOAT_EQ(220, p.w);
    EXPECT_FLOAT_EQ(110, p.h);
    EXPECT_FLOAT_EQ(100, pictureOf({1, 1, false, 100, 50, "", ""}, 220, 136).w);   // not larger than it is
}
