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

// The numbers on the taskbar: the workspaces in use, once there's more than the first.
TEST(WindowGroups, AnIconSaysHowManyWaitInItsWindowsTogether) {
    Rows rows;
    fbx::shared::WindowRow r = rowOf(0, 1, 9, 4);
    r.badge_ = 7;
    EXPECT_EQ(7u, (*rows.take(r))[0].badge);
    Keys order;
    std::vector<Win> open{{7, 7, false, 1, 1, "chat", "b"}, {3, 3, false, 1, 1, "files", "home"}, {2, 2, false, 1, 1, "chat", "a"}};
    open[0].badge = 3;
    open[2].badge = 98;
    const auto g = groups(order, {}, open);
    ASSERT_EQ(2u, g.size());
    EXPECT_EQ(101u, g[0].key == "chat" ? g[0].badge : g[1].badge);
    EXPECT_EQ(0u, g[0].key == "files" ? g[0].badge : g[1].badge);
    EXPECT_EQ("", badgeText(0));
    EXPECT_EQ("3", badgeText(3));
    EXPECT_EQ("99", badgeText(99));
    EXPECT_EQ("99+", badgeText(101));
}

TEST(Workspaces, HaveNumbersOnceThereAreSeveral) {
    using D = std::vector<uint8_t>;
    Win a{1, 1, false, 1, 1, "files", "home"}, b{2, 2, true, 1, 1, "notes", "b"};
    EXPECT_EQ(D{}, desks({}, 0));
    EXPECT_EQ(D{}, desks({a, b}, 0));
    EXPECT_EQ((D{0, 4}), desks({a, b}, 4));          // (an empty one, in view)
    b.desk = 2;
    EXPECT_EQ((D{0, 2}), desks({a, b}, 0));
    EXPECT_EQ((D{0, 2, 8}), desks({b, a}, 8));
    EXPECT_EQ((D{2}), desks({b}, 2));
    ASSERT_EQ(1u, onDesk({a, b}, 2).size());
    EXPECT_EQ(2u, onDesk({a, b}, 2)[0].id);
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

TEST(SecondTaskbar, TheWindowsOnItsScreenInTheOrderOpened) {
    const auto win = [](uint32_t id, uint8_t screen, uint8_t desk = 0, bool minimized = false) {
        Win w; w.window = w.id = id; w.screen = screen; w.desk = desk; w.minimized = minimized; return w;
    };
    // Used last first: 7 (on the monitor) is in use.
    std::vector<Win> all{win(7, 1), win(3, 0), win(9, 1), win(5, 1, 1), win(2, 1)};
    OnScreen o = onScreen(all, 1, 0);
    ASSERT_EQ(3u, o.windows.size()) << "not the laptop's, not another workspace's";
    EXPECT_EQ(2u, o.windows[0].window);
    EXPECT_EQ(7u, o.windows[1].window);
    EXPECT_EQ(9u, o.windows[2].window);
    EXPECT_EQ(1u, o.front);
    // The one in use is on the laptop's screen: none here is.
    o = onScreen({win(3, 0), win(7, 1)}, 1, 0);
    EXPECT_EQ(SIZE_MAX, o.front);
    // Minimized: none in use either.
    o = onScreen({win(7, 1, 0, true), win(3, 1)}, 1, 0);
    EXPECT_EQ(SIZE_MAX, o.front);
    EXPECT_EQ(2u, o.windows.size());
    // Another workspace in view: its windows.
    o = onScreen(all, 1, 1);
    ASSERT_EQ(1u, o.windows.size());
    EXPECT_EQ(5u, o.windows[0].window);
    EXPECT_EQ(0u, o.front) << "the first of that workspace's is the one in use";
}

TEST(SecondTaskbar, EachRowSaysItsScreen) {
    Rows rows;
    auto r = rowOf(0, 1, 4, 5);
    r.screen_ = 1;
    const auto got = rows.take(r);
    ASSERT_TRUE(got);
    EXPECT_EQ(1u, (*got)[0].screen);
}
