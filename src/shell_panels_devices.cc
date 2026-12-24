// ── xshell panel builders: devices and power: USB, printing, Bluetooth, audio, input, battery, power ──
// Definitions of buildXPanel(ctx) functions declared in shell_panels.h (see
// there for ShellContext and the `using namespace` rationale). One of six
// files split by area from the former shell_panels.cc so they compile in
// parallel and each compiler process stays small.
#include "shell_panels.h"
#include <map>
#include <format>
#include <cerrno>
#include <cstring>
#include <algorithm>
#include <iterator>
#include <ctime>
#include <thread>
#include "shared/icons.h"
#include "shared/audio_device_icon.h"

// Why a drive couldn't be ejected, by device, until it's tried again: the lists are
// built anew every few seconds.
static std::map<uint32_t, std::string> g_eject_notes;

// Asks for a USB drive to be unmounted and switched off. `addr` is what both list
// services call the device; `done` runs when there's an answer.
static void ejectUsbDrive(uint32_t addr, const std::string& name, std::function<void()> done) {
    if (!g_shell_xbus) return;
    g_eject_notes[addr] = tr("Ejecting\xe2\x80\xa6 don't pull it out yet.");
    UsbEjectRequest req{};
    req.addr_ = addr;
    g_shell_xbus->Call("com.freebsdx.Usb", static_cast<uint32_t>(UsbOpcode::Eject),
        {reinterpret_cast<const uint8_t*>(&req), sizeof(req)},
        [addr, name, done](const XBusMessage& r) {
            UsbEjectResult res{};
            std::memcpy(&res, r.payload_, sizeof(res));
            res.message_[sizeof(res.message_) - 1] = '\0';
            NotificationPayload note{};
            note.timeout_ms_ = 6000;
            std::strncpy(note.app_name_, "USB", sizeof(note.app_name_) - 1);
            if (res.ok_) {
                g_eject_notes.erase(addr);
                std::strncpy(note.title_, tr("You can pull the drive out").c_str(), sizeof(note.title_) - 1);
                std::strncpy(note.message_, name.c_str(), sizeof(note.message_) - 1);
            } else {
                g_eject_notes[addr] = res.message_;
                std::strncpy(note.title_, tr("The drive wasn't ejected").c_str(), sizeof(note.title_) - 1);
                std::strncpy(note.message_, res.message_, sizeof(note.message_) - 1);
            }
            if (g_shell_xbus)
                g_shell_xbus->Call("com.freebsdx.Notification", static_cast<uint32_t>(NotificationOpcode::Post),
                                   {reinterpret_cast<const uint8_t*>(&note), sizeof(note)}, nullptr);
            if (done) done();
        });
    if (done) done();
}

static std::shared_ptr<TextWidget> ejectNote(uint32_t addr) {
    const auto it = g_eject_notes.find(addr);
    if (it == g_eject_notes.end()) return nullptr;
    auto lbl = std::make_shared<TextWidget>(it->second, textSize(TextRole::Caption));
    lbl->setColor(ThemeRole::Warning);
    return lbl;
}

