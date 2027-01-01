#pragma once
// ── xshell panel builders (Phase-2 relocation out of main.cc) ────────────────
// Home of the ShellContext cross-section state (carved out of the enormous
// main()) and the per-panel buildXPanel(ctx) builders that populate it. main.cc
// keeps reference-aliases with the original local names so the far-apart card
// assembly, broadcast dispatcher, and refresh timer are untouched.
//
// NOTE: this is an internal single-application header — it deliberately mirrors
// main.cc's `using namespace` convention so the ShellContext members and the
// builder bodies can name widgets/IPC types unqualified.

#include <map>
#include "xkit/translator.h"
#include "xkit/local_time.h"
#include "xkit/widget.h"
#include "xkit/clipboard.h"
#include "xkit/xbus_client.h"
#include "xshell/app_discovery.h"
#include "shared/protocol.h"
#include "shell_helpers.h"
#include "shell_windows.h"
#include <functional>
#include <memory>
#include <array>
#include <vector>
#include <string>
#include <atomic>
#include <chrono>
#include <mutex>
#include <ctime>
#include <utility>
#include <cstdint>
#include <iterator>
#include <set>
#include "xkit/theme.h"

// The shell is drawn dark in both modes (main() calls keepDark()). Its colours
// are the theme's roles (sdk/xkit/docs/DESIGN.md): given as ThemeRole::X they
// follow the accent as it changes; shellTheme().x is a copy, for the few places
// that choose between a role and a colour of their own.
inline const fbx::xkit::Theme& shellTheme() noexcept {
    return fbx::xkit::ThemeManager::getInstance().theme(/*dark=*/true);
}

using namespace fbx::xkit;
using namespace fbx::xshell;
using namespace fbx::shared;

// Process-global XBus client (defined in main.cc). Panel builders call through it.
extern XBusClient* g_shell_xbus;

