// Once a second, on the UI thread (a widget changed from another one, while it's being
// drawn, crashed the shell): the clock, and what the network, theme, brightness, sound
// and Bluetooth say; every 30 s the wake lock and battery, every hour the disks and
// updates; and the notices that come of them. (Moved out of main()'s XBus connect
// handler as it was.)
#include "shared/aside.h"
#include "shell_panels.h"
#include "xkit/application.h"
#include "xkit/translator.h"
#include "xkit/local_time.h"
#include "xshell/shell_sandbox.h"
#include "shared/icons.h"
#include <atomic>
#include <csignal>
#include <chrono>
#include <cstring>
#include <ctime>
#include "shared/event_log.h"
#include <format>
#include <iostream>
#include <mutex>
#include <set>
#include <thread>
#include <sys/wait.h>
#include <unistd.h>

namespace {
std::atomic<int> g_last_batt_warned{100};
// Battery Saver: put on by the battery at 10% (once each time it runs down: turned
// off by hand, it stays off), and off again on being plugged in if it was.
std::atomic<bool> g_saver_by_battery{false}, g_saver_done{false};

std::set<std::string> g_warned_disks;
}  // namespace

// Each battery reading (asked for every 30 s, and each change the compositor tells):
// the low-battery notices, and Battery Saver on at 10% and off when plugged in.
void onBatteryReading(const PowerState& s) {
    if (s.battery_state_ == 1 || s.battery_state_ == 2 || s.on_ac_) {   // plugged in: warned anew
        g_last_batt_warned.store(100);
        g_saver_done.store(false);
        if (g_saver_by_battery.exchange(false) && g_set_bat_saver) {
            g_set_bat_saver(false);
            fbx::event::info("Battery Saver off: plugged in");
        }
    }
    if (s.battery_state_ != 0) return;
    const int left = static_cast<int>(s.battery_life_), warned = g_last_batt_warned.load();
    const bool saver_now = left <= 10 && !g_bat_saver && !g_saver_done.exchange(true) && g_set_bat_saver;
    if (saver_now) {
        g_set_bat_saver(true);
        g_saver_by_battery.store(true);
        fbx::event::info(std::format("Battery Saver on: battery at {}%", left));
    }
    const bool critical = s.critical_ != 0 || left <= 5;
    if (!((critical && warned > 5) || (left <= 10 && warned > 10) || (left <= 20 && warned > 20))) return;
    g_last_batt_warned.store(critical ? std::min(left, 5) : left);
        postNotice("Battery", trf("Battery low: {0}%", {std::to_string(left)}),
               tr(critical ? "Plug in now: the computer goes to sleep in a minute, keeping what's open."
                  : left <= 10 ? (g_bat_saver ? "Battery Saver is on. Plug in soon." : "Plug in soon.")
                  : "Plug in soon."));
}

// Told once that there's little room on a disk, and again if that's so after there was more.
static void diskIs(const std::string& name, int used) {
    if (used < 85) g_warned_disks.erase(name);
    else if (used >= 90 && g_warned_disks.insert(name).second) postNotice("Storage", trf("Little room left on {0}", {name}), trf("{0}% of it is used.", {std::to_string(used)}));
}
// The ZFS pools, one after the other; with none, the disk the home folder is on.
static void lookAtDisks(XBusClient& xbus, uint32_t page) {
    xbus.Call("com.freebsdx.Disk", static_cast<uint32_t>(DiskOpcode::ListZpools), {reinterpret_cast<const uint8_t*>(&page), sizeof(page)}, [&xbus, page](const XBusMessage& r) {
        ZpoolListPage pg{};
        std::memcpy(&pg, r.payload_, sizeof(pg));
        if (!pg.count_) {
            const char* home = std::getenv("HOME");
            if (page == 0)
                if (const auto room = fbx::xshell::sandbox::roomAt(home && *home ? home : "/"); room.used >= 0) diskIs(room.mounted, room.used);
            return;
        }
        if (const uint64_t total = pg.pool_.used_bytes_ + pg.pool_.free_bytes_)
            diskIs(std::string(pg.pool_.name_, ::strnlen(pg.pool_.name_, sizeof(pg.pool_.name_))), static_cast<int>(pg.pool_.used_bytes_ / (total / 100 + 1)));
        if (pg.has_more_ && page < 31) lookAtDisks(xbus, page + 1);
    });
}