// Audio Output sink selector. A "current sink" name label + a pills row; rebuild_aout
// pages com.freebsdx.Audio ListSinks (as Settings does) and builds one pill button per
// output (the one in use highlighted; clicking makes it Audio's output, then rebuilds).
void buildAudioOutputPanel(ShellContext& ctx) {
    ctx.aout_name_lbl  = std::make_shared<TextWidget>("—", textSize(TextRole::Caption));
    ctx.aout_name_lbl->setColor(ThemeRole::TextSecondary);
    // One a line, as wide as the panel: two names such as "Intel Kaby Lake (HDMI/DP 8ch)"
    // side by side ran past its edge.
    ctx.aout_pills_row = std::make_shared<FlexColumn>(std::vector<std::shared_ptr<Widget>>{});
    ctx.aout_pills_row->setGap(4);
    ctx.aout_pills_row->setCrossAxisAlignment(CrossAxisAlignment::Stretch);

    ctx.rebuild_aout = std::make_shared<std::function<void()>>();
    // Audio's outputs (the list Settings shows: FreeBSD's by what each is, headphones
    // while they play), every page, one an output; one pressed becomes Audio's output.
    *ctx.rebuild_aout = [aout_name_lbl = ctx.aout_name_lbl, aout_pills_row = ctx.aout_pills_row,
                         ra_weak = std::weak_ptr<std::function<void()>>(ctx.rebuild_aout)]() {
        if (!g_shell_xbus) return;
        auto got = std::make_shared<std::vector<AudioDevicePage>>();
        auto fetch = std::make_shared<std::function<void(uint32_t)>>();
        *fetch = [aout_name_lbl, aout_pills_row, ra_weak, got,
                  wf = std::weak_ptr<std::function<void(uint32_t)>>(fetch)](uint32_t page) {
            g_shell_xbus->Call("com.freebsdx.Audio", static_cast<uint32_t>(AudioOpcode::ListSinks),
                {reinterpret_cast<const uint8_t*>(&page), sizeof(page)},
                [aout_name_lbl, aout_pills_row, ra_weak, got, f = wf.lock(), page](const XBusMessage& r) {   // (f: alive while a page is asked for)
                    AudioDevicePage pg{};
                    std::memcpy(&pg, r.payload_, sizeof(pg));
                    if (pg.valid_) got->push_back(pg);
                    if (pg.valid_ && pg.has_more_ && page < 16 && f) { (*f)(page + 1); return; }
                    aout_pills_row->clearChildren();
                    for (const auto& pg : *got) {
                        const AudioDevice& d = pg.device_;
                        const bool on = (d.is_default_ & 1u) != 0;
                        if (on) aout_name_lbl->setText(std::string(d.name_));
                        // What it is (its icon), then its name.
                        auto btn = std::make_shared<ButtonWidget>(
                            std::string(audioDeviceIcon(pg.kind_)) + "  " + d.name_);
                        btn->setFontSize(textSize(TextRole::Caption));
                        btn->setBackgroundColor(on ? ThemeRole::AccentFill : ThemeRole::Surface);
                        btn->onClick([path = std::string(d.path_), ra_weak]() {
                            if (!g_shell_xbus) return;
                            AudioDeviceRequest req{};
                            std::strncpy(req.path_, path.c_str(), sizeof(req.path_) - 1);
                            g_shell_xbus->Call("com.freebsdx.Audio", static_cast<uint32_t>(AudioOpcode::SetDefaultSink),
                                {reinterpret_cast<const uint8_t*>(&req), sizeof(req)},
                                [ra_weak](const XBusMessage&) {
                                    if (auto ra = ra_weak.lock()) if (*ra) (*ra)();
                                });
                        });
                        aout_pills_row->addChild(btn);
                    }
                });
        };
        (*fetch)(0);
    };
}

