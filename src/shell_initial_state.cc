// Once the XBus is up, what each quick setting is now (moved out of main()'s XBus connect
// handler as it was).
#include "shell_panels.h"
#include <cstring>

void askInitialState(XBusClient& xbus, const InitialStateHandles& h) {
    auto rebuild_bt_devices = h.rebuild_bt_devices; auto update_bt_ui = h.update_bt_ui; auto update_nl_ui = h.update_nl_ui;
    auto update_kb_bl_ui = h.update_kb_bl_ui; auto update_ap_ui = h.update_ap_ui; auto rebuild_aout = h.rebuild_aout;
    auto update_mic_mute_ui = h.update_mic_mute_ui; auto update_reduce_motion_ui = h.update_reduce_motion_ui;
    auto update_wl_ui = h.update_wl_ui; auto update_monoaud_ui = h.update_monoaud_ui; auto update_cf_ui = h.update_cf_ui;
    // Initial Wi-Fi SSID and BT device list
    xbus.Call("com.freebsdx.Network",
        static_cast<uint32_t>(NetworkOpcode::GetStatus), {},
        [](const XBusMessage& r) {
            NetworkStatus n{};
            std::memcpy(&n, r.payload_, sizeof(n));
            if (n.is_connected_ && n.current_ssid_[0])
                g_wifi_ssid = std::string(n.current_ssid_);
        });
    if (rebuild_bt_devices && *rebuild_bt_devices) (*rebuild_bt_devices)();
    // Initial Bluetooth adapter state
    xbus.Call("com.freebsdx.Bluetooth",
        static_cast<uint32_t>(BluetoothOpcode::GetState), {},
        [update_bt_ui](const XBusMessage& r) {
            BluetoothState st{};
            std::memcpy(&st, r.payload_, sizeof(st));
            update_bt_ui(st);
        });
    // Initial Night Light state
    xbus.Call("com.freebsdx.NightLight",
        static_cast<uint32_t>(NightLightOpcode::GetState), {},
        [update_nl_ui](const XBusMessage& r) {
            NightLightState st{};
            std::memcpy(&st, r.payload_, sizeof(st));
            update_nl_ui(st);
        });
    // Initial keyboard backlight state
    xbus.Call("com.freebsdx.KeyboardBacklight",
        static_cast<uint32_t>(KeyboardBacklightOpcode::GetState), {},
        [update_kb_bl_ui](const XBusMessage& r) {
            KeyboardBacklightState st{};
            std::memcpy(&st, r.payload_, sizeof(st));
            update_kb_bl_ui(st);
        });
    // Initial airplane mode state
    xbus.Call("com.freebsdx.AirplaneMode",
        static_cast<uint32_t>(AirplaneModeOpcode::GetState), {},
        [update_ap_ui](const XBusMessage& r) {
            AirplaneModeState st{};
            std::memcpy(&st, r.payload_, sizeof(st));
            update_ap_ui(st);
        });
    // Initial audio output sink list
    if (rebuild_aout && *rebuild_aout) (*rebuild_aout)();
    // The volume as it is: the pop-up shows changes from it.
    xbus.Call("com.freebsdx.Audio", static_cast<uint32_t>(AudioOpcode::GetVolume), {},
        [](const XBusMessage& r) {
            AudioVolumeState st{};
            std::memcpy(&st, r.payload_, sizeof(st));
            volumeSeen(st.volume_, st.muted_);
        });
    // Initial syslog entries
    // Initial mic mute state
    xbus.Call("com.freebsdx.MicMute",
        static_cast<uint32_t>(MicMuteOpcode::GetState), {},
        [update_mic_mute_ui](const XBusMessage& r) {
            MicMuteState st{};
            std::memcpy(&st, r.payload_, sizeof(st));
            update_mic_mute_ui(st);
        });
    // Initial reduce motion state
    xbus.Call("com.freebsdx.ReduceMotion",
        static_cast<uint32_t>(ReduceMotionOpcode::GetState), {},
        [update_reduce_motion_ui](const XBusMessage& r) {
            ReduceMotionState st{};
            std::memcpy(&st, r.payload_, sizeof(st));
            update_reduce_motion_ui(st);
        });
    // Do Not Disturb, as it was left
    xbus.Call("com.freebsdx.DoNotDisturb",
        static_cast<uint32_t>(DoNotDisturbOpcode::GetState), {},
        [sw = h.dnd_switch](const XBusMessage& r) {
            DoNotDisturbState st{};
            std::memcpy(&st, r.payload_, sizeof(st));
            if (sw) sw->setValue(st.enabled_ != 0);
        });
    // Initial wake lock state
    xbus.Call("com.freebsdx.WakeLock",
        static_cast<uint32_t>(WakeLockOpcode::GetState), {},
        [update_wl_ui](const XBusMessage& r) {
            WakeLockState st{};
            std::memcpy(&st, r.payload_, sizeof(st));
            update_wl_ui(st);
        });
    // Initial mono audio state
    xbus.Call("com.freebsdx.MonoAudio",
        static_cast<uint32_t>(MonoAudioOpcode::GetState), {},
        [update_monoaud_ui](const XBusMessage& r) {
            MonoAudioState st{};
            std::memcpy(&st, r.payload_, sizeof(st));
            update_monoaud_ui(st);
        });
    // Initial color filter state
    xbus.Call("com.freebsdx.ColorFilter",
        static_cast<uint32_t>(ColorFilterOpcode::GetState), {},
        [update_cf_ui](const XBusMessage& r) {
            ColorFilterState st{};
            std::memcpy(&st, r.payload_, sizeof(st));
            update_cf_ui(st);
        });
}