void startEverySecond(XBusClient& xbus, const SecondWidgets& w) {
    auto clock_w = w.clock_w; auto net_btn = w.net_btn; auto qp_conn_w = w.qp_conn_w; auto qp_ip_w = w.qp_ip_w;
    auto qp_signal_w = w.qp_signal_w; auto qp_disc_btn = w.qp_disc_btn; auto qs_wifi_switch = w.qs_wifi_switch;
    auto qs_bright_slider = w.qs_bright_slider; auto qs_bright_val = w.qs_bright_val; auto qs_vol_slider = w.qs_vol_slider;
    auto qs_vol_val = w.qs_vol_val; auto vol_btn = w.vol_btn; auto qs_bt_switch = w.qs_bt_switch; auto bt_btn = w.bt_btn;
    auto qs_dark_switch = w.qs_dark_switch; auto update_upd_btn = w.update_upd_btn; auto update_battery = w.update_battery;
    auto update_wl_ui = w.update_wl_ui;
    const auto every_second = [&xbus, clock_w, net_btn, qp_conn_w, qp_ip_w, qp_signal_w, qp_disc_btn, qs_wifi_switch, qs_bright_slider, qs_bright_val,
                               qs_vol_slider, qs_vol_val, vol_btn, qs_bt_switch, bt_btn, qs_dark_switch, update_upd_btn, update_battery, update_wl_ui](uint32_t tick) {
        const auto ask = [&xbus](const char* service, auto op, std::function<void(const XBusMessage&)> then) { xbus.Call(service, static_cast<uint32_t>(op), {}, std::move(then)); };
        const std::time_t now = std::time(nullptr);
        std::tm at{};
        ::localtime_r(&now, &at);
        clock_w->setText(localTime(at, XApplication::hour12() ? "%-I:%M %p" : "%H:%M", kClock, XApplication::hour12()));
        shellSettingsSecond();

        ask("com.freebsdx.Network", NetworkOpcode::GetStatus, [net_btn, qp_conn_w, qp_ip_w, qp_signal_w, qp_disc_btn, qs_wifi_switch](const XBusMessage& r) {
            NetworkStatus n{};
            std::memcpy(&n, r.payload_, sizeof(n));
            const bool wifi = n.is_connected_ && n.current_ssid_[0];
            const std::string name = wifi ? std::string(n.current_ssid_) : tr("Ethernet"), bars = wifi ? signalBars(n.signal_strength_) : ICON_NETWORK;
            // The icon alone: its name is in its tooltip and Quick Settings.
            net_btn->setText(!n.is_connected_ ? ICON_BLOCK : bars.empty() ? (wifi ? ICON_WIFI : ICON_NETWORK) : bars);
                        net_btn->setAccessibilityLabel(!n.is_connected_ ? tr("Not connected") : trf("Connected: {0}", {name}));
            qp_conn_w->setText(n.is_connected_ ? ICON_DOT " " + name : ICON_RING " " + tr("Not connected"));
            qp_ip_w->setText(n.is_connected_ ? n.ip_address_ : "");
            qp_signal_w->setText(wifi && n.signal_strength_ < 0 ? std::format("{}  {} dBm", signalBars(n.signal_strength_), n.signal_strength_) : "");
            qp_disc_btn->setVisibility(wifi);
            qs_wifi_switch->setValue(wifi);
        });
        ask("com.freebsdx.Theme", ThemeOpcode::GetTheme, [qs_dark_switch](const XBusMessage& r) {
            ThemeState s{};
            std::memcpy(&s, r.payload_, sizeof(s));
            g_accent_idx = s.accent_idx_;
            g_shell_dark = s.dark_mode_ != 0;
            qs_dark_switch->setValue(g_shell_dark);
        });
        ask("com.freebsdx.Backlight", BacklightOpcode::GetBrightness, [qs_bright_slider, qs_bright_val](const XBusMessage& r) {
            BacklightState s{};
            std::memcpy(&s, r.payload_, sizeof(s));
            qs_bright_slider->setValue(static_cast<float>(s.level_));
            qs_bright_val->setText(std::format("{}%", s.level_));
        });
        ask("com.freebsdx.Audio", AudioOpcode::GetVolume, [qs_vol_slider, qs_vol_val, vol_btn](const XBusMessage& r) {
            AudioVolumeState s{};
            std::memcpy(&s, r.payload_, sizeof(s));
            qs_vol_slider->setValue(static_cast<float>(s.volume_));
            qs_vol_val->setText(std::format("{}%", s.volume_));
            vol_btn->setText(s.muted_ ? ICON_MUTE : fbx::shared::iconAt(ICON_VOLUME, s.volume_ / 100.0));
        });
        ask("com.freebsdx.Bluetooth", BluetoothOpcode::GetState, [qs_bt_switch, bt_btn](const XBusMessage& r) {
            BluetoothState s{};
            std::memcpy(&s, r.payload_, sizeof(s));
            if (!btJustTapped()) qs_bt_switch->setValue(s.enabled_ != 0);
            bt_btn->setVisibility(s.enabled_ != 0);          // (off: nothing to show)
        });

        if (tick % 30 == 0) {
            ask("com.freebsdx.WakeLock", WakeLockOpcode::GetState, [update_wl_ui](const XBusMessage& r) {
                WakeLockState s{};
                std::memcpy(&s, r.payload_, sizeof(s));
                update_wl_ui(s);
            });
            ask("com.freebsdx.Power", PowerOpcode::GetPowerState, [update_battery](const XBusMessage& r) {
                PowerState s{};
                std::memcpy(&s, r.payload_, sizeof(s));
                (*update_battery)(s);
                onBatteryReading(s);
            });
        }
        // Programs that ended, and how.
        std::vector<Started> crashed, no_memory;
        {
            std::lock_guard<std::mutex> lk(g_child_pids_mtx);
            // Apps exit as children of the launcher, which reports them; login items
            // (started before the sandbox) are our own.
            std::vector<fbx::xshell::sandbox::Exit> gone = fbx::xshell::sandbox::exited();
            int how = 0;
            for (pid_t p; (p = waitpid(-1, &how, WNOHANG)) > 0;) gone.push_back({p, how, false});
            for (const auto& [pid, status, for_memory] : gone) {
                const auto it = g_child_pids.find(pid);
                if (it == g_child_pids.end()) continue;
                const int by = WIFSIGNALED(status) ? WTERMSIG(status) : 0;
                if (by == SIGKILL || by == SIGTERM || by == SIGHUP || by == SIGINT) {
                    // Something ended it, or asked it to end (Task Manager, an app's reset, a tab
                    // that was closed, the system when memory runs out): it didn't crash.
                    if (for_memory) no_memory.push_back(it->second);
                    const std::string what = std::format("App was ended{}: {} (pid {})", for_memory ? ", as memory had run out" : "", it->second.program, pid);
                    if (by == SIGKILL) fbx::event::warn(what);
                    else fbx::event::info(what);
                } else if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
                    crashed.push_back(it->second);
                    fbx::event::warn(std::format("App ended badly: {} (pid {}, {})", it->second.program, pid,
                                                 WIFSIGNALED(status) ? std::string(strsignal(WTERMSIG(status)))
                                                                     : "exit status " + std::to_string(WEXITSTATUS(status))));
                }
                g_child_pids.erase(it);
            }
        }
        // Told with a way back to it, on what it was opened with. (Not Terminal's: that's a script,
        // which would run again.)
        const auto tell = [](const Started& a, const std::string& title, const std::string& message) {
            const std::string name = nameOfApp(a.id);
            const std::string file = a.id == "com.freebsdx.terminal" || a.file.size() >= sizeof(NotificationOpens{}.what_) ? "" : a.file;
            if (name.empty()) return postNotice("System", trf(title, {a.program}), message);
            postNotice("System", trf(title, {name}), message, a.id, file, {{"Open Again", [id = a.id, file] { launchApp(id, file); }}});
        };
        for (const auto& a : crashed) tell(a, "App crashed: {0}", tr("The application exited unexpectedly."));
        for (const auto& a : no_memory)
            tell(a, "{0} was closed", tr("The computer ran out of memory. Closing apps you don't need leaves more for the others."));

        // (Some minutes after signing in, with the network up; and every hour, for the day to pass.)
        static const uint32_t first_look = std::getenv("FBX_LOOK_AFTER") ? static_cast<uint32_t>(std::atoi(std::getenv("FBX_LOOK_AFTER"))) : 180;
        if (tick == first_look || tick % 3600 == 0) lookForUpdates();

        // (Then too: a computer that's on for less than an hour at a time was never told.)
        if (tick == first_look || tick % 3600 == 0) lookAtDisks(xbus, 0);
        if (tick % 3600 == 0) {
            ask("com.freebsdx.Update", UpdateOpcode::CheckForUpdates, [update_upd_btn](const XBusMessage& r) {
                UpdateAvailableState s{};
                std::memcpy(&s, r.payload_, sizeof(s));
                update_upd_btn(s.count_);
            });
        }
    };
    fbx::aside([every_second] {
        auto waiting = std::make_shared<std::atomic<bool>>(false);   // one at a time, if the UI is busy
        for (uint32_t tick = 1;; ++tick) {
            if (g_freeze_for_test.exchange(false))
                XApplication::post([] { std::cerr << "[xshell] Frozen, for a test\n"; for (;;) ::pause(); });
            if (!waiting->exchange(true))
                XApplication::post([every_second, waiting, tick] { waiting->store(false); every_second(tick); });
            std::this_thread::sleep_for(std::chrono::seconds(1));
        }
    });
}