// Bluetooth device panel. A paired-device list + status label (rebuild_bt_devices
// pages com.freebsdx.Bluetooth ListDevices via a local self-recursive PageFetcher,
// one device/page, each row a name + RSSI + Connect/Disconnect) + a Scan button +
// an adapter on/off toggle (Enable/Disable buttons in bt_toggle_row + state label,
// visibility flipped by update_bt_ui). The PageFetcher stays builder-local.
// Behaviour identical to the former inline block.
void buildBluetoothDevicePanel(ShellContext& ctx) {
    ctx.bt_devices_col    = std::make_shared<FlexColumn>();
    ctx.bt_devices_col->setGap(4);
    ctx.bt_status_lbl     = std::make_shared<TextWidget>("", textSize(TextRole::Caption));
    ctx.bt_status_lbl->setColor(ThemeRole::TextSecondary);

    // Paged device list loader (1 device per page, same weak_ptr pattern as scan)
    ctx.rebuild_bt_devices = std::make_shared<std::function<void()>>();
    *ctx.rebuild_bt_devices = [bt_devices_col = ctx.bt_devices_col, bt_status_lbl = ctx.bt_status_lbl,
                            rbd_weak = std::weak_ptr<std::function<void()>>(ctx.rebuild_bt_devices)]() {
        if (!g_shell_xbus) return;
        bt_devices_col->clearChildren();
        bt_status_lbl->setText(tr("Loading…"));

        // Inner page fetcher declared as shared_ptr so it can self-reference
        struct PageFetcher {
            std::shared_ptr<FlexColumn>   col;
            std::shared_ptr<TextWidget>   status;
            std::function<void(uint32_t)> fetch;
        };
        auto pf = std::make_shared<PageFetcher>();
        pf->col    = bt_devices_col;
        pf->status = bt_status_lbl;
        pf->fetch  = [pf_weak = std::weak_ptr<PageFetcher>(pf)](uint32_t page) mutable {
            if (!g_shell_xbus) return;
            g_shell_xbus->Call("com.freebsdx.Bluetooth",
                static_cast<uint32_t>(BluetoothOpcode::ListDevices),
                {reinterpret_cast<const uint8_t*>(&page), sizeof(page)},
                [pf_weak, page](const XBusMessage& resp) {
                    auto pf = pf_weak.lock();
                    if (!pf) return;
                    BluetoothDevicePage pg{};
                    std::memcpy(&pg, resp.payload_, sizeof(pg));
                    if (page == 0) {
                        pf->col->clearChildren();
                        pf->status->setText("");
                        if (pg.total_ == 0) {
                            auto empty = std::make_shared<TextWidget>(tr("No paired devices"), textSize(TextRole::Caption));
                            empty->setColor(ThemeRole::TextSecondary);
                            pf->col->addChild(empty);
                            return;
                        }
                    }
                    if (pg.count_ > 0) {
                        const auto& dev = pg.devices_[0];
                        std::string name = dev.name_[0]
                            ? std::string(dev.name_)
                            : std::string(dev.addr_.str_);
                        bool connected = dev.connected_ != 0;

                        auto name_lbl = std::make_shared<TextWidget>(name, textSize(TextRole::Body));
                        name_lbl->setColor(connected
                            ? ThemeRole::Success
                            : ThemeRole::Text);

                        std::string addr_s(dev.addr_.str_);
                        auto action_btn = std::make_shared<ButtonWidget>(
                            tr(connected ? "Disconnect" : "Connect"),
                            [addr_s, connected]() {
                                if (!g_shell_xbus) return;
                                BluetoothDeviceRequest req{};
                                std::strncpy(req.addr_.str_, addr_s.c_str(),
                                    sizeof(req.addr_.str_) - 1);
                                auto op = connected
                                    ? BluetoothOpcode::Disconnect
                                    : BluetoothOpcode::Connect;
                                g_shell_xbus->Call("com.freebsdx.Bluetooth",
                                    static_cast<uint32_t>(op),
                                    {reinterpret_cast<const uint8_t*>(&req), sizeof(req)},
                                    nullptr);
                            });
                        action_btn->setFixedSize(80, 26);
                        action_btn->setBackgroundColor(connected
                            ? ThemeRole::DangerFill
                            : ThemeRole::AccentSubtle);

                        auto rssi_lbl = dev.rssi_ > 0
                            ? std::make_shared<TextWidget>(
                                std::format("{}%", dev.rssi_), textSize(TextRole::Caption))
                            : std::make_shared<TextWidget>("", textSize(TextRole::Caption));
                        rssi_lbl->setColor(ThemeRole::TextSecondary);

                        auto row = std::make_shared<FlexRow>(
                            std::vector<std::shared_ptr<Widget>>{
                                name_lbl, rssi_lbl,
                                std::make_shared<Spacer>(1, 1, true),
                                action_btn});
                        row->setGap(6);
                        row->setAlignment(Alignment::Center);
                        pf->col->addChild(row);
                    }
                    if (pg.has_more_) {
                        if (auto p = pf_weak.lock()) p->fetch(page + 1);
                    }
                });
        };
        pf->fetch(0);
    };

    ctx.bt_scan_btn = std::make_shared<ButtonWidget>(ICON_SEARCH " " + tr("Scan"),
        [rebuild_bt_devices = ctx.rebuild_bt_devices]() {
            if (!g_shell_xbus) return;
            g_shell_xbus->Call("com.freebsdx.Bluetooth",
                static_cast<uint32_t>(BluetoothOpcode::Scan), {}, nullptr);
            // Refresh list after a short delay by re-querying after scan starts
            if (rebuild_bt_devices && *rebuild_bt_devices) (*rebuild_bt_devices)();
        });
    ctx.bt_scan_btn->setFixedSize(80, 28);

    // Bluetooth adapter on/off toggle
    ctx.bt_state_lbl = std::make_shared<TextWidget>(tr("Off"), textSize(TextRole::Caption));
    ctx.bt_state_lbl->setColor(ThemeRole::TextSecondary);

    ctx.bt_enable_btn = std::make_shared<ButtonWidget>(tr("Enable"), []() {
        if (!g_shell_xbus) return;
        BluetoothEnableRequest req{};
        req.enabled_ = 1;
        g_shell_xbus->Call("com.freebsdx.Bluetooth",
            static_cast<uint32_t>(BluetoothOpcode::SetEnabled),
            {reinterpret_cast<const uint8_t*>(&req), sizeof(req)}, nullptr);
    });
    ctx.bt_enable_btn->setFixedSize(72, 28);
    ctx.bt_enable_btn->setBackgroundColor(ThemeRole::AccentFill);
    ctx.bt_enable_btn->setColor(ThemeRole::OnAccent);

    ctx.bt_disable_btn = std::make_shared<ButtonWidget>(tr("Disable"), []() {
        if (!g_shell_xbus) return;
        BluetoothEnableRequest req{};
        req.enabled_ = 0;
        g_shell_xbus->Call("com.freebsdx.Bluetooth",
            static_cast<uint32_t>(BluetoothOpcode::SetEnabled),
            {reinterpret_cast<const uint8_t*>(&req), sizeof(req)}, nullptr);
    });
    ctx.bt_disable_btn->setFixedSize(72, 28);
    ctx.bt_disable_btn->setBackgroundColor(ThemeRole::DangerFill);
    ctx.bt_disable_btn->setVisibility(false);

    ctx.bt_toggle_row = std::make_shared<FlexRow>(std::vector<std::shared_ptr<Widget>>{
        ctx.bt_enable_btn, std::make_shared<Spacer>(6, 1), ctx.bt_disable_btn
    });

    ctx.update_bt_ui = [bt_state_lbl = ctx.bt_state_lbl, bt_enable_btn = ctx.bt_enable_btn,
                        bt_disable_btn = ctx.bt_disable_btn,
                        rebuild_bt_devices = ctx.rebuild_bt_devices](const BluetoothState& st) {
        if (st.enabled_) {
            bt_state_lbl->setText(tr("On"));
            bt_state_lbl->setColor(ThemeRole::Success);
            bt_enable_btn->setVisibility(false);
            bt_disable_btn->setVisibility(true);
            if (rebuild_bt_devices && *rebuild_bt_devices) (*rebuild_bt_devices)();
        } else {
            bt_state_lbl->setText(tr("Off"));
            bt_state_lbl->setColor(ThemeRole::TextSecondary);
            bt_enable_btn->setVisibility(true);
            bt_disable_btn->setVisibility(false);
        }
    };
}

