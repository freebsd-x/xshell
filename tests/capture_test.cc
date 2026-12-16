#include "shell_capture.h"

#include <gtest/gtest.h>

using fbx::xshell::capture::AreaPick;

TEST(AreaPick, DrawnEitherWay) {
    AreaPick a;
    a.press(300, 200);
    a.move(100, 50, 1920, 1080);
    a.release();
    EXPECT_TRUE(a.any());
    EXPECT_EQ(a.x, 100); EXPECT_EQ(a.y, 50); EXPECT_EQ(a.w, 200); EXPECT_EQ(a.h, 150);
}
TEST(AreaPick, StaysOnTheScreen) {
    AreaPick a;
    a.press(1800, 1000);
    a.move(5000, 5000, 1920, 1080);
    a.release();
    EXPECT_EQ(a.x + a.w, 1920); EXPECT_EQ(a.y + a.h, 1080);
    a.press(1860, 1040);                       // moved by its middle
    a.move(1900, 1070, 1920, 1080);
    EXPECT_EQ(a.x, 1800); EXPECT_EQ(a.y, 1000);
    a.move(0, 0, 1920, 1080);
    EXPECT_EQ(a.x, 0); EXPECT_EQ(a.y, 0); EXPECT_EQ(a.w, 120);
}
TEST(AreaPick, SidesAndCorners) {
    AreaPick a;
    a.press(100, 100); a.move(300, 200, 1920, 1080); a.release();
    EXPECT_EQ(a.partAt(200, 150), AreaPick::kWhole);
    EXPECT_EQ(a.partAt(101, 150), AreaPick::kLeft);
    EXPECT_EQ(a.partAt(299, 201), AreaPick::kRight | AreaPick::kBottom);
    EXPECT_EQ(a.partAt(600, 600), AreaPick::kNew);
    a.press(300, 150); a.move(400, 900, 1920, 1080); a.release();
    EXPECT_EQ(a.w, 300); EXPECT_EQ(a.h, 100);
    a.press(100, 150); a.move(500, 150, 1920, 1080); a.release();   // past the other side
    EXPECT_EQ(a.x, 400); EXPECT_EQ(a.w, 100);
}
TEST(AreaPick, APressAloneChangesNothing) {
    AreaPick a;
    a.press(10, 10); a.release();
    EXPECT_FALSE(a.any());
    a.press(100, 100); a.move(300, 200, 1920, 1080); a.release();
    a.press(900, 900); a.release();
    EXPECT_EQ(a.x, 100); EXPECT_EQ(a.w, 200);
}
TEST(Recording, HowLong) {
    using fbx::xshell::capture::lasted;
    EXPECT_EQ(lasted(0), "0:00");
    EXPECT_EQ(lasted(75), "1:15");
    EXPECT_EQ(lasted(3725), "1:02:05");
}