// Bluetooth's switch was tapped: for a while the state asked for before it isn't
// shown (an answer on its way put the switch back, and asked for a second tap).
inline std::atomic<int64_t> g_bt_tapped_ms{0};
inline void btTapped() {
    g_bt_tapped_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
[[nodiscard]] inline bool btJustTapped() {
    const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    return now - g_bt_tapped_ms.load() < 2500;
}

// Named clipboard slot count — shared by ShellContext (cs_preview_lbls) and the
// clipboard-slot persistence in main.cc.
inline constexpr int kNumClipSlots = 5;

// ── Promoted file-scope state (Phase-2 globals-promotion) ────────────────────
// These were `static` in main.cc; promoted to external linkage so the relocated
// panel builders in shell_panels.cc can reference them. Definitions remain in
// main.cc (variables + helper bodies); trivial value-types live here so both TUs
// share one definition.
struct KbLayout { const char* code; const char* label; };
inline constexpr KbLayout kLayouts[] = {
    {"us", "US"}, {"fr", "FR"}, {"de", "DE"}, {"es", "ES"}, {"jp", "JP"}
};
inline constexpr int kNumLayouts = static_cast<int>(std::size(kLayouts));
inline constexpr int kPomoWork = 25 * 60;
struct CountdownTimer {
    std::string  label;
    std::time_t  end_at{0};
    bool         active{false};
};
struct PomoLogEntry {
    std::time_t ts;        // Unix timestamp of completion
    int         phase;     // 0=work, 1=short break, 2=long break
    int         duration;  // seconds
};

extern uint32_t g_accent_idx;
extern std::vector<std::pair<std::string,std::string>> g_recent_files;
extern std::array<std::string, kNumClipSlots> g_clip_slots;
extern std::atomic<uint32_t> g_idle_ticks;
extern std::string g_wifi_ssid;
extern bool g_ns_sched_on;
extern int  g_ns_sched_start;
extern int  g_ns_sched_end;
extern int g_theme_preset;
extern bool g_bat_saver;
// Battery Saver on or off as if its switch were pressed (the battery at 10%, or
// plugged in again after that); set by buildBatterySaverPanel.
extern std::function<void(bool)> g_set_bat_saver;
// "3 h 10 min left", "charging, full in 1 h 05 min" (empty: nothing known).
std::string batteryTime(const fbx::shared::PowerState& ps);
// The battery's charge and time, for its tooltip ("Battery 75%, 2 h 10 min left").
std::string batterySays();
// A battery reading: low-battery notices and Battery Saver (shell_every_second.cc).
void onBatteryReading(const fbx::shared::PowerState& ps);
extern int  g_keymap_idx;
extern std::array<uint32_t, 24> g_app_hourly;
extern std::string g_scratch_note;
extern std::vector<PomoLogEntry> g_pomo_log;
extern std::mutex g_pomo_log_mtx;

void saveWpRotate() noexcept;
void saveAppHeatmap() noexcept;
void saveSession() noexcept;
std::string signalBars(int32_t dbm) noexcept;
void launchApp(const std::string& exec_path, const std::string& file_path = "") noexcept;

// Shared cross-section state carved out of the enormous main() so panel builders
// (below) can populate it and the far-apart card assembly, broadcast dispatcher,
// and refresh timer reference it. Grows one panel cluster at a time. main() keeps
// reference-aliases with the original local names, so downstream code — including
// the big broadcast/timer capture lists — is untouched by each extraction.
// ── Shared with the broadcast dispatcher (shell_broadcast.cc) ────────────────
// Defined in main.cc; declared here so the dispatcher can reach them.
// Notifications (shell_notices.cc).
struct NoticeWidgets { std::shared_ptr<Widget> header, none, list, cards; };
NoticeWidgets buildNotices();
void noticeCame(const fbx::shared::NotificationPayload& p);
void noticeGone(uint32_t id);
void noticeHere(const std::string& app, const std::string& title, const std::string& message);   // a card, and in no list
// The same with buttons under it, and longer; pressing one, or the card (as the first one), puts it away.
void noticeAsks(const std::string& app, const std::string& title, const std::string& message, std::vector<std::pair<std::string, std::function<void()>>> buttons);
void loadNotices();
void stickEvent(const fbx::shared::StickEvent& e);                        // a USB stick or a card (shell_sticks.cc)
// One that stays in the list. `opens`, `what`: as openIn, for when it's clicked.
// Those of `app` still in the list are out of date: they go. (Not one put off: that was asked for.)
void clearNoticesOf(const std::string& app);
void postNotice(const std::string& app, const std::string& title, const std::string& message, const std::string& opens = {}, const std::string& what = {},
                std::vector<std::pair<std::string, std::function<void()>>> buttons = {});   // (on its card, while that's there)
void noticesLookedAt(bool open);                                          // the list is on the screen, or not any more
void onNotices(std::function<void(uint32_t unseen, const std::vector<std::string>& apps, const std::set<std::string>& muted)> told);
extern std::function<void()> g_close_notices;                             // the list goes away

// Opens something in an app: in its window if it has one, else the app starts with it. `app`:
// its program or "com.freebsdx.notes"; "file": `what` is a path, for the app that opens it.
void openIn(const std::string& app, const std::string& what);
void openPath(const std::string& path);

// The search window (shell_search.cc).
struct SearchApp { std::string name, exec, id, icon, english; bool mine = false; };   // (english: its name before tr, found by it too; mine: the person installed it)
struct SearchWidgets {
    std::shared_ptr<FlexColumn> window;
    std::shared_ptr<TextInputWidget> input;
    std::function<void()> opened, closed;         // it has just been shown, or hidden
    std::function<void(bool down)> move;          // the other results, with the arrow keys
    std::function<void(std::vector<SearchApp>)> apps;   // those there are now
};
// Super+.: emoji and symbols (shell_emoji.cc).
struct EmojiWidgets {
    std::shared_ptr<FlexColumn> window;
    std::shared_ptr<TextInputWidget> input;
    std::function<void()> opened;                 // it has just been shown
    std::function<void(int dx, int dy)> move;     // the arrow keys
    std::function<void()> tabbed;                 // Tab went on in it: the arrows' mark goes
};
EmojiWidgets buildEmoji();
// The taskbar's icons, with the windows of each, and Alt+Tab (shell_taskbar.cc).
struct TaskbarWidgets {
    std::shared_ptr<Widget> icons, popup, switcher;
    std::shared_ptr<Widget> all;                               // all the windows (three fingers up)
    std::function<void()> frame;                               // before each frame
    std::function<void(const WindowRow&)> sees;
    std::function<void(uint32_t)> switcherAt;                  // Alt+Tab is at this window
    std::function<void()> switcherEnd;
    std::function<void(bool)> allWindows;                      // ShellOpcode::AllWindows
    std::function<bool(const std::string& id)> pinned;
    std::function<void(const std::string& id)> pin;            // or takes it off
    std::function<const std::vector<fbx::xshell::bar::Win>&()> windows;   // the one used last first
    std::shared_ptr<Widget> workspaces;                        // their numbers, once there are several
    std::function<void(uint8_t)> workspaceIs;                  // the one in view
    std::function<void(std::vector<SearchApp>)> apps;          // those there are now
};
// A live picture of a window, where this widget is.
std::shared_ptr<Widget> windowPicture(uint32_t surface_id, float w, float h);

// The Start menu (shell_start.cc). `search`: opens the search window with what was typed.
struct StartWidgets {
    std::shared_ptr<Widget> window;
    std::shared_ptr<TextInputWidget> input;                       // typed letters go there
    std::function<void()> opened;                                 // when it's been shown
    std::function<void(int dx, int dy)> move;                     // an arrow key
    std::function<void()> tabbed;                                 // Tab went on in it: the arrows' mark goes
    std::function<void(std::vector<SearchApp>)> apps;             // those there are now
};
StartWidgets buildStart(std::vector<SearchApp> apps, TaskbarWidgets bar, std::function<void(const std::string&)> search);

// What's set in Settings and done by the shell (shell_settings.cc). `first`: the session has
// only begun, and what was open is opened again.
void keepIcon(const std::string& path);                          // an icon's file, read for drawing it in the sandbox
void shellSettingsApps(std::vector<SearchApp> apps);              // those there are now
void startShellSettings(bool first, std::vector<SearchApp> apps, std::function<void(const std::string& exec, const std::vector<std::string>& files)> open);
void lookForUpdates();                                               // asks for the daily look (every hour)
void updateState(const XBusMessage& m);                              // com.freebsdx.PkgUpdates told
void shellSettingChanged(const XBusMessage& m);                    // com.freebsdx.Configuration told
void shellSettingsWindows(const std::vector<fbx::xshell::bar::Win>& windows);
void shellSettingsSecond();                                        // once a second

// The month and the day's events, in the notifications panel (shell_calendar.cc).
struct CalendarWidgets {
    std::shared_ptr<Widget> all;
    std::function<void()> opened, changed;                        // it's been shown; the events changed
};
CalendarWidgets buildCalendar();

// Quick Settings (shell_quick.cc), of switches and lists that are there already.
struct QuickParts {
    std::shared_ptr<SwitchWidget> wifi, bluetooth, airplane, quiet, night, dark, saver, microphone_off, awake, filter, mono, motion, key_light;
    std::shared_ptr<Widget> brightness, volume, output_name, outputs, media;
    std::shared_ptr<TextWidget> media_title;                      // nothing plays: empty
    std::shared_ptr<Widget> network_says, wifi_password, networks, bluetooth_says, bluetooth_scan, devices;
    std::function<void()> scan;                                   // for networks
    // The taskbar's mobile signal (hidden without a modem), and what its tooltip says:
    // kept up to date by Quick Settings, which hears the modem.
    std::shared_ptr<ButtonWidget> mobile;
    std::shared_ptr<std::string> mobile_says;
};
struct QuickWidgets {
    std::shared_ptr<Widget> window;
    std::function<void()> opened, frame;                          // when it's been shown; before each frame
    std::function<void(const XBusMessage&)> heard;
    // The page it opens on next (0 its tiles, 1 Wi-Fi's networks, 2 Bluetooth, 3 the
    // sound outputs): the taskbar's Wi-Fi and sound icons open it on theirs.
    std::function<void(int)> next;
};
QuickWidgets buildQuick(QuickParts parts);

// The widgets board (#40, shell_widgets.cc): Super+W or the taskbar's weather button.
struct BoardWidgets {
    std::shared_ptr<Widget> window;
    std::shared_ptr<Widget> button;                               // the taskbar's: the weather now
    std::function<void()> opened, frame;                          // when it's been shown; before each frame
    std::function<void(const XBusMessage&)> heard;
    std::function<bool(int dx, int dy)> move;                     // the arrow keys, while it's open
    std::function<bool()> enter, menu;                            // Enter; the Menu key or Shift+F10
    std::function<void(const std::vector<SearchApp>&)> apps;      // those there are now
    std::function<void()> tabbed;                                 // Tab went on in it: the arrows' mark goes
};
BoardWidgets buildBoard(std::vector<SearchApp> apps);

// The whole screen under an open popup, with nothing to see: a press on it puts that away.
class BehindWidget : public Widget {
public:
    // `panels`: beside it in the stack. A click on a plain part of one of them (its margin, a
    // name) comes here too, as nothing there took it: that's no click next to it.
    explicit BehindWidget(std::function<void()> pressed, std::vector<std::shared_ptr<Widget>> panels = {})
        : pressed(std::move(pressed)), panels(std::move(panels)) {}
    [[nodiscard]] std::shared_ptr<Element> createElement() noexcept override;
    std::function<void()> pressed;
    std::vector<std::shared_ptr<Widget>> panels;
};

// Pictures and videos of the screen (shell_capture.cc).
struct CaptureWidgets {
    std::shared_ptr<Widget> area, bar, counting, preview, mark;   // over the screen; `mark` in the taskbar
    std::function<void()> frame;                                  // before each frame
    std::function<bool()> cancel;                                 // Esc: false if there's nothing to
    std::function<void(const ScreenshotResponse&)> taken;
    std::function<void(const ScreenshotRecordingState&)> recording;
};
CaptureWidgets buildCapture(std::function<const std::vector<fbx::xshell::bar::Win>&()> windows);
extern std::function<void(uint32_t part, bool video)> g_capture;  // shows the bar (CaptureWhat::Part)
// `changed`: told the open windows, the one used last first, whenever they change.
// The second screen's taskbar (shell_second_bar.cc): `xshell --second-bar` runs it; the
// shell starts it, and again when Settings turns it on.
int runSecondBar();
void startSecondBar();
void secondBarHeard(const XBusMessage& m);
TaskbarWidgets buildTaskbar(std::vector<SearchApp> apps, std::function<void(const std::vector<fbx::xshell::bar::Win>&)> changed);
// "shell.pinned" (i 0) or "shell.pinned.<i>" changed to `value` (shellSettingChanged).
extern std::function<void(size_t i, const std::string& value)> g_pins_changed;
// Snap layouts and snap assist (#38; shell_snap.cc).
struct SnapWidgets {
    std::shared_ptr<Widget> panel, assist;                     // in the shell's stack
    std::shared_ptr<Widget> keys;                              // visible while they want the keyboard
    std::function<void()> frame;                               // before each frame
    std::function<void(const XBusMessage&)> heard;             // ShellOpcode::SnapPanel / SnapAssist
    std::function<bool(int dx, int dy)> move;                  // arrows, the panel up by Super+Z
    std::function<bool()> enter;
    std::function<bool()> cancel;                              // Esc
};
SnapWidgets buildSnap(std::function<const std::vector<fbx::xshell::bar::Win>&()> windows);

// `pinned`: whether an app is on the taskbar; `pin` puts it there or takes it off.
// The file chooser (shell_file_chooser.cc): what main() and the XBus handler use of it.
struct FileChooserWidgets {
    std::shared_ptr<ContainerWidget> overlay;
    std::shared_ptr<uint32_t>        request_id;
    std::shared_ptr<std::string>     current_path, filter_mime;
    std::shared_ptr<bool>            save_mode;
    std::shared_ptr<TextWidget>      title_w;
    std::shared_ptr<ButtonWidget>    ok_btn, cancel_btn, back_btn;
    std::shared_ptr<TextInputWidget> save_field;
    std::shared_ptr<TextWidget>      sel_w;
    std::shared_ptr<std::string>     selected;
    std::shared_ptr<std::function<void(const std::string&)>> rebuild;
    std::shared_ptr<Widget>          list;     // has the keys as it opens
    std::function<void(bool several)> begin;   // asked anew: nothing marked, and whether any number may be
    std::shared_ptr<TextInputWidget> path_field, find_field;   // where it is; and the filter by name
};
FileChooserWidgets buildFileChooser();
// Quick Note Scratchpad overlay (Super+N) (shell_quick_note.cc): what main() and the XBus handler use of it.
struct QuickNoteWidgets {
    std::shared_ptr<ContainerWidget> overlay;
};
QuickNoteWidgets buildQuickNote();
// Over the whole screen: Ctrl+Alt+Del's menu (show(0)) or "force quit?" (show(1)), shell_secure.cc.
struct SecureWidgets {
    std::shared_ptr<Widget> window;
    std::function<void(int)> show;
};
SecureWidgets buildSecure();
// Before `go` ends the desktop, the open apps are asked to close, as by their close button;
// `anyway` ("Sign Out Anyway") is the button that doesn't wait for them (shell_secure.cc).
std::shared_ptr<Widget> buildLeaving();
void leaveDesktop(const char* anyway, std::function<void()> go);
void restartOrShutDown(bool off);
// Keyboard shortcut help overlay (Super+/) (shell_shortcuts.cc): what main() and the XBus handler use of it.
struct ShortcutsWidgets {
    std::shared_ptr<ContainerWidget> overlay;
};
ShortcutsWidgets buildShortcutsHelp();
// Screen Time "Time's up" card (shell_cards.cc): what main() and the XBus handler use of it.
struct CardWidgets {
    std::shared_ptr<ContainerWidget> times_up;
    std::shared_ptr<ContainerWidget> consent;
};
CardWidgets buildCards();
// Color Picker overlay (Super+P) (shell_color_picker.cc): what main() and the XBus handler use of it.
struct ColorPickerWidgets {
    std::shared_ptr<float> h;
    std::shared_ptr<float> s;
    std::shared_ptr<float> v;
    std::shared_ptr<std::vector<std::array<float, 3>>> recent;
    std::shared_ptr<std::function<void()>> update;
    std::shared_ptr<FlexRow> swatch;
    std::shared_ptr<TextWidget> hex_lbl;
    std::shared_ptr<TextWidget> rgb_lbl;
    std::shared_ptr<TextWidget> h_lbl;
    std::shared_ptr<TextWidget> s_lbl;
    std::shared_ptr<TextWidget> v_lbl;
    std::shared_ptr<FlexRow> recent_row;
    std::shared_ptr<ButtonWidget> copy_hex_btn;
    std::shared_ptr<ButtonWidget> copy_rgb_btn;
    std::shared_ptr<ContainerWidget> overlay;
};
ColorPickerWidgets buildColorPicker();
void wireColorPicker(const ColorPickerWidgets& cpk, XBusClient& xbus);   // once the XBus is up
// Clipboard History Overlay (shell_clipboard.cc): what main() and the XBus handler use of it.
struct ClipboardWidgets {
    std::shared_ptr<std::vector<std::pair<uint32_t, std::string>>> entries;
    std::shared_ptr<std::shared_ptr<Widget>> list_col_ptr;
    std::shared_ptr<ButtonWidget> clear_btn;
    std::shared_ptr<std::string> selected_text;
    std::shared_ptr<TextWidget> xform_status;
    std::shared_ptr<ContainerWidget> overlay;
};
ClipboardWidgets buildClipboardHistory();
// Once a second (shell_every_second.cc): the handles it sets.
struct SecondWidgets {
    std::shared_ptr<TextWidget> clock_w;
    std::shared_ptr<ButtonWidget> net_btn;
    std::shared_ptr<TextWidget> qp_conn_w, qp_ip_w, qp_signal_w;
    std::shared_ptr<ButtonWidget> qp_disc_btn;
    std::shared_ptr<SwitchWidget> qs_wifi_switch;
    std::shared_ptr<SliderWidget> qs_bright_slider;
    std::shared_ptr<TextWidget> qs_bright_val;
    std::shared_ptr<SliderWidget> qs_vol_slider;
    std::shared_ptr<TextWidget> qs_vol_val;
    std::shared_ptr<ButtonWidget> vol_btn;
    std::shared_ptr<SwitchWidget> qs_bt_switch;
    std::shared_ptr<ButtonWidget> bt_btn;
    std::shared_ptr<SwitchWidget> qs_dark_switch;
    std::function<void(uint32_t)> update_upd_btn;
    std::shared_ptr<std::function<void(const PowerState&)>> update_battery;
    std::function<void(const WakeLockState&)> update_wl_ui;
};
void startEverySecond(XBusClient& xbus, const SecondWidgets& w);   // starts its thread
// Quick settings' plain controls (shell_quick_controls.cc).
struct QuickControls {
    std::shared_ptr<SwitchWidget> dnd_switch, dark_switch;
    std::shared_ptr<TextWidget> bright_val;
    std::shared_ptr<SliderWidget> bright_slider;
    std::shared_ptr<TextWidget> vol_val;
    std::shared_ptr<SliderWidget> vol_slider;
    std::shared_ptr<FlexRow> vol_preset_row;
};
QuickControls buildQuickControls();
// The volume and mute last seen (shell_broadcast.cc): Audio's VolumeChanged also comes
// when an output or input comes, goes or is chosen, and shows the volume only when it
// changed. volumeChanged() records it and says whether it did.
void volumeSeen(uint32_t volume, uint32_t muted) noexcept;
bool volumeChanged(uint32_t volume, uint32_t muted) noexcept;

// Once the XBus is up: what each quick setting is now (shell_initial_state.cc).
struct InitialStateHandles {
    std::shared_ptr<std::function<void()>> rebuild_bt_devices;
    std::function<void(const BluetoothState&)> update_bt_ui;
    std::function<void(const NightLightState&)> update_nl_ui;
    std::function<void(const KeyboardBacklightState&)> update_kb_bl_ui;
    std::function<void(const AirplaneModeState&)> update_ap_ui;
    std::shared_ptr<std::function<void()>> rebuild_aout;
    std::function<void(const MicMuteState&)> update_mic_mute_ui;
    std::function<void(const ReduceMotionState&)> update_reduce_motion_ui;
    std::function<void(const WakeLockState&)> update_wl_ui;
    std::function<void(const MonoAudioState&)> update_monoaud_ui;
    std::function<void(const ColorFilterState&)> update_cf_ui;
    std::shared_ptr<SwitchWidget> dnd_switch;
};
void askInitialState(XBusClient& xbus, const InitialStateHandles& h);
extern int g_vol_preset;              // (main.cc) the volume preset chosen, -1 none
void saveVolPreset() noexcept;
struct Started {
    std::string program, id, file;                    // ("texteditor", "com.freebsdx.texteditor", what it was opened with)
};
extern std::mutex g_child_pids_mtx;                   // (main.cc) programs started
extern std::map<pid_t, Started> g_child_pids;
std::string nameOfApp(const std::string& id);         // as it's shown; "": it isn't installed
extern std::atomic<bool> g_freeze_for_test;           // (main.cc) SIGUSR2: freeze, for a test
struct ClipboardLoaders {
    std::shared_ptr<std::function<void()>> rebuild;   // draws the entries there are
    std::shared_ptr<std::function<void()>> reload;    // reads them all again
};
ClipboardLoaders wireClipboardHistory(const ClipboardWidgets& ch, XBusClient& xbus);   // once the XBus is up
void buildVirtualKeyboard(std::shared_ptr<FlexColumn>& vkb_anchor, std::shared_ptr<FlexColumn>& vkb_panel);   // shell_vkb.cc
SearchWidgets buildSearch(std::vector<SearchApp> apps, std::function<bool(const std::string& id)> pinned, std::function<void(const SearchApp&)> pin);
uint32_t timesOpened(const std::string& exec);    // (main.cc counts them)
extern std::vector<std::string> g_recent_queries;
void pushRecentQuery(const std::string& q) noexcept;
void rememberFile(const std::string& path) noexcept;   // one of the recent files

struct WinRule {
    std::string title_match;          // substring matched (case-insensitive) against window title
    bool        maximize{false};
    bool        always_on_top{false};
    int         workspace{-1};        // -1 = don't assign; 0-based workspace index
};
extern bool g_shell_dark;                          // follows the Theme service
extern std::function<void(const AppTimeLimitReached&)> g_show_times_up;
void letGo();   // no button chosen before a card came, or in one that went, is pressed by the next Enter (shell_cards.cc)
extern std::function<void(const AppSandboxConsentRequest&)> g_show_consent;
extern std::function<void(const PrintShow&)> g_show_print;   // shell_print.cc
extern std::function<bool()>                 g_cancel_print; // true if it was open
std::shared_ptr<Widget> buildPrintWindow();                  // sets both
extern std::function<void()>                 g_see_ringing;   // shell_ring.cc: an alarm, perhaps
std::shared_ptr<Widget> buildRingWindow();                   // sets it
void saveRecentFiles() noexcept;

struct ShellContext {
    // Game Mode

    // Wake Lock
    std::shared_ptr<bool>         wl_active;
    std::shared_ptr<uint32_t>     wl_dur_cur;
    std::shared_ptr<std::array<std::shared_ptr<ButtonWidget>, 3>> wl_dur_btns;
    std::shared_ptr<SwitchWidget> wl_switch;
    std::shared_ptr<TextWidget>   wl_status_lbl;
    std::function<void(const WakeLockState&)> update_wl_ui;

    // Battery Saver toggle
    std::shared_ptr<SwitchWidget> bat_saver_switch;
    std::shared_ptr<TextWidget>   bat_saver_lbl;
    std::shared_ptr<FlexRow>      bat_saver_row;

    // Keyboard Backlight
    std::shared_ptr<SwitchWidget> kb_bl_switch;
    std::shared_ptr<TextWidget>   kb_bl_val;
    std::shared_ptr<SliderWidget> kb_bl_slider;
    std::shared_ptr<FlexRow>      kb_bl_row;
    std::function<void(const KeyboardBacklightState&)> update_kb_bl_ui;

    // Updates button (taskbar)
    std::shared_ptr<ButtonWidget> updates_btn;
    std::function<void(uint32_t)> update_upd_btn;

    // Battery indicator (taskbar)
    std::shared_ptr<ButtonWidget> bat_btn;
    std::shared_ptr<std::function<void(const PowerState&)>> update_battery;

    // Notification badge button (taskbar)
    std::shared_ptr<TextWidget>       notif_badge_lbl;
    std::shared_ptr<ContainerWidget>  notif_badge_box;
    std::shared_ptr<ButtonWidget>     notif_tbar_btn;

    // OSD overlay (volume / brightness)
    std::shared_ptr<ContainerWidget>  osd_overlay;
    std::shared_ptr<std::function<void(const std::string&, int)>> show_osd;

    // System tray icon row
    std::shared_ptr<FlexRow>          tray_row;
    std::shared_ptr<std::function<void(uint32_t)>> load_tray;

    // Night Light (compositor colour-temperature control)
    std::shared_ptr<SwitchWidget>     nl_switch;
    std::shared_ptr<TextWidget>       nl_temp_val;
    std::shared_ptr<SliderWidget>     nl_slider;
    std::shared_ptr<SwitchWidget>     nl_sched_switch;
    std::shared_ptr<TextInputWidget>  nl_from_input;
    std::shared_ptr<TextInputWidget>  nl_to_input;
    std::shared_ptr<FlexRow>          nl_hdr_row;
    std::shared_ptr<FlexRow>          nl_slider_row;
    std::shared_ptr<FlexRow>          nl_sched_hdr;
    std::shared_ptr<FlexRow>          nl_sched_times;
    std::function<void(const NightLightState&)> update_nl_ui;

    // Microphone Mute (quick-settings card)
    std::shared_ptr<SwitchWidget>     mic_mute_switch;
    std::shared_ptr<TextWidget>       mic_mute_status;
    std::function<void(const MicMuteState&)> update_mic_mute_ui;

    // Package Updates (paginated Fetcher list) — local PkgFetcher struct stays.

    // Screenshot & Recording: two buttons that show the capture bar.
    CaptureWidgets                    capture;

    // Audio Output sink selector — name label + pills row + rebuild_aout (the
    // per-sink pill buttons are built inside the rebuild).
    std::shared_ptr<TextWidget>       aout_name_lbl;
    std::shared_ptr<FlexColumn>       aout_pills_row;   // (one a line: names are long)
    std::shared_ptr<std::function<void()>> rebuild_aout;

    // Network + Wi-Fi (status widgets + scan list + inline connect panel + paged
    // scan loader). The Wi-Fi connect form widgets stay builder-local (held by
    // wifi_connect_col / captured by do_scan_page).
    std::shared_ptr<TextWidget>       qp_conn_w;
    std::shared_ptr<TextWidget>       qp_ip_w;
    std::shared_ptr<TextWidget>       qp_signal_w;
    std::shared_ptr<TextWidget>       qp_bw_w;
    std::shared_ptr<TextWidget>       net_rx_spark_lbl;
    std::shared_ptr<TextWidget>       net_tx_spark_lbl;
    std::shared_ptr<FlexColumn>       qp_net_list;
    std::shared_ptr<FlexColumn>       wifi_connect_col;
    std::shared_ptr<std::function<void(uint32_t, bool)>> do_scan_page;   // (page, cached_only)
    std::shared_ptr<ButtonWidget>     qp_disc_btn;

    // Bluetooth device panel (device list + scan + adapter on/off).
    std::shared_ptr<FlexColumn>       bt_devices_col;
    std::shared_ptr<TextWidget>       bt_status_lbl;
    std::shared_ptr<std::string>      bt_note;       // of a pairing: the code to type, or why not (stays when the list changes)
    std::shared_ptr<std::function<void()>> rebuild_bt_devices;
    std::shared_ptr<ButtonWidget>     bt_scan_btn;
    std::shared_ptr<TextWidget>       bt_state_lbl;
    std::shared_ptr<ButtonWidget>     bt_enable_btn;
    std::shared_ptr<ButtonWidget>     bt_disable_btn;
    std::shared_ptr<FlexRow>          bt_toggle_row;
    std::function<void(const BluetoothState&)> update_bt_ui;

    // Media playback controls — title/artist/progress labels + playing flag +
    // play button + button row + update_mp_ui; prev/next buttons stay builder-local
    // (held by mp_btn_row).
    std::shared_ptr<TextWidget>       mp_title_lbl;
    std::shared_ptr<TextWidget>       mp_artist_lbl;
    std::shared_ptr<TextWidget>       mp_progress_lbl;
    std::shared_ptr<bool>             mp_playing;
    std::shared_ptr<ButtonWidget>     mp_play_btn;
    std::shared_ptr<FlexRow>          mp_btn_row;
    std::function<void(const MediaPlayerState&)> update_mp_ui;

    // Color Filter — enable switch + 4-way type button row + monochrome switch +
    // intensity slider/label (+ rows) + update_cf_ui. kCfTypeLabels stays a
    // builder-local static.
    std::shared_ptr<SwitchWidget>     cf_switch;
    std::shared_ptr<std::array<std::shared_ptr<ButtonWidget>, 4>> cf_type_btns;
    std::shared_ptr<FlexRow>          cf_type_row;
    std::shared_ptr<SwitchWidget>     cf_mono_switch;
    std::shared_ptr<TextWidget>       cf_intensity_val;
    std::shared_ptr<SliderWidget>     cf_intensity_slider;
    std::shared_ptr<FlexRow>          cf_intensity_row;
    std::function<void(const ColorFilterState&)> update_cf_ui;

    // Airplane Mode (cross-coupled: builder takes qs_wifi_switch + qs_bt_switch by
    // ref) — switch + update_ap_ui escape.
    std::shared_ptr<SwitchWidget>     ap_switch;
    std::function<void(const AirplaneModeState&)> update_ap_ui;

    // Color-theme presets (cross-coupled: builder takes qs_dark_switch by ref) —
    // label array + selected index + apply_tp fn + preset row escape; kPresets
    // stays a builder-local static.
    // ── Handles the broadcast dispatcher (shell_broadcast.cc) reads that no
    // panel builder owns: set in main() where the dispatcher is registered.
    std::shared_ptr<ContainerWidget> ch_overlay;
    std::shared_ptr<Widget> emoji_window;
    std::function<void(int)> secure;                  // SecureWidgets::show
    std::shared_ptr<Widget> start_menu;
    std::function<void()> hide_keyboard;   // the on-screen keyboard put away (a press on the bare desktop)
    QuickWidgets quick;
    BoardWidgets widgets;
    CalendarWidgets calendar;
    std::shared_ptr<std::vector<std::pair<unsigned int, std::string>>> ch_entries;
    std::shared_ptr<std::shared_ptr<Widget>> ch_list_col_ptr;
    std::shared_ptr<std::function<void ()>> rebuild_ch;
    std::shared_ptr<std::function<void ()>> reload_ch;
    std::shared_ptr<ContainerWidget> cp_overlay;
    std::shared_ptr<FlexColumn> search_portal;
    std::shared_ptr<Widget> action_center;
    TaskbarWidgets bar;
    SnapWidgets snap;
    std::vector<fbx::xshell::AppMetadata> apps;
    std::function<void()> apps_changed;            // one was installed or removed
    std::shared_ptr<ButtonWidget> net_btn;
    std::function<void (const ReduceMotionState &)> update_reduce_motion_ui;
    std::shared_ptr<SwitchWidget> qs_wifi_switch;
    std::shared_ptr<SwitchWidget> qs_bt_switch;
    std::shared_ptr<ButtonWidget> bt_btn;
    std::shared_ptr<SwitchWidget> qs_dark_switch;
    std::shared_ptr<ContainerWidget> fc_overlay;
    std::shared_ptr<unsigned int> fc_request_id;
    std::shared_ptr<std::string> fc_current_path;
    std::shared_ptr<std::string> fc_filter_mime;
    std::shared_ptr<bool> fc_save_mode;
    std::shared_ptr<TextWidget> fc_title_w;
    std::shared_ptr<ButtonWidget> fc_ok_btn;
    std::shared_ptr<TextInputWidget> fc_save_field;
    std::shared_ptr<TextWidget> fc_sel_w;
    std::shared_ptr<std::string> fc_selected;
    std::function<void(bool several)> fc_begin;
    std::shared_ptr<std::function<void (const std::string &)>> rebuild_fc;
    std::shared_ptr<ContainerWidget> shortcuts_overlay;
    std::shared_ptr<SwitchWidget> qs_dnd_switch;
    std::shared_ptr<ContainerWidget> notes_overlay;
    std::function<void (const MonoAudioState &)> update_monoaud_ui;
};
// Routes one XBus broadcast to the panels (shell_broadcast.cc).
void dispatchShellBroadcast(ShellContext& ctx, const XBusMessage& msg);


// ── Builder prototypes (definitions relocated to shell_panels.cc) ─────────────
void buildAudioOutputPanel(ShellContext& ctx);
void buildBluetoothDevicePanel(ShellContext& ctx);
void buildMediaPlaybackPanel(ShellContext& ctx);
void buildColorFilterPanel(ShellContext& ctx);
void buildWakeLockPanel(ShellContext& ctx);
void buildKeyboardBacklightPanel(ShellContext& ctx);
void buildBatteryIndicatorPanel(ShellContext& ctx);
void buildNotifBadgePanel(ShellContext& ctx);
void buildOsdOverlayPanel(ShellContext& ctx);
void buildSystemTrayPanel(ShellContext& ctx);
// The first few notes, asked for and handed to `show` (ShellContext::rebuild_notes_mini).
void loadNotesMini(const std::shared_ptr<std::function<void(const std::vector<NoteEntry>&)>>& show);
void buildNightLightPanel(ShellContext& ctx);
void buildMicMutePanel(ShellContext& ctx);
void buildBatterySaverPanel(ShellContext& ctx);
void buildUpdatesButtonPanel(ShellContext& ctx);
void buildNetworkWifiPanel(ShellContext& ctx);
void buildAirplaneModePanel(ShellContext& ctx, const std::shared_ptr<SwitchWidget>& qs_wifi_switch, const std::shared_ptr<SwitchWidget>& qs_bt_switch);