// Wake Lock tile: a switch + three duration presets (15m / 1h / ∞) that keep
// the display awake. Buttons highlight the active preset; the updater reflects
// the daemon's remaining time. Pure move out of main().
void buildWakeLockPanel(ShellContext& ctx) {
    constexpr int kWakeLockDurCount = 3;
    static const uint32_t kWakeLockDurSecs[]   = {900, 3600, 0};   // 15m, 1h, ∞
    static const char*    kWakeLockDurLabels[] = {"15m", "1h", "\xe2\x88\x9e"};
    ctx.wl_active     = std::make_shared<bool>(false);
    ctx.wl_dur_cur    = std::make_shared<uint32_t>(0u);
    ctx.wl_dur_btns   = std::make_shared<std::array<std::shared_ptr<ButtonWidget>, kWakeLockDurCount>>();
    ctx.wl_switch     = std::make_shared<SwitchWidget>(false);
    ctx.wl_status_lbl = std::make_shared<TextWidget>("", textSize(TextRole::Caption));
    ctx.wl_status_lbl->setColor(ThemeRole::Warning);

    auto wl_dur_hl = [wl_dur_btns = ctx.wl_dur_btns, wl_dur_cur = ctx.wl_dur_cur,
                      wl_active = ctx.wl_active]() {
        for (int i = 0; i < kWakeLockDurCount; ++i) {
            bool sel = (*wl_dur_cur == static_cast<uint32_t>(i));
            (*wl_dur_btns)[i]->setBackgroundColor(
                (*wl_active && sel) ? ThemeRole::AccentFill
                                    : ThemeRole::Surface);
        }
    };

    for (int i = 0; i < kWakeLockDurCount; ++i) {
        auto btn = std::make_shared<ButtonWidget>(kWakeLockDurLabels[i]);
        btn->setFixedSize(36, 26);
        btn->setBackgroundColor(ThemeRole::Surface);
        btn->onClick([i, wl_active = ctx.wl_active, wl_switch = ctx.wl_switch,
                      wl_dur_cur = ctx.wl_dur_cur, wl_dur_hl,
                      wl_status_lbl = ctx.wl_status_lbl]() {
            *wl_dur_cur = static_cast<uint32_t>(i);
            *wl_active  = true;
            wl_switch->setValue(true);
            wl_dur_hl();
            wl_status_lbl->setText(kWakeLockDurSecs[i] == 0
                                ? tr("Always on")
                : trf("{0} remaining", {tr(kWakeLockDurSecs[i] == 900 ? "15 min" : "1 h")}));
            if (!g_shell_xbus) return;
            WakeLockRequest req{};
            req.active_        = 1u;
            req.duration_secs_ = kWakeLockDurSecs[i];
            g_shell_xbus->Call("com.freebsdx.WakeLock",
                static_cast<uint32_t>(WakeLockOpcode::SetLock),
                {reinterpret_cast<const uint8_t*>(&req), sizeof(req)}, nullptr);
        });
        (*ctx.wl_dur_btns)[i] = btn;
    }
    wl_dur_hl();

    ctx.wl_switch->setOnChanged([wl_active = ctx.wl_active, wl_dur_hl,
                                 wl_status_lbl = ctx.wl_status_lbl](bool on) {
        *wl_active = on;
        wl_dur_hl();
        if (!on) wl_status_lbl->setText("");
        if (!g_shell_xbus) return;
        WakeLockRequest req{};
        req.active_ = on ? 1u : 0u;
        g_shell_xbus->Call("com.freebsdx.WakeLock",
            static_cast<uint32_t>(WakeLockOpcode::SetLock),
            {reinterpret_cast<const uint8_t*>(&req), sizeof(req)}, nullptr);
    });

    ctx.update_wl_ui = [wl_active = ctx.wl_active, wl_switch = ctx.wl_switch, wl_dur_hl,
                        wl_status_lbl = ctx.wl_status_lbl](const WakeLockState& st) {
        *wl_active = st.active_ != 0;
        wl_switch->setValue(*wl_active);
        wl_dur_hl();
        if (!*wl_active) {
            wl_status_lbl->setText("");
            return;
        }
        if (st.remaining_secs_ == 0) {
            wl_status_lbl->setText(tr("Always on"));
        } else {
            uint32_t m = st.remaining_secs_ / 60;
            uint32_t s = st.remaining_secs_ % 60;
            wl_status_lbl->setText(m > 0
                                ? trf("{0} min remaining", {std::to_string(m)})
                : trf("{0} sec remaining", {std::to_string(s)}));
        }
    };
}

