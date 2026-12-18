// Smoke tests for every xshell panel builder (shell_panels.cc).
//
// The main() decomposition carved 149 inline panel blocks into free
// buildXPanel(ShellContext&) functions. Each builds a widget tree into the
// shared ShellContext; all XBus traffic is deferred into callbacks that
// early-out when g_shell_xbus is null. These tests exercise construction of
// every builder with g_shell_xbus == nullptr, catching null derefs, bad
// fixed-array indexing, and exceptions at build time — the failure modes a
// refactor of this size is most likely to introduce. Behavioural (XBus
// round-trip) coverage is out of scope; this is a construction safety net.

#include "shell_panels.h"
#include <gtest/gtest.h>
#include <memory>
#include <vector>

namespace {
// A fresh, disconnected world for each builder: null XBus + empty context.
struct SmokeEnv {
    SmokeEnv() { g_shell_xbus = nullptr; }
    ShellContext ctx;
};
std::shared_ptr<SwitchWidget> sw() { return std::make_shared<SwitchWidget>(false); }
}  // namespace

TEST(PanelsSmokeTest, AudioOutputPanel) {
    SmokeEnv e;
    buildAudioOutputPanel(e.ctx);
    SUCCEED();
}

TEST(PanelsSmokeTest, BluetoothDevicePanel) {
    SmokeEnv e;
    buildBluetoothDevicePanel(e.ctx);
    SUCCEED();
}

TEST(PanelsSmokeTest, MediaPlaybackPanel) {
    SmokeEnv e;
    buildMediaPlaybackPanel(e.ctx);
    SUCCEED();
}

TEST(PanelsSmokeTest, ColorFilterPanel) {
    SmokeEnv e;
    buildColorFilterPanel(e.ctx);
    SUCCEED();
}

TEST(PanelsSmokeTest, WakeLockPanel) {
    SmokeEnv e;
    buildWakeLockPanel(e.ctx);
    SUCCEED();
}

TEST(PanelsSmokeTest, KeyboardBacklightPanel) {
    SmokeEnv e;
    buildKeyboardBacklightPanel(e.ctx);
    SUCCEED();
}

TEST(PanelsSmokeTest, BatteryIndicatorPanel) {
    SmokeEnv e;
    buildBatteryIndicatorPanel(e.ctx);
    SUCCEED();
}

TEST(PanelsSmokeTest, NotifBadgePanel) {
    SmokeEnv e;
    buildNotifBadgePanel(e.ctx);
    SUCCEED();
}

TEST(PanelsSmokeTest, OsdOverlayPanel) {
    SmokeEnv e;
    buildOsdOverlayPanel(e.ctx);
    SUCCEED();
}

TEST(PanelsSmokeTest, SystemTrayPanel) {
    SmokeEnv e;
    buildSystemTrayPanel(e.ctx);
    SUCCEED();
}

TEST(PanelsSmokeTest, NightLightPanel) {
    SmokeEnv e;
    buildNightLightPanel(e.ctx);
    SUCCEED();
}

TEST(PanelsSmokeTest, MicMutePanel) {
    SmokeEnv e;
    buildMicMutePanel(e.ctx);
    SUCCEED();
}

TEST(PanelsSmokeTest, BatterySaverPanel) {
    SmokeEnv e;
    buildBatterySaverPanel(e.ctx);
    SUCCEED();
}

TEST(PanelsSmokeTest, UpdatesButtonPanel) {
    SmokeEnv e;
    std::vector<AppMetadata> apps;
    buildUpdatesButtonPanel(e.ctx, apps);
    SUCCEED();
}

TEST(PanelsSmokeTest, NetworkWifiPanel) {
    SmokeEnv e;
    buildNetworkWifiPanel(e.ctx);
    SUCCEED();
}

TEST(PanelsSmokeTest, AirplaneModePanel) {
    SmokeEnv e;
    buildAirplaneModePanel(e.ctx, sw(), sw());
    SUCCEED();
}