void buildKeyboardBacklightPanel(ShellContext& ctx) {
    ctx.kb_bl_switch = std::make_shared<SwitchWidget>(false);
    ctx.kb_bl_switch->setOnChanged([](bool on) {
        if (!g_shell_xbus) return;
        KeyboardBacklightEnableRequest req{};
        req.enabled_ = on ? 1u : 0u;
        g_shell_xbus->Call("com.freebsdx.KeyboardBacklight",
            static_cast<uint32_t>(KeyboardBacklightOpcode::SetEnabled),
            {reinterpret_cast<const uint8_t*>(&req), sizeof(req)}, nullptr);
    });

    ctx.kb_bl_val    = std::make_shared<TextWidget>("100%", textSize(TextRole::Caption));
    ctx.kb_bl_val->setColor(ThemeRole::TextSecondary);
    ctx.kb_bl_slider = std::make_shared<SliderWidget>(100.0f, 0.0f, 100.0f);
    ctx.kb_bl_slider->setOnChanged([kb_bl_val = ctx.kb_bl_val](float v) {
        kb_bl_val->setText(std::format("{}%", static_cast<int>(v)));
        if (!g_shell_xbus) return;
        KeyboardBacklightBrightnessRequest req{};
        req.brightness_ = static_cast<uint32_t>(v);
        g_shell_xbus->Call("com.freebsdx.KeyboardBacklight",
            static_cast<uint32_t>(KeyboardBacklightOpcode::SetBrightness),
            {reinterpret_cast<const uint8_t*>(&req), sizeof(req)}, nullptr);
    });
    ctx.kb_bl_row = std::make_shared<FlexRow>(std::vector<std::shared_ptr<Widget>>{
        std::make_shared<TextWidget>(ICON_KEYBOARD, textSize(TextRole::Subtitle)),
        std::make_shared<Spacer>(6, 1),
        ctx.kb_bl_switch,
        std::make_shared<Spacer>(8, 1),
        ctx.kb_bl_slider,
        std::make_shared<Spacer>(8, 1),
        ctx.kb_bl_val,
    });

    ctx.kb_bl_row->setVisibility(false);   // shown if the keyboard has a light
    ctx.update_kb_bl_ui = [kb_bl_switch = ctx.kb_bl_switch, kb_bl_slider = ctx.kb_bl_slider,
                           kb_bl_row = ctx.kb_bl_row, kb_bl_val = ctx.kb_bl_val](const KeyboardBacklightState& st) {
        kb_bl_row->setVisibility(st.available_ != 0);
        kb_bl_switch->setValue(st.enabled_ != 0);
        float bv = std::clamp(static_cast<float>(st.brightness_), 0.0f, 100.0f);
        kb_bl_slider->setValue(bv);
        kb_bl_val->setText(std::format("{}%", static_cast<int>(bv)));
    };
}

std::string batteryTime(const PowerState& ps) {
    const auto hm = [](uint32_t m) {
                return m >= 60 ? trf("{0} h {1} min", {std::to_string(m / 60), std::format("{:02}", m % 60)}) : trf("{0} min", {std::to_string(m)});
    };
    if (ps.battery_state_ == 1)
        return ps.time_to_full_ != 0xFFFFFFFFu ? trf("charging, full in {0}", {hm(ps.time_to_full_)}) : tr("charging");
    if (ps.battery_state_ == 2) return tr(ps.battery_life_ >= 99 ? "full" : "plugged in, not charging");
    if (ps.critical_) return tr("nearly empty: plug in now");
    if (ps.time_remaining_ != 0xFFFFFFFFu) return trf("{0} left", {hm(ps.time_remaining_)});
    return {};
}

namespace { std::string g_battery_says = "Battery"; }   // (the UI thread's)
std::string batterySays() { return g_battery_says; }

void buildBatteryIndicatorPanel(ShellContext& ctx) {
    // Hidden when battery_state_ == 3 (absent / desktop with no battery).
    // Shows "🔋75%" when discharging, "⚡75%" when charging, "⚡" when full/AC.
    // (a click is wired in main(): it opens Quick Settings)
    ctx.bat_btn = std::make_shared<ButtonWidget>(ICON_BATTERY, nullptr);
    ctx.bat_btn->setFontSize(textSize(TextRole::Body));
    ctx.bat_btn->setPadding(6);
    ctx.bat_btn->setBackgroundColor(kTransparent);
    ctx.bat_btn->setBackgroundColor(kTransparent);
    ctx.bat_btn->setColor(ThemeRole::Text);
    ctx.bat_btn->setVisibility(false); // hidden until GetPowerState confirms battery present

    // Helper shared between connect-time init and broadcast handler
    ctx.update_battery = std::make_shared<std::function<void(const PowerState&)>>();
    *ctx.update_battery = [bat_btn = ctx.bat_btn](const PowerState& ps) {
        if (ps.battery_state_ == 3) {       // absent
            bat_btn->setVisibility(false);
            return;
        }
        bat_btn->setVisibility(true);
        std::string icon;
        if (ps.battery_state_ == 1)         // charging
            icon = ICON_BOLT;
        else if (ps.battery_state_ == 2)    // full / on AC
            icon = ICON_BOLT;
        else                                 // discharging: as full as it is
            icon = fbx::shared::iconAt(ICON_BATTERY, ps.battery_life_ / 100.0);
        bat_btn->setText(std::format("{}{:d}%", icon, ps.battery_life_));
        const std::string when = batteryTime(ps);
        g_battery_says = trf("Battery {0}%", {std::to_string(ps.battery_life_)}) + (when.empty() ? "" : ", " + when);
        // Tint red below 20 %
        if (ps.battery_state_ == 0 && ps.battery_life_ <= 20)
            bat_btn->setColor(ThemeRole::Danger);
        else
            bat_btn->setColor(ThemeRole::Text);
    };
}

// Microphone Mute (quick-settings card). Switch + Live/MUTED status label
// (green↔red); update_mic_mute_ui mirrors a MicMuteState into them. Behaviour
// is identical to the former inline block.
void buildMicMutePanel(ShellContext& ctx) {
    ctx.mic_mute_switch  = std::make_shared<SwitchWidget>(false);
    ctx.mic_mute_status  = std::make_shared<TextWidget>(tr("Live"), textSize(TextRole::Caption));
    ctx.mic_mute_status->setColor(ThemeRole::Success); // green = live
    ctx.mic_mute_switch->setOnChanged([mic_mute_status = ctx.mic_mute_status](bool on) {
        if (!g_shell_xbus) return;
        MicMuteRequest req{};
        req.muted_ = on ? 1u : 0u;
        g_shell_xbus->Call("com.freebsdx.MicMute",
            static_cast<uint32_t>(MicMuteOpcode::SetMuted),
            {reinterpret_cast<const uint8_t*>(&req), sizeof(req)}, nullptr);
        mic_mute_status->setText(tr(on ? "MUTED" : "Live"));
        mic_mute_status->setColor(on
            ? shellTheme().danger   // red = muted
            : shellTheme().success); // green = live
    });
    ctx.update_mic_mute_ui = [mic_mute_switch = ctx.mic_mute_switch, mic_mute_status = ctx.mic_mute_status](const MicMuteState& st) {
        bool muted = st.muted_ != 0;
        mic_mute_switch->setValue(muted);
        mic_mute_status->setText(tr(muted ? "MUTED" : "Live"));
        mic_mute_status->setColor(muted
            ? ThemeRole::Danger
            : ThemeRole::Success);
    };
}

namespace { uint32_t g_bat_saver_prev_bright = 100; }   // (the UI thread's)

std::function<void(bool)> g_set_bat_saver;

void buildBatterySaverPanel(ShellContext& ctx) {
    ctx.bat_saver_switch = std::make_shared<SwitchWidget>(false);
    ctx.bat_saver_lbl    = std::make_shared<TextWidget>(tr("Battery Saver"), textSize(TextRole::Body));
    ctx.bat_saver_lbl->setColor(ThemeRole::Text);
    ctx.bat_saver_switch->setOnChanged([bat_saver_lbl = ctx.bat_saver_lbl](bool on) {
        g_bat_saver = on;
        bat_saver_lbl->setColor(on ? ThemeRole::Warning
                                   : ThemeRole::Text);
        if (!g_shell_xbus) return;
        if (on) {
            // Engage: record current state, apply saver settings
            g_bat_saver_prev_lock = g_idle_lock_secs.load();
            // Dimmer: 30%, if it's brighter (what it was is put back after).
            g_shell_xbus->Call("com.freebsdx.Backlight", static_cast<uint32_t>(BacklightOpcode::GetBrightness), {}, [](const XBusMessage& r) {
                BacklightState now{};
                std::memcpy(&now, r.payload_, sizeof(now));
                g_bat_saver_prev_bright = now.level_;
                if (now.level_ <= 30u || !g_shell_xbus) return;
                BacklightState br{};
                br.level_ = 30u;
                g_shell_xbus->Call("com.freebsdx.Backlight", static_cast<uint32_t>(BacklightOpcode::SetBrightness),
                                   {reinterpret_cast<const uint8_t*>(&br), sizeof(br)}, nullptr);
            });
            // Set lock timeout to 60s
            g_idle_lock_secs.store(60);
            LockTimeoutRequest lr{}; lr.seconds_ = 60u;
            g_shell_xbus->Call("com.freebsdx.Lock",
                static_cast<uint32_t>(LockOpcode::SetTimeout),
                {reinterpret_cast<const uint8_t*>(&lr), sizeof(lr)}, nullptr);
            // Switch to PowerSaver profile
            PowerProfileRequest pr{};
            pr.profile_ = static_cast<uint32_t>(PowerProfileLevel::PowerSaver);
            g_shell_xbus->Call("com.freebsdx.PowerProfile",
                static_cast<uint32_t>(PowerProfileOpcode::SetProfile),
                {reinterpret_cast<const uint8_t*>(&pr), sizeof(pr)}, nullptr);
        } else {
            // Disengage: restore previous lock timeout
            g_idle_lock_secs.store(g_bat_saver_prev_lock);
            LockTimeoutRequest lr{}; lr.seconds_ = g_bat_saver_prev_lock;
            g_shell_xbus->Call("com.freebsdx.Lock",
                static_cast<uint32_t>(LockOpcode::SetTimeout),
                {reinterpret_cast<const uint8_t*>(&lr), sizeof(lr)}, nullptr);
            // Restore Balanced profile
            PowerProfileRequest pr{};
            pr.profile_ = static_cast<uint32_t>(PowerProfileLevel::Balanced);
            g_shell_xbus->Call("com.freebsdx.PowerProfile",
                static_cast<uint32_t>(PowerProfileOpcode::SetProfile),
                {reinterpret_cast<const uint8_t*>(&pr), sizeof(pr)}, nullptr);
            // The brightness it had, if it was dimmed
            if (g_bat_saver_prev_bright <= 30u) return;
            BacklightState br{};
            br.level_ = g_bat_saver_prev_bright;
            g_shell_xbus->Call("com.freebsdx.Backlight",
                static_cast<uint32_t>(BacklightOpcode::SetBrightness),
                {reinterpret_cast<const uint8_t*>(&br), sizeof(br)}, nullptr);
        }
    });
    ctx.bat_saver_row = std::make_shared<FlexRow>(std::vector<std::shared_ptr<Widget>>{
        std::make_shared<TextWidget>(ICON_BATTERY, textSize(TextRole::Subtitle)),
        std::make_shared<Spacer>(8, 1),
        ctx.bat_saver_lbl,
        std::make_shared<Spacer>(1, 1, true),
        ctx.bat_saver_switch
    });
    g_set_bat_saver = [sw = std::weak_ptr<SwitchWidget>(ctx.bat_saver_switch)](bool on) {
        const auto s = sw.lock();
        if (!s || s->value() == on) return;
        s->setValue(on);
        if (s->onChanged()) s->onChanged()(on);
    };
}
