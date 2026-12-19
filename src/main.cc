#include "xkit/toast.h"
#include "xkit/text_call.h"
#include "shared/personal_data.h"
#include "xkit/widget.h"
#include "xkit/animation.h"
#include "xkit/application.h"
#include "xrender/image_decoder.h"
#include "xkit/sign_in.h"
#include "xkit/audio_player.h"
#include "xkit/clipboard.h"
#include "xshell/app_discovery.h"
#include "xrender/font_manager.h"
#include "shared/logger.h"
#include "shared/user_env.h"
#include "xshell/shell_sandbox.h"
#include "shared/autostart.h"
#include "shell_helpers.h"
#include "shell_panels.h"   // ShellContext + buildXPanel() builders (Phase 2)
#include <functional>
#include <iostream>
#include <vector>
#include <set>
#include <array>
#include <fstream>
#include <sstream>
#include <algorithm>
#include <csignal>
#include <unistd.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <thread>
#include <chrono>
#include <ctime>
#include <format>
#include <cstring>
#include <filesystem>
#include <future>
#include <atomic>
#include <cctype>
#include <cmath>
#include <map>
#include <mutex>
#include <sys/sysctl.h>
#include "shared/icons.h"

extern "C" char** environ;  // POSIX doesn't guarantee a header declares it

using namespace fbx::xkit;
using namespace fbx::xshell;
using namespace fbx::shared;

XBusClient* g_shell_xbus = nullptr;  // non-static: shared with shell_panels.cc (declared extern in shell_panels.h)

// Do Not Disturb — checked before showing notification cards
bool g_dnd = false;
bool g_shell_dark = true;   // follows the Theme service (startup query + ThemeChanged)

// Current theme state — kept in sync with ThemeService so toggles don't clobber accent
uint32_t g_accent_idx = 0;

// Recent files — prepended on each file launch, max 20 entries {display_name, full_path}
// The shell's state files live in its own folder, reached through a handle
// (it is sandboxed: shell_sandbox.h). StateIn/StateOut read and write one
// whole, as the ifstream/ofstream they replace did.
struct StateIn : std::istringstream {
    explicit StateIn(std::string_view name) : std::istringstream(fbx::xshell::sandbox::readState(name)) {}
    bool is_open() const { return !str().empty(); }
};
struct StateOut : std::ostringstream {
    explicit StateOut(std::string_view name) : name_(name) {}
    ~StateOut() override { (void)fbx::xshell::sandbox::writeState(name_, str()); }
    bool is_open() const { return true; }
    std::string name_;
};

std::vector<std::pair<std::string,std::string>> g_recent_files;

static void loadRecentFiles() noexcept {
    StateIn f("recent-files");
    if (!f.is_open()) return;
    g_recent_files.clear();
    std::string line;
    while (std::getline(f, line) && g_recent_files.size() < 20) {
        auto sep = line.find('|');
        if (sep == std::string::npos || sep == 0) continue;
        g_recent_files.emplace_back(line.substr(0, sep), line.substr(sep + 1));
    }
}
void saveRecentFiles() noexcept {
    StateOut f("recent-files");
    if (!f.is_open()) return;
    for (const auto& [name, path] : g_recent_files)
        f << name << '|' << path << '\n';
}

void rememberFile(const std::string& path) noexcept {
    std::erase_if(g_recent_files, [&](const auto& e) { return e.second == path; });
    g_recent_files.insert(g_recent_files.begin(), {path.substr(path.rfind('/') + 1), path});
    if (g_recent_files.size() > 20) g_recent_files.resize(20);
    saveRecentFiles();
}

// Named clipboard slots (A–E) — 5 persistent text slots
// kNumClipSlots now lives in shell_panels.h (inline constexpr, shared with ShellContext)
std::array<std::string, kNumClipSlots> g_clip_slots;

// Recent search queries — saved/loaded to disk, max 10 entries
std::vector<std::string> g_recent_queries;

static void loadRecentQueries() noexcept {
    StateIn f("recent-queries");
    if (!f.is_open()) return;
    g_recent_queries.clear();
    std::string line;
    while (std::getline(f, line) && g_recent_queries.size() < 10)
        if (!line.empty()) g_recent_queries.push_back(line);
}
static void saveRecentQueries() noexcept {
    StateOut f("recent-queries");
    if (!f.is_open()) return;
    for (const auto& q : g_recent_queries) f << q << '\n';
}
void pushRecentQuery(const std::string& q) noexcept {
    if (q.empty()) return;
    g_recent_queries.erase(
        std::remove(g_recent_queries.begin(), g_recent_queries.end(), q),
        g_recent_queries.end());
    g_recent_queries.insert(g_recent_queries.begin(), q);
    if (g_recent_queries.size() > 10) g_recent_queries.resize(10);
    saveRecentQueries();
}

// Last warned battery percentage — avoids repeat notifications at same threshold
static std::atomic<int> g_last_batt_warned{100};

// Idle auto-lock — seconds since last user input; lock when >= g_idle_lock_secs
std::atomic<uint32_t> g_idle_ticks{0};
std::atomic<uint32_t> g_idle_lock_secs{300}; // 0 = never; default 5 min

// Current workspace index — updated on WorkspaceChanged broadcasts
int g_current_ws = 0;

// Current connected Wi-Fi SSID — updated on NetworkChanged / GetStatus; used to
// highlight the active network in the scan list.
std::string g_wifi_ssid;

// ── DND Schedule ─────────────────────────────────────────────────────────────
bool g_dnd_sched_on    = false;
int  g_dnd_sched_start = 22; // hour to begin DND (default 10 PM)
int  g_dnd_sched_end   = 7;  // hour to end DND   (default  7 AM)

// ── Night Shift Schedule ──────────────────────────────────────────────────────
bool g_ns_sched_on       = false;
int  g_ns_sched_start    = 20; // hour to enable  (default 8 PM)
int  g_ns_sched_end      =  7; // hour to disable (default 7 AM)

// ── App child-process crash tracking ─────────────────────────────────────────
static std::mutex               g_child_pids_mtx;
static std::map<pid_t, std::string> g_child_pids; // pid → display name (capped at 64)

// ── Screen Time "Time's up" card ──────────────────────────────────────────────
// Set once the card is built; the AppTimeLimit LimitReached broadcast shows it.
std::function<void(const AppTimeLimitReached&)> g_show_times_up;

// ── First-use permission card ─────────────────────────────────────────────────
// Set once the card is built; the AppSandbox ConsentRequested broadcast shows it.
std::function<void(const AppSandboxConsentRequest&)> g_show_consent;

// ── Startup apps ──────────────────────────────────────────────────────────────
static std::set<std::string> g_startup_apps; // app identifiers to auto-launch at login

// ── Disk space alerts ─────────────────────────────────────────────────────────
// Tracks ZFS pool names currently above 90% usage so we don't repeat the warn
static std::set<std::string> g_warned_disks;

// ── Color theme presets ───────────────────────────────────────────────────────
int g_theme_preset = -1; // -1 = custom; 0-4 = one of kPresets[]

// ── Calendar event reminders ─────────────────────────────────────────────────

// ── Screen time tracking ──────────────────────────────────────────────────────
static std::mutex g_usage_mtx;
static std::map<pid_t, std::time_t>    g_child_launch_times; // pid → launch wall-clock
static std::map<std::string, uint32_t> g_app_usage_secs;     // name → total seconds today

// ── DND missed-notification digest ───────────────────────────────────────────
std::atomic<uint32_t>           g_dnd_suppressed_count{0};
std::mutex                      g_dnd_digest_mtx;
std::map<std::string, uint32_t> g_dnd_suppressed_apps; // app → suppressed count

// parseTimerInput, fmtCountdown — defined in shell_helpers.h

// ── Volume preset ────────────────────────────────────────────────────────────
static int g_vol_preset = -1; // index into {25,50,75,100}; -1 = none active
static void saveVolPreset() noexcept {
    StateOut f("vol-preset");
    if (f) f << g_vol_preset << '\n';
}

// ── Battery saver mode ───────────────────────────────────────────────────────
bool     g_bat_saver           = false;
uint32_t g_bat_saver_prev_lock = 300;  // lock timeout before saver engaged

// ── Keyboard layout switcher ──────────────────────────────────────────────────

int  g_keymap_idx = 0;

// ── App usage heatmap ─────────────────────────────────────────────────────────
std::array<uint32_t, 24> g_app_hourly{};
static std::function<void()>    g_heat_update_fn; // wired to UI label after construction
void saveAppHeatmap() noexcept {
    StateOut f("app-heatmap");
    if (!f) return;
    for (int i = 0; i < 24; ++i) f << g_app_hourly[i] << (i < 23 ? ' ' : '\n');
}
// How often each app was opened: those used most come first in the search.
static std::map<std::string, uint32_t> g_app_uses;
static std::string appKey(const std::string& exec) { return exec.substr(exec.rfind('/') + 1); }
uint32_t timesOpened(const std::string& exec) {
    const auto it = g_app_uses.find(appKey(exec));
    return it == g_app_uses.end() ? 0 : it->second;
}
static void loadAppUses() noexcept {
    StateIn f("app-uses");
    std::string name;
    uint32_t n = 0;
    while (g_app_uses.size() < 500 && f >> n && std::getline(f >> std::ws, name)) g_app_uses[name] = n;
}
static void recordAppLaunch(const std::string& exec) noexcept {
    uint32_t& uses = g_app_uses[appKey(exec)];
    // (What was used long ago fades, as the others are used.)
    if (++uses > 1000) for (auto& [_, n] : g_app_uses) n /= 2;
    {
        StateOut f("app-uses");
        for (const auto& [name, n] : g_app_uses) f << n << ' ' << name << '\n';
    }
    std::time_t t = std::time(nullptr);
    struct tm lt{};
    localtime_r(&t, &lt);
    ++g_app_hourly[static_cast<size_t>(lt.tm_hour)];
    saveAppHeatmap();
    if (g_heat_update_fn) g_heat_update_fn();
}

// parseCalInput — defined in shell_helpers.h

// ── Notification snooze ───────────────────────────────────────────────────────

// ── Quick notes scratch pad ───────────────────────────────────────────────────
std::string g_scratch_note;

// ── Pomodoro session log ───────────────────────────────────────────────────────

std::vector<PomoLogEntry> g_pomo_log;
std::mutex                g_pomo_log_mtx;

// Signal bars from dBm: ≥ -50 = full, -50..-65 = good, -65..-80 = medium, < -80 = weak
std::string signalBars(int32_t dbm) noexcept {
    if (dbm >= 0) return "";   // unknown
    if (dbm > -50) return ICON_WIFI;
    if (dbm > -65) return ICON_WIFI_3;
    if (dbm > -80) return ICON_WIFI_2;
    return ICON_SPARK_1;
}

// Bundle executable → manifest identifier, filled at app discovery. Passed to
// the app as XAPP_ID so it announces itself to the compositor (per-app
// permissions are keyed by it).
static std::map<std::string, std::string> g_app_ids;

using fbx::xshell::sandbox::childEnv;   // (shell_sandbox.cc)

// fork + execve `args` with childEnv(). argv/envp are built before fork: the
// child of a threaded process may only call async-signal-safe functions, so no
// setenv/malloc after fork. Returns the pid, or -1.
static pid_t spawnChild(std::vector<std::string> args,
                        const std::vector<std::string>& session_extra = {}) {
    std::vector<std::string> env_strs = childEnv(session_extra);
    std::vector<char*> envp, argv;
    for (auto& e : env_strs) envp.push_back(e.data());
    envp.push_back(nullptr);
    for (auto& a : args) argv.push_back(a.data());
    argv.push_back(nullptr);

    pid_t pid = fork();
    if (pid == 0) {
        // Close every FD above stderr so the child starts with a clean table.
        // The app will open its own XBus socket and Vulkan device from scratch.
        closefrom(STDERR_FILENO + 1);
        execve(argv[0], argv.data(), envp.data());
        static const char kMsg[] = "[xshell] execve failed\n";
        (void)!write(STDERR_FILENO, kMsg, sizeof(kMsg) - 1);
        _exit(1);
    }
    return pid;
}

void launchApp(const std::string& exec_or_id,
                      const std::string& file_path) noexcept {
    // Callers that open a file pass the MIME handler's app identifier
    // ("com.freebsdx.imageviewer"), not an executable path: resolve it to the
    // bundle's binary (identifiers never contain '/'). Without this,
    // opening files from search / recent files / screenshots never worked.
    std::string exec_path = exec_or_id;
    if (exec_path.find('/') == std::string::npos) {
        for (const auto& [path, id] : g_app_ids)
            if (id == exec_path) { exec_path = path; break; }
        if (exec_path.find('/') == std::string::npos) {
            LOG_WARN("Launching: no installed app '{}'", exec_or_id);
            return;
        }
    }
    LOG_INFO("Launching: {}{}", exec_path, file_path.empty() ? "" : " --open " + file_path);
    recordAppLaunch(exec_path);
    // The launcher starts it (and sets its XAPP_ID): the shell is sandboxed
    // and can't run programs itself (shell_sandbox.h).
    if (XBusClient::noteRequest("launch " + std::filesystem::path(exec_path).filename().string())) return;   // (a test)
    pid_t pid = fbx::xshell::sandbox::launch(exec_path, file_path);
    if (pid <= 0) LOG_WARN("Launching {}: the launcher refused or failed", exec_path);
    if (pid > 0) {
        // Parent: track child for crash detection (cap at 64 to avoid unbounded growth)
        std::string display = std::filesystem::path(exec_path).filename().string();
        std::lock_guard<std::mutex> lk(g_child_pids_mtx);
        if (g_child_pids.size() < 64) {
            g_child_pids.emplace(pid, std::move(display));
            g_child_launch_times.emplace(pid, std::time(nullptr));
        }
    }
}

// Launch the user's enabled XDG autostart entries (~/.config/autostart, managed
// by Settings → Startup Items) once per compositor session: a marker newer
// than the compositor's socket means this session already ran them, so an
// xshell restart doesn't launch everything twice. Not tracked for crash
// notifications — autostart helpers often exit on purpose.
static std::set<std::string> g_autostarted;         // the apps of it
// false: it was done already, and the shell has only been started again.
static bool runAutostart() {
    const char* home = std::getenv("HOME");
    if (!home) return false;
    const char* bus = std::getenv("XBUS_SOCKET");
    std::string marker = std::string("/tmp/freebsdx-autostart.") + std::to_string(getuid()) + "." +
                         std::to_string(std::hash<std::string>{}(bus && *bus ? bus : "/tmp/freebsdx.sock") & 0xffffffu);
    struct stat sock_st{}, mark_st{};
    const char* xbus = std::getenv("XBUS_SOCKET");
    if (::stat(xbus && *xbus ? xbus : "/tmp/freebsdx.sock", &sock_st) == 0 && ::lstat(marker.c_str(), &mark_st) == 0 &&
        S_ISREG(mark_st.st_mode) && mark_st.st_uid == getuid() &&
        mark_st.st_mtime >= sock_st.st_mtime) {
        LOG_INFO("Autostart: already ran this session");
        return false;
    }
    int fd = ::open(marker.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd >= 0) { ::futimens(fd, nullptr); ::close(fd); }

    std::error_code ec;
    std::vector<std::filesystem::path> files;
    for (const auto& de : std::filesystem::directory_iterator(fbx::shared::autostart::dirPath(home), ec))
        if (fbx::shared::autostart::isEntryFile(de.path().filename().string()) && de.is_regular_file(ec))
            files.push_back(de.path());
    std::sort(files.begin(), files.end());
    for (const auto& path : files) {
        std::ifstream f(path);
        std::stringstream body;
        body << f.rdbuf();
        fbx::shared::autostart::Entry e;
        if (!fbx::shared::autostart::parse(body.str(), e) || !fbx::shared::autostart::shouldLaunch(e))
            continue;
        // A bundle app (Settings → Login Items): launch it like the Launchpad
        // does, so it gets its current binary and its XAPP_ID.
        if (!e.app_id.empty()) {
            auto it = std::find_if(g_app_ids.begin(), g_app_ids.end(),
                                   [&](const auto& kv) { return kv.second == e.app_id; });
            if (it != g_app_ids.end()) {
                LOG_INFO("Autostart: {} (app {})", e.name, e.app_id);
                launchApp(it->first);
                g_autostarted.insert(e.app_id);
                continue;
            }
            LOG_WARN("Autostart: app {} isn't installed; trying its Exec", e.app_id);
        }
        std::string cmd = fbx::shared::autostart::commandLine(e.exec);
        if (cmd.empty()) continue;
        LOG_INFO("Autostart: {} ({})", e.name.empty() ? path.filename().string() : e.name, cmd);
        spawnChild({"/bin/sh", "-c", cmd});
    }
    return true;
}


// (NotifEntry: shell_panels.h)

// ── Shell context (main() decomposition) ─────────────────────────────────────

// ── Data-driven "switch tile" (main() decomposition — prototype) ─────────────
// A large family of quick-settings tiles share one exact shape: a SwitchWidget
// bound to a service's SetState (payload = a Request with a uint32 enabled_), a
// transient "Saved ✓" status label, a detail line derived from the broadcast
// State, and an update_X_ui(State) the dispatcher calls. Capture that shape once
// so each tile is a few lines (State/Request types, service, opcode, detail
// formatter) instead of the ~22-line inline block. Type-safe: State/Request are
// template params, so the returned updater keeps the exact typed signature the
// existing dispatcher calls — downstream code is untouched (alias trick, as with
// the panel builders).
template <class State>
struct SwitchTileHandles {
    std::shared_ptr<SwitchWidget>     sw;
    std::shared_ptr<TextWidget>       detail_lbl;
    std::shared_ptr<TextWidget>       status_lbl;
    std::function<void(const State&)> update;
};

// The other large tile family: a "state-label toggle" — a SwitchWidget plus one
// status label that shows on/off text (and on/off colours) reflecting the live
// state, with NO transient "Saved ✓" (the Call passes a null callback). Both the
// onChanged handler and the update_X_ui share the same text/colour logic. The
// single uint32 request field is addressed by pointer-to-member so this covers
// both `enabled_`-style and differently-named fields (e.g. ScrollDir's natural_).
// Pass equal on/off colours for tiles that only change the text.
template <class State>
struct ToggleTileHandles {
    std::shared_ptr<SwitchWidget>     sw;
    std::shared_ptr<TextWidget>       status_lbl;
    std::function<void(const State&)> update;
};

template <class State, class Request>
static ToggleTileHandles<State>
buildToggleTile(const char* service, uint32_t set_opcode, bool initial,
                uint32_t Request::* field, std::function<bool(const State&)> get,
                const char* on_text, Color on_color,
                const char* off_text, Color off_color) {
    ToggleTileHandles<State> h;
    h.sw = std::make_shared<SwitchWidget>(initial);
    h.status_lbl = std::make_shared<TextWidget>(initial ? on_text : off_text, 11.0f);
    h.status_lbl->setColor(initial ? on_color : off_color);

    auto status_lbl = h.status_lbl;
    auto apply = [status_lbl, on_text, on_color, off_text, off_color](bool on) {
        status_lbl->setText(on ? on_text : off_text);
        status_lbl->setColor(on ? on_color : off_color);
    };

    std::string svc = service;
    h.sw->setOnChanged([apply, svc, set_opcode, field](bool on) {
        apply(on);
        if (!g_shell_xbus) return;
        Request req{};
        req.*field = on ? 1u : 0u;
        g_shell_xbus->Call(svc.c_str(), set_opcode,
            {reinterpret_cast<const uint8_t*>(&req), sizeof(req)}, nullptr);
    });

    auto sw = h.sw;
    h.update = [sw, apply, get](const State& st) {
        bool on = get(st);
        sw->setValue(on);
        apply(on);
    };
    return h;
}

// The compound "switch + slider" family: a SwitchWidget plus one SliderWidget
// driving a Request with TWO uint32 fields (enabled_ + a value, both addressed
// by pointer-to-member so oddly-named fields work), a value label formatted from
// the slider position, a transient "Saved ✓" status, and — for tiles that show
// one — an info line derived from State. Both controls funnel through one send().
// This is buildSwitchTile's shape with an extra-controls hook: the slider + its
// value formatter + an optional info formatter. Pass info_fmt = nullptr for tiles
// with no info line (e.g. Mono Audio, Stage Manager) — then info_lbl stays null.
template <class State>
struct SliderTileHandles {
    std::shared_ptr<SwitchWidget>     sw;
    std::shared_ptr<SliderWidget>     slider;
    std::shared_ptr<TextWidget>       value_lbl;
    std::shared_ptr<TextWidget>       status_lbl;
    std::shared_ptr<TextWidget>       info_lbl;   // null when info_fmt == nullptr
    std::function<void(const State&)> update;
};

template <class State, class Request>
static SliderTileHandles<State>
buildSliderTile(const char* service, uint32_t set_opcode, bool initial_on,
                uint32_t Request::* en_field, uint32_t Request::* val_field,
                float smin, float smax, float sinit,
                std::function<std::string(uint32_t)> value_fmt,
                std::function<bool(const State&)> get_on,
                std::function<uint32_t(const State&)> get_val,
                std::function<std::string(const State&)> info_fmt) {
    SliderTileHandles<State> h;
    h.sw = std::make_shared<SwitchWidget>(initial_on);
    h.slider = std::make_shared<SliderWidget>(sinit, smin, smax);
    h.slider->setFixedSize(140, 18);
    h.value_lbl = std::make_shared<TextWidget>(value_fmt(static_cast<uint32_t>(sinit)), 11.0f);
    h.value_lbl->setColor(ThemeRole::TextSecondary);
    h.status_lbl = std::make_shared<TextWidget>("", 10.0f);
    h.status_lbl->setColor(ThemeRole::Success);
    if (info_fmt) {
        h.info_lbl = std::make_shared<TextWidget>("", 10.0f);
        h.info_lbl->setColor(ThemeRole::TextSecondary);
    }

    auto        sw         = h.sw;
    auto        slider     = h.slider;
    auto        value_lbl  = h.value_lbl;
    auto        status_lbl = h.status_lbl;
    std::string svc        = service;
    auto send = [sw, status_lbl, svc, set_opcode, en_field, val_field](uint32_t val) {
        if (!g_shell_xbus) return;
        Request req{};
        req.*en_field  = sw->value() ? 1u : 0u;
        req.*val_field = val;
        g_shell_xbus->Call(svc.c_str(), set_opcode,
            {reinterpret_cast<const uint8_t*>(&req), sizeof(req)},
            [status_lbl](const XBusMessage&) { status_lbl->setText("Saved " ICON_CHECK); });
    };
    h.sw->setOnChanged([send, slider](bool) { send(static_cast<uint32_t>(slider->value())); });
    h.slider->setOnChanged([value_lbl, value_fmt, send](float v) {
        uint32_t iv = static_cast<uint32_t>(v);
        value_lbl->setText(value_fmt(iv));
        send(iv);
    });

    auto info_lbl = h.info_lbl;
    h.update = [sw, slider, value_lbl, info_lbl, value_fmt, get_on, get_val, info_fmt]
               (const State& st) {
        sw->setValue(get_on(st));
        uint32_t v = get_val(st);
        slider->setValue(static_cast<float>(v));
        value_lbl->setText(value_fmt(v));
        if (info_lbl && info_fmt) info_lbl->setText(info_fmt(st));
    };
    return h;
}

// The compound "switch + mode-button row" family: a SwitchWidget plus a row of
// mutually-exclusive option buttons (a selected index) driving a Request with an
// enabled_ field + an index field (both pointer-to-member). Buttons highlight via
// the shared hl() convention (dim/hi when on, all-off when the switch is off), a
// transient "Saved ✓" status, and — for tiles that show one — a detail label with
// per-tile update logic (e.g. Spatial Audio's conditional device name). Pass
// detail_initial = nullptr (and detail_update = nullptr) for tiles with no detail
// line (e.g. Do Not Disturb). `Request` may be any packed struct (Spatial Audio
// sends a SpatialAudioConfig). req_extra, if given, sets any constant/extra
// request fields before the Call (e.g. Live Captions' fixed font_size_).
template <class State>
struct ButtonRowTileHandles {
    std::shared_ptr<SwitchWidget>                               sw;
    std::shared_ptr<std::vector<std::shared_ptr<ButtonWidget>>> btns;
    std::shared_ptr<TextWidget>                                 status_lbl;
    std::shared_ptr<TextWidget>                                 detail_lbl;  // null w/o detail
    std::function<void(const State&)>                           update;
};

namespace taskbar_theme {

// A widget's design (dark-theme) colours, and what this last set them to: a
// colour that no longer matches was changed by the shell itself (a battery
// label turning red), so it becomes the new design colour.
struct Design {
    Color text{}, text_set{}; bool has_text = false, text_applied = false;
    Color bg{},   bg_set{};   bool has_bg = false,   bg_applied = false;
};
inline bool same(const Color& a, const Color& b) {
    return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
}
using DesignMap = std::map<std::weak_ptr<Widget>, Design, std::owner_less<std::weak_ptr<Widget>>>;

inline bool neutral(const Color& c) {
    return std::abs(c.r - c.g) < 0.08f && std::abs(c.g - c.b) < 0.08f;
}
// Dark-theme design colour → the light theme's: neutrals mirror (white → near
// black, light grey → dark grey, near-black fill → near-white); others stay.
inline Color forTheme(const Color& c, bool dark) {
    if (dark || !neutral(c)) return c;
    auto m = [](float v) { return std::clamp(1.04f - v, 0.0f, 1.0f); };
    return {m(c.r), m(c.g), m(c.b), c.a};
}

inline void apply(const std::shared_ptr<Widget>& w, bool dark, DesignMap& design) {
    if (!w) return;
    auto it = design.find(w);
    if (it == design.end()) {
        Design d;
        if (auto t = std::dynamic_pointer_cast<TextWidget>(w)) {
            d.has_text = true;
            d.text = t->hasColor() ? t->color() : Color{1.0f, 1.0f, 1.0f, 1.0f};
        }
        if (w->hasBackground()) { d.has_bg = true; d.bg = w->backgroundColor(); }
        it = design.emplace(w, d).first;
    }
    Design& d = it->second;
    if (d.has_text) {
        auto t = std::static_pointer_cast<TextWidget>(w);
        if (d.text_applied && !same(t->color(), d.text_set)) d.text = t->color();
        d.text_set = forTheme(d.text, dark);
        d.text_applied = true;
        t->setColor(d.text_set);
    }
    if (!d.has_bg && w->hasBackground()) { d.has_bg = true; d.bg = w->backgroundColor(); }
    if (d.has_bg) {
        if (d.bg_applied && !same(w->backgroundColor(), d.bg_set)) d.bg = w->backgroundColor();
        d.bg_set = forTheme(d.bg, dark);
        d.bg_applied = true;
        w->setBackgroundColor(d.bg_set);
    }

    if (auto row = std::dynamic_pointer_cast<FlexRow>(w))
        for (const auto& c : row->children()) apply(c, dark, design);
    else if (auto col = std::dynamic_pointer_cast<FlexColumn>(w))
        for (const auto& c : col->children()) apply(c, dark, design);
    else if (auto btn = std::dynamic_pointer_cast<ButtonWidget>(w))
        apply(btn->child(), dark, design);
}

inline void prune(DesignMap& design) {   // rebuilt items leave expired entries
    if (design.size() < 512) return;
    for (auto it = design.begin(); it != design.end();)
        it = it->first.expired() ? design.erase(it) : std::next(it);
}

// The FreeBSD-X logo on the Apps button: the X alone (two round-capped strokes, the
// geometry of Branding/logo_x.svg), anti-aliased, in v (white on the dark bar, near
// black on the light one), like the bar's other icons. It used to sit on a solid
// blue square, which kept the old accent whatever the theme's. So that the bare X
// doesn't read as a close button, the button behind it lights like an app icon's
// under the pointer and takes the accent while the start menu is open
// (startLit).
inline std::shared_ptr<ImageWidget> logo(uint8_t v) {
    constexpr int N = 48;
    constexpr float a = N * 0.30f, b = N * 0.70f, half = N * 0.06f;   // the X
    std::vector<uint8_t> px(N * N * 4, 0);
    auto segDist = [](float x, float y, float x0, float y0, float x1, float y1) {
        float dx = x1 - x0, dy = y1 - y0;
        float t = std::clamp(((x - x0) * dx + (y - y0) * dy) / (dx * dx + dy * dy), 0.0f, 1.0f);
        float ex = x - (x0 + t * dx), ey = y - (y0 + t * dy);
        return std::sqrt(ex * ex + ey * ey);
    };
    for (int y = 0; y < N; ++y)
        for (int x = 0; x < N; ++x) {
            float fx = x + 0.5f, fy = y + 0.5f;
            float d = std::min(segDist(fx, fy, a, a, b, b), segDist(fx, fy, b, a, a, b));
            float x_cov = std::clamp(half + 0.5f - d, 0.0f, 1.0f);
            uint8_t* p = &px[(y * N + x) * 4];
            p[0] = p[1] = p[2] = v;
            p[3] = static_cast<uint8_t>(x_cov * 255.0f + 0.5f);
        }
    auto img = std::make_shared<ImageWidget>(std::move(px), N, N);
    img->setFixedSize(28, 28);
    return img;
}

// The start button's fill: the accent's tint while the menu is open, an app icon's
// hover wash under the pointer (shell_taskbar.cc's `lit`), else none.
enum class StartLit { None, Hover, Open };
inline StartLit startLit(bool menu_open, bool hovered) noexcept {
    return menu_open ? StartLit::Open : hovered ? StartLit::Hover : StartLit::None;
}

// Wraps a widget and keeps its render node, to ask where it is on screen.
class PlaceWidget : public Widget {
public:
    explicit PlaceWidget(std::shared_ptr<Widget> child) : child(std::move(child)) {}
    [[nodiscard]] std::shared_ptr<Element> createElement() noexcept override;
    // The pointer is over it.
    [[nodiscard]] bool under(float x, float y) const noexcept {
        const auto n = node->lock();
        if (!n) return false;
        const Offset o = n->getAbsoluteOffset();
        const ::fbx::xkit::Size s = n->getSize();
        return x >= o.x_ && y >= o.y_ && x < o.x_ + s.width_ && y < o.y_ + s.height_;
    }
    std::shared_ptr<Widget> child;
    std::shared_ptr<std::weak_ptr<RenderNode>> node = std::make_shared<std::weak_ptr<RenderNode>>();
};
class PlaceElement : public Element {
public:
    explicit PlaceElement(std::shared_ptr<PlaceWidget> w) { widget_ = std::move(w); renderNode_ = std::make_shared<RenderFlexRow>(); }
    void mount(std::shared_ptr<Element> p) noexcept override {
        parent_ = p;
        renderNode_->setOwnerElement(shared_from_this());
        *me().node = renderNode_;
        child_ = me().child->createElement();
        child_->mount(shared_from_this());
        renderNode_->addChild(child_->getRenderNode());
    }
    void update(std::shared_ptr<Widget> w) noexcept override { widget_ = std::move(w); *me().node = renderNode_; }
    void unmount() noexcept override { if (child_) child_->unmount(); renderNode_->clearChildren(); parent_.reset(); }
    void onThemeChanged(const Theme& t) noexcept override { if (child_) child_->onThemeChanged(t); }
    void syncState() noexcept override { if (child_) child_->syncState(); }
    [[nodiscard]] bool handleEvent(const InputMessage& e) noexcept override { return child_ && child_->handleEvent(e); }
private:
    PlaceWidget& me() const { return static_cast<PlaceWidget&>(*widget_); }
    std::shared_ptr<Element> child_;
};
inline std::shared_ptr<Element> PlaceWidget::createElement() noexcept {
    return std::make_shared<PlaceElement>(std::static_pointer_cast<PlaceWidget>(shared_from_this()));
}

}  // namespace taskbar_theme

// Opening, a panel comes up a little from below into its place (not with Reduce Motion).
static void slideUp(const std::shared_ptr<Widget>& w) {
    static std::unordered_map<const Widget*, float> rest;   // the margin below it, still
    const float to = rest.try_emplace(w.get(), w->marginBottom()).first->second;
    if (fbx::xkit::reduceMotion()) return;
    w->setMargin(w->marginTop(), w->marginRight(), to - 14.0f, w->marginLeft());
    XApplication::addScroller([w, to] {
        const float next = w->marginBottom() + (to - w->marginBottom()) * 0.3f;
        const bool done = std::abs(to - next) < 0.4f || !w->isVisible();
        w->setMargin(w->marginTop(), w->marginRight(), done ? to : next, w->marginLeft());
        XApplication::requestFrame();
        return !done;
    });
}

// Started anew after a crash, in a session that goes on (the desktop sets FBX_SHELL_AGAIN).
static bool g_shell_again = false;
// A test's (FBX_UI_DUMP=1): SIGUSR2 freezes the UI thread, as a bug might, to see the desktop
// find out (ShellOpcode::Alive) and start another shell.
static std::atomic<bool> g_freeze_for_test{false};

int main() {
    // The shell's panels are navy in both modes: its colours, given by role,
    // come from the dark theme even when the user picks Light (the accent follows).
    ThemeManager::getInstance().keepDark();
    if (std::getenv("FBX_UI_DUMP"))
        (void)std::signal(SIGUSR2, [](int) { g_freeze_for_test.store(true); });
    g_shell_again = std::getenv("FBX_SHELL_AGAIN") != nullptr;
    ::unsetenv("FBX_SHELL_AGAIN");   // (not for the apps)
    // Children are reaped by waitpid() on the main loop's tick (crash
    // notifications, screen time, running-app checks). SIG_IGN would make the
    // kernel auto-reap them, so waitpid() never saw an exit.
    signal(SIGCHLD, SIG_DFL);
    // The launcher first, while this process has one thread: it starts apps
    // for the shell once the shell is sandboxed (shell_sandbox.h).
    if (!fbx::xshell::sandbox::startLauncher())
        std::fprintf(stderr, "[xshell] couldn't start the app launcher: %s\n", std::strerror(errno));
    // Its state folder and the read-only root, before any state file is read.
    fbx::xshell::sandbox::openFolders();
    ShellContext ctx;

    Logger::init("xshell");
    LOG_INFO("Initializing FreeBSD-X Desktop Shell...");
    fbx::xrender::FontManager::init();

    AppDiscoveryService discovery;
    std::vector<AppMetadata> apps;
    for (const auto& folder : AppDiscoveryService::appsFolders()) {
        auto found = discovery.discoverApps(folder);
        apps.insert(apps.end(), found.begin(), found.end());
    }
    for (const auto& a : apps)
        if (!a.identifier.empty()) g_app_ids[a.executable_path] = a.identifier;

    // Made below, once there is all it needs.
    std::shared_ptr<Widget> start_menu;

    // Taskbar
    // The logo as a badge (taskbar_theme::logo); the "FREEBSD-X" wordmark was removed
    // to keep the start button compact.
    auto logo_on_dark  = taskbar_theme::logo(255);
    auto logo_on_light = taskbar_theme::logo(20);
    auto start_row = std::make_shared<FlexRow>(std::vector<std::shared_ptr<Widget>>{
        logo_on_dark
    });
    start_row->setCrossAxisAlignment(CrossAxisAlignment::Center);
    auto start_btn = std::make_shared<ButtonWidget>(start_row,
        [&start_menu]() { if (start_menu) start_menu->setVisibility(!start_menu->isVisible()); });
    // Transparent over the bar (whose glass follows the theme); without an
    // explicit background the button paints theme.surface over the logo.
    start_btn->setBackgroundColor({0.0f, 0.0f, 0.0f, 0.0f});
    // Square-ish box just wide enough for the 28px badge plus padding.
    start_btn->setFixedSize(48, 40);
    start_btn->setAccessibilityLabel("Start");
    start_btn->setBorderRadius(8.0f);
    auto start_place = std::make_shared<taskbar_theme::PlaceWidget>(start_btn);

    auto clock_w = std::make_shared<TextWidget>("--:--", 16.0f);
    clock_w->setColor({1.0f, 1.0f, 1.0f, 1.0f});
    // clock_btn wraps clock_w; callback wired after cal_popover is built below
    auto clock_btn = std::make_shared<ButtonWidget>(clock_w, [](){});
    clock_btn->setBackgroundColor({0.0f, 0.0f, 0.0f, 0.0f});
    clock_btn->setPadding(6);

    // ── Network + Wi-Fi ── (carved into buildNetworkWifiPanel; status widgets +
    // sparklines + scan list + connect col + scan loader + disconnect btn escape —
    // the Wi-Fi connect-form widgets stay builder-local. Aliases keep the card/
    // broadcast/timer/OnConnect refs unchanged.)
    buildNetworkWifiPanel(ctx);
    auto& qp_conn_w        = ctx.qp_conn_w;
    auto& qp_ip_w          = ctx.qp_ip_w;
    auto& qp_signal_w      = ctx.qp_signal_w;
    auto& qp_net_list      = ctx.qp_net_list;
    auto& wifi_connect_col = ctx.wifi_connect_col;
    auto& do_scan_page     = ctx.do_scan_page;
    auto& qp_disc_btn      = ctx.qp_disc_btn;

    // ── Bluetooth device panel ── (carved into buildBluetoothDevicePanel; device
    // list/status + rebuild + scan-btn + adapter toggle (state/enable/disable/
    // toggle-row) + update_bt_ui escape — the paged PageFetcher stays builder-local.
    // Aliases keep card/broadcast/reply/timer refs unchanged.)
    buildBluetoothDevicePanel(ctx);
    auto& bt_devices_col     = ctx.bt_devices_col;
    auto& bt_status_lbl      = ctx.bt_status_lbl;
    auto& rebuild_bt_devices = ctx.rebuild_bt_devices;
    auto& bt_scan_btn        = ctx.bt_scan_btn;
    auto& bt_state_lbl       = ctx.bt_state_lbl;
    auto& update_bt_ui       = ctx.update_bt_ui;

    // ── Accessibility quick panel ─────────────────────────────────────────────
    // Font size: 4 preset buttons (S / M / L / XL)
    static constexpr std::array<const char*, 4> kFontLabels = {"S", "M", "L", "XL"};
    auto a11y_font_btns = std::make_shared<
        std::array<std::shared_ptr<ButtonWidget>, 4>>();
    for (int i = 0; i < 4; ++i) {
        (*a11y_font_btns)[i] = std::make_shared<ButtonWidget>(
            std::string(kFontLabels[i]), [i]() {
                if (!g_shell_xbus) return;
                AccessibilityFontRequest req{};
                req.preset_ = static_cast<uint32_t>(i);
                g_shell_xbus->Call("com.freebsdx.A11ySettings",
                    static_cast<uint32_t>(AccessibilitySettingsOpcode::SetFontSize),
                    {reinterpret_cast<const uint8_t*>(&req), sizeof(req)}, nullptr);
            });
        (*a11y_font_btns)[i]->setFixedSize(46, 28);
    }

    // ── Color Filter ── (carved into buildColorFilterPanel; switch + type-btns +
    // type-row + mono-switch + intensity slider/val + intensity-row + update_cf_ui
    // escape. kCfTypeLabels stays builder-local. Aliases keep card/broadcast/reply/
    // timer refs unchanged.)
    buildColorFilterPanel(ctx);
    auto& cf_switch           = ctx.cf_switch;
    auto& update_cf_ui        = ctx.update_cf_ui;

    // ── Media playback controls ── (carved into buildMediaPlaybackPanel; title/
    // artist/progress + playing flag + play-btn + btn-row + update_mp_ui escape —
    // prev/next buttons stay builder-local. Aliases keep card/broadcast/reply/timer
    // refs unchanged.)
    buildMediaPlaybackPanel(ctx);
    auto& mp_title_lbl    = ctx.mp_title_lbl;
    auto& mp_artist_lbl   = ctx.mp_artist_lbl;
    auto& mp_progress_lbl = ctx.mp_progress_lbl;
    auto& mp_btn_row      = ctx.mp_btn_row;

    // ── Quick Settings Panel ─────────────────────────────────────────────────
    auto qs_wifi_switch = std::make_shared<SwitchWidget>(false);
    qs_wifi_switch->setOnChanged([](bool on) {
        if (!g_shell_xbus || on) return;  // on=true means reconnect (handled by Network service)
        g_shell_xbus->Call("com.freebsdx.Network",
            static_cast<uint32_t>(NetworkOpcode::Disconnect), {}, nullptr);
    });

    auto qs_bt_switch = std::make_shared<SwitchWidget>(false);
    qs_bt_switch->setOnChanged([](bool on) {
        if (!g_shell_xbus) return;
        BluetoothEnableRequest req{};
        req.enabled_ = on ? 1u : 0u;
        g_shell_xbus->Call("com.freebsdx.Bluetooth",
            static_cast<uint32_t>(BluetoothOpcode::SetEnabled),
            {reinterpret_cast<const uint8_t*>(&req), sizeof(req)}, nullptr);
    });

    // ── Airplane Mode ── (carved into buildAirplaneModePanel; qs_wifi_switch +
    // qs_bt_switch passed by-ref (cross-coupled). switch + update_ap_ui escape.
    // Aliases keep card/broadcast/reply/timer refs unchanged.)
    buildAirplaneModePanel(ctx, qs_wifi_switch, qs_bt_switch);
    auto& ap_switch    = ctx.ap_switch;
    auto& update_ap_ui = ctx.update_ap_ui;

    // ── Audio Output sink selector ── (carved into buildAudioOutputPanel; name-lbl/
    // pills-row + rebuild_aout escape — the per-sink pills are built in the rebuild.
    // Aliases keep card/broadcast/timer refs unchanged.)
    buildAudioOutputPanel(ctx);
    auto& aout_name_lbl  = ctx.aout_name_lbl;
    auto& aout_pills_row = ctx.aout_pills_row;
    auto& rebuild_aout   = ctx.rebuild_aout;

    // Microphone Mute ── (carved into buildMicMutePanel; aliases keep the
    // card/broadcast/reply/timer refs unchanged.)
    buildMicMutePanel(ctx);
    auto& mic_mute_switch    = ctx.mic_mute_switch;
    auto& update_mic_mute_ui = ctx.update_mic_mute_ui;

    // ── Wake Lock ─────────────────────────────────────────────────────────────
    buildWakeLockPanel(ctx);
    auto& wl_switch     = ctx.wl_switch;
    auto& update_wl_ui  = ctx.update_wl_ui;

    // ── Mono Audio ───────────────────────────────────────────────────────────────
    // Mono Audio (switch + balance slider; value shown as "L12"/"C"/"R8", no info)
    auto monoaud = buildSliderTile<MonoAudioState, MonoAudioRequest>(
        "com.freebsdx.MonoAudio", static_cast<uint32_t>(MonoAudioOpcode::SetState), false,
        &MonoAudioRequest::enabled_, &MonoAudioRequest::balance_,
        0.0f, 100.0f, 50.0f,
        [](uint32_t b) -> std::string {           // balance → "L12" / "C" / "R8"
            if (b < 50) return std::format("L{}", 50 - b);
            if (b > 50) return std::format("R{}", b - 50);
            return "C";
        },
        [](const MonoAudioState& st) { return st.enabled_ != 0; },
        [](const MonoAudioState& st) { return st.balance_; },
        nullptr);
    auto& monoaud_sw            = monoaud.sw;
    auto& update_monoaud_ui     = monoaud.update;

    // Reduce Motion toggle
    // Reduce Motion (state-label toggle: amber "Reduced" / dim "Standard")
    auto rmotion = buildToggleTile<ReduceMotionState, ReduceMotionRequest>(
        "com.freebsdx.ReduceMotion",
        static_cast<uint32_t>(ReduceMotionOpcode::SetEnabled), false,
        &ReduceMotionRequest::enabled_,
        [](const ReduceMotionState& st) { return st.enabled_ != 0; },
        "Reduced",  Color{0.95f, 0.72f, 0.20f, 1.0f},
        "Standard", Color{0.50f, 0.50f, 0.55f, 1.0f});
    auto& reduce_motion_switch     = rmotion.sw;
    auto& update_reduce_motion_ui  = rmotion.update;

    auto qs_dnd_switch = std::make_shared<SwitchWidget>(false);
    qs_dnd_switch->setOnChanged([](bool on) { g_dnd = on; });

    auto qs_dark_switch = std::make_shared<SwitchWidget>(false);
    qs_dark_switch->setOnChanged([](bool on) {
        if (!g_shell_xbus) return;
        ThemeSetRequest req{};
        req.dark_mode_  = on ? 1u : 0u;
        req.accent_idx_ = g_accent_idx;
        g_shell_xbus->Call("com.freebsdx.Theme",
            static_cast<uint32_t>(ThemeOpcode::SetTheme),
            {reinterpret_cast<const uint8_t*>(&req), sizeof(req)}, nullptr);
    });

    // Brightness
    auto qs_bright_val    = std::make_shared<TextWidget>("100%", 11.0f);
    auto qs_bright_slider = std::make_shared<SliderWidget>(100.0f, 0.0f, 100.0f);
    qs_bright_val->setColor(ThemeRole::TextSecondary);
    qs_bright_slider->setOnChanged([qs_bright_val](float v) {
        qs_bright_val->setText(std::format("{}%", static_cast<int>(v)));
        if (!g_shell_xbus) return;
        BacklightState req{};
        req.level_ = static_cast<uint32_t>(v);
        g_shell_xbus->Call("com.freebsdx.Backlight",
            static_cast<uint32_t>(BacklightOpcode::SetBrightness),
            {reinterpret_cast<const uint8_t*>(&req), sizeof(req)}, nullptr);
    });

    // Volume
    auto qs_vol_val    = std::make_shared<TextWidget>("75%", 11.0f);
    auto qs_vol_slider = std::make_shared<SliderWidget>(75.0f, 0.0f, 100.0f);
    qs_vol_val->setColor(ThemeRole::TextSecondary);
    qs_vol_slider->setOnChanged([qs_vol_val](float v) {
        qs_vol_val->setText(std::format("{}%", static_cast<int>(v)));
        if (!g_shell_xbus) return;
        AudioVolumeRequest req{};
        req.volume_ = static_cast<uint32_t>(v);
        req.muted_  = 0xFF; // leave mute state unchanged
        g_shell_xbus->Call("com.freebsdx.Audio",
            static_cast<uint32_t>(AudioOpcode::SetVolume),
            {reinterpret_cast<const uint8_t*>(&req), sizeof(req)}, nullptr);
    });

    // ── Keyboard Backlight ── (carved into buildKeyboardBacklightPanel; aliases
    // keep the card/broadcast/timer references unchanged)
    buildKeyboardBacklightPanel(ctx);
    auto& kb_bl_switch    = ctx.kb_bl_switch;
    auto& update_kb_bl_ui = ctx.update_kb_bl_ui;

    // Volume preset buttons
    static constexpr int kVolPresets[] = {25, 50, 75, 100};
    static constexpr int kNumVolPresets = 4;
    auto vol_preset_btns = std::make_shared<
        std::array<std::shared_ptr<ButtonWidget>, kNumVolPresets>>();

    auto apply_vol_preset = [qs_vol_slider, qs_vol_val, vol_preset_btns](int idx) {
        g_vol_preset = idx;
        saveVolPreset();
        int level = kVolPresets[idx];
        qs_vol_slider->setValue(static_cast<float>(level));
        qs_vol_val->setText(std::format("{}%", level));
        if (g_shell_xbus) {
            AudioVolumeRequest req{};
            req.volume_ = static_cast<uint32_t>(level);
            req.muted_  = 0xFF;
            g_shell_xbus->Call("com.freebsdx.Audio",
                static_cast<uint32_t>(AudioOpcode::SetVolume),
                {reinterpret_cast<const uint8_t*>(&req), sizeof(req)}, nullptr);
        }
        for (int i = 0; i < kNumVolPresets; ++i) {
            if (i == idx) (*vol_preset_btns)[i]->setBackgroundColor(ThemeRole::AccentFill, 0.95f);
            else          (*vol_preset_btns)[i]->setBackgroundColor(ThemeRole::Surface);
        }
    };

    auto vol_preset_row = std::make_shared<FlexRow>(std::vector<std::shared_ptr<Widget>>{});
    for (int i = 0; i < kNumVolPresets; ++i) {
        int pi = i;
        auto btn = std::make_shared<ButtonWidget>(
            std::format("{}%", kVolPresets[i]),
            [apply_vol_preset, pi]() { apply_vol_preset(pi); });
        btn->setFixedSize(58, 28);
        btn->setFontSize(11.0f);
        btn->setBackgroundColor(ThemeRole::Surface);
        (*vol_preset_btns)[i] = btn;
        vol_preset_row->addChild(btn);
        if (i < kNumVolPresets - 1) vol_preset_row->addChild(std::make_shared<Spacer>(4, 1));
    }

    // ── Battery Saver toggle ── (carved into buildBatterySaverPanel; aliases
    // keep the card/broadcast references unchanged)
    buildBatterySaverPanel(ctx);
    auto& bat_saver_switch = ctx.bat_saver_switch;

    // ── Night Light (compositor colour-temperature control) ── (carved into
    // buildNightLightPanel; aliases keep the card/broadcast/reply/timer refs
    // unchanged. send_nl_temp / send_nl_schedule stay local to the builder.)
    buildNightLightPanel(ctx);
    auto& nl_switch       = ctx.nl_switch;
    auto& update_nl_ui    = ctx.update_nl_ui;

    auto quick_media = std::make_shared<FlexColumn>(std::vector<std::shared_ptr<Widget>>{mp_title_lbl, mp_artist_lbl, mp_btn_row, mp_progress_lbl});
    quick_media->setGap(6);
    const auto quick_level = [](const char* icon, const std::shared_ptr<SliderWidget>& slider, const std::shared_ptr<TextWidget>& says, const char* name) {
        slider->setFlexGrow(1.0f);
        slider->setAccessibilityLabel(name);
        auto row = std::make_shared<FlexRow>(std::vector<std::shared_ptr<Widget>>{std::make_shared<TextWidget>(icon, 16.0f), slider, says});
        row->setGap(10);
        row->setCrossAxisAlignment(CrossAxisAlignment::Center);
        return row;
    };
    auto quick_says = std::make_shared<FlexColumn>(std::vector<std::shared_ptr<Widget>>{qp_conn_w, qp_ip_w, qp_signal_w, qp_disc_btn});
    quick_says->setGap(6);
    auto quick_bt_says = std::make_shared<FlexColumn>(std::vector<std::shared_ptr<Widget>>{bt_state_lbl, bt_status_lbl});
    quick_bt_says->setGap(4);
    ctx.quick = buildQuick({
        .wifi = qs_wifi_switch, .bluetooth = qs_bt_switch, .airplane = ap_switch, .quiet = qs_dnd_switch, .night = nl_switch, .dark = qs_dark_switch,
        .saver = bat_saver_switch, .microphone_off = mic_mute_switch, .awake = wl_switch, .filter = cf_switch, .mono = monoaud_sw,
        .motion = reduce_motion_switch, .key_light = kb_bl_switch,
        .brightness = quick_level(ICON_BRIGHTNESS, qs_bright_slider, qs_bright_val, "Brightness"),
        .volume = quick_level(ICON_VOLUME, qs_vol_slider, qs_vol_val, "Volume"),
        .output_name = aout_name_lbl, .outputs = aout_pills_row, .media = quick_media, .media_title = mp_title_lbl,
        .network_says = quick_says, .wifi_password = wifi_connect_col, .networks = qp_net_list,
        .bluetooth_says = quick_bt_says, .bluetooth_scan = bt_scan_btn, .devices = bt_devices_col,
        .scan = [do_scan_page] { if (do_scan_page && *do_scan_page) (*do_scan_page)(0, false); },
    });
    const auto qs_panel = ctx.quick.window;

    // Network indicator button — shows signal bars + SSID; click toggles qs_panel
    auto net_btn = std::make_shared<ButtonWidget>(ICON_CLOSE, [qs_panel]() {
        qs_panel->setVisibility(!qs_panel->isVisible());
    });
    net_btn->setPadding(6);
    net_btn->setBackgroundColor({0.0f, 0.0f, 0.0f, 0.0f});

    // Bluetooth button — toggles qs_panel
    auto bt_btn = std::make_shared<ButtonWidget>("BT", [qs_panel]() {
        qs_panel->setVisibility(!qs_panel->isVisible());
    });
    bt_btn->setPadding(6);
    bt_btn->setBackgroundColor({0.0f, 0.0f, 0.0f, 0.0f});

    // Volume button — toggles qs_panel
    auto vol_btn = std::make_shared<ButtonWidget>(ICON_VOLUME, [qs_panel]() {
        qs_panel->setVisibility(!qs_panel->isVisible());
    });
    vol_btn->setPadding(6);
    vol_btn->setBackgroundColor({0.0f, 0.0f, 0.0f, 0.0f});

    // Workspace pips. Single workspace for now (matches the compositor's
    // WindowStack::kWorkspaceCount), so the switcher strip is built but left out
    // of the taskbar below — raise this and re-add ws_row to re-enable it.
    // (kNumWorkspaces = 1: shell_panels.h)
    auto ws_pips = std::make_shared<std::array<std::shared_ptr<TextWidget>, kNumWorkspaces>>();
    std::vector<std::shared_ptr<Widget>> pip_widgets;
    pip_widgets.reserve(kNumWorkspaces * 2 - 1);
    for (int i = 0; i < kNumWorkspaces; ++i) {
        auto pip = std::make_shared<TextWidget>(std::to_string(i + 1), 12.0f);
        pip->setColor(i == 0
            ? Color{1.0f, 1.0f, 1.0f, 1.0f}
            : Color{0.35f, 0.35f, 0.4f, 1.0f});
        (*ws_pips)[i] = pip;
        pip_widgets.push_back(pip);
        if (i < kNumWorkspaces - 1)
            pip_widgets.push_back(std::make_shared<Spacer>(5, 1));
    }
    auto ws_row = std::make_shared<FlexRow>(std::move(pip_widgets));
    (void)ws_row;  // single workspace: built for easy re-enable, not shown in the taskbar

    // The open windows and the pinned apps (shell_taskbar.cc).
    std::vector<SearchApp> bar_apps;
    for (const auto& app : apps) bar_apps.push_back({app.name, app.executable_path, app.identifier, app.icon_path});
    const TaskbarWidgets bar = buildTaskbar(std::move(bar_apps), shellSettingsWindows);
    const SnapWidgets snap = buildSnap(bar.windows);
    ctx.capture = buildCapture(bar.windows);
    const CaptureWidgets& capture = ctx.capture;

    // ── OSD overlay (volume / brightness) ── (creation carved into
    // buildOsdOverlayPanel; the slider re-wiring below stays in main() as it
    // touches other panels' sliders. Aliases keep refs unchanged.)
    buildOsdOverlayPanel(ctx);
    auto& osd_overlay = ctx.osd_overlay;
    auto& show_osd    = ctx.show_osd;

    // Re-wire brightness and volume sliders to also fire the OSD
    qs_bright_slider->setOnChanged([qs_bright_val, show_osd](float v) {
        qs_bright_val->setText(std::format("{}%", static_cast<int>(v)));
        if (!g_shell_xbus) return;
        BacklightState req{};
        req.level_ = static_cast<uint32_t>(v);
        g_shell_xbus->Call("com.freebsdx.Backlight",
            static_cast<uint32_t>(BacklightOpcode::SetBrightness),
            {reinterpret_cast<const uint8_t*>(&req), sizeof(req)}, nullptr);
        (*show_osd)(ICON_BRIGHTNESS, static_cast<int>(v));
    });
    qs_vol_slider->setOnChanged([qs_vol_val, show_osd](float v) {
        qs_vol_val->setText(std::format("{}%", static_cast<int>(v)));
        if (!g_shell_xbus) return;
        AudioVolumeRequest req{};
        req.volume_ = static_cast<uint32_t>(v);
        req.muted_  = 0xFF;
        g_shell_xbus->Call("com.freebsdx.Audio",
            static_cast<uint32_t>(AudioOpcode::SetVolume),
            {reinterpret_cast<const uint8_t*>(&req), sizeof(req)}, nullptr);
        (*show_osd)(ICON_VOLUME, static_cast<int>(v));
    });

    // ── Updates button ── (carved into buildUpdatesButtonPanel; aliases keep
    // the card/broadcast/timer references unchanged. Takes `apps` by reference.)
    buildUpdatesButtonPanel(ctx, apps);
    auto& updates_btn    = ctx.updates_btn;
    auto& update_upd_btn = ctx.update_upd_btn;

    // ── Battery indicator ── (carved into buildBatteryIndicatorPanel; aliases
    // keep the card/broadcast/timer references unchanged)
    buildBatteryIndicatorPanel(ctx);
    auto& bat_btn        = ctx.bat_btn;
    auto& update_battery = ctx.update_battery;
    bat_btn->onClick([qs_panel]() { qs_panel->setVisibility(!qs_panel->isVisible()); });   // like its neighbours

    // ── Notification badge button ── (carved into buildNotifBadgePanel; the
    // click is wired later once action_center exists. Aliases keep refs stable.)
    buildNotifBadgePanel(ctx);
    auto& notif_badge_lbl = ctx.notif_badge_lbl;
    auto& notif_badge_box = ctx.notif_badge_box;
    auto& notif_tbar_btn  = ctx.notif_tbar_btn;

    // ── System tray icon row ── (carved into buildSystemTrayPanel; aliases keep
    // the taskbar/broadcast/timer references unchanged)
    buildSystemTrayPanel(ctx);
    auto& tray_row  = ctx.tray_row;
    auto& load_tray = ctx.load_tray;

    // ── Weather taskbar widget ────────────────────────────────────────────────
    // Shows current conditions; updated on WeatherChanged broadcast.
    // Clicking launches Weather.xapp.
    // The ⌨ keyboard panel (vkb_anchor/vkb_panel) is built much further down —
    // it needs the key grid — but the taskbar toggle button must be a *real*
    // widget right here. A null slot in the row is dropped by the reconciler, so
    // a forward-declared-null button would silently never appear in the taskbar.
    // Forward-declare the panels and capture them by reference (same pattern as
    // start_menu above) so the toggle works once they're assigned below.
    std::shared_ptr<FlexColumn> vkb_anchor;
    std::shared_ptr<FlexColumn> vkb_panel;
    auto vkb_btn = std::make_shared<ButtonWidget>(ICON_KEYBOARD, [&vkb_anchor, &vkb_panel]() {
        if (!vkb_anchor) return;
        bool show = !vkb_anchor->isVisible();
        vkb_anchor->setVisibility(show);
        if (vkb_panel) vkb_panel->setVisibility(show);
    });
    vkb_btn->setPadding(6);
    vkb_btn->setBackgroundColor({0.0f, 0.0f, 0.0f, 0.0f});

    // ── The widgets board (#40): its button, the weather now, at the left end ── (shell_widgets.cc)
    {
        std::vector<SearchApp> board_apps;
        for (const auto& app : apps) board_apps.push_back({app.name, app.executable_path, app.identifier, app.icon_path});
        ctx.widgets = buildBoard(std::move(board_apps));
    }
    auto taskbar = std::make_shared<FlexRow>(std::vector<std::shared_ptr<Widget>>{
        ctx.widgets.button, std::make_shared<Spacer>(10, 1),
        start_place, std::make_shared<Spacer>(20, 1),
        bar.icons, std::make_shared<Spacer>(1, 1, true),
        capture.mark,
        tray_row,  std::make_shared<Spacer>(8, 1),
        vol_btn, std::make_shared<Spacer>(8, 1),
        bt_btn,  std::make_shared<Spacer>(8, 1),
        vkb_btn, std::make_shared<Spacer>(8, 1),
        net_btn, std::make_shared<Spacer>(20, 1),
        updates_btn, std::make_shared<Spacer>(6, 1),
        bat_btn, std::make_shared<Spacer>(4, 1),
        notif_tbar_btn, std::make_shared<Spacer>(8, 1),
        clock_btn
    });
    // Modern floating bar: inset from the screen edges, rounded corners, and a
    // darker translucent "glass" fill instead of an edge-to-edge slab.
    taskbar->setPadding(8);
    taskbar->setBackgroundColor(ThemeRole::Background, 0.88f);
    taskbar->setBorderRadius(20.0f);
    taskbar->setCrossAxisAlignment(CrossAxisAlignment::Center);
    // Inset 14px left/right so the rounded bar floats free of the screen edges.
    taskbar->setMargin(0.0f, 14.0f, 0.0f, 14.0f);

    // ── The search window ── (shell_search.cc)
    std::vector<SearchApp> search_apps;
    for (const auto& app : apps) search_apps.push_back({app.name, app.executable_path, app.identifier, app.icon_path});
    const SearchWidgets search = buildSearch(
        std::move(search_apps),
        bar.pinned, [pin = bar.pin](const SearchApp& a) { pin(a.id); });
    auto search_portal = search.window;
    auto search_input = search.input;

    // ── Notifications ── (shell_notices.cc)
    const NoticeWidgets notices = buildNotices();

    ctx.calendar = buildCalendar();
    auto ac_col = std::make_shared<FlexColumn>(std::vector<std::shared_ptr<Widget>>{notices.header, notices.none, notices.list});
    ac_col->setGap(12);
    ac_col->setCrossAxisAlignment(CrossAxisAlignment::Stretch);
    auto ac_scroll = std::make_shared<ScrollViewWidget>(ac_col);
    ac_scroll->setFlexGrow(1.0f);
    auto action_center = std::make_shared<FlexColumn>(std::vector<std::shared_ptr<Widget>>{ac_scroll, std::make_shared<DividerWidget>(0.4f), ctx.calendar.all});
    action_center->setGap(14);
    action_center->setPadding(18);
    action_center->setCrossAxisAlignment(CrossAxisAlignment::Stretch);
    action_center->setBackgroundColor({0.10f, 0.11f, 0.16f, 0.97f});
    action_center->setBorderRadius(16);
    action_center->setFixedSize(352, 900);
    action_center->setStackAnchor(StackAnchor::BottomRight);
    action_center->setMargin(0, 14, 76, 0);          // over the taskbar
    action_center->setVisibility(false);

    // Wire notification bell button now that action_center exists
    *notif_tbar_btn = ButtonWidget(notif_tbar_btn->child(),
        [action_center]() { action_center->setVisibility(!action_center->isVisible()); });
    g_close_notices = [action_center] { action_center->setVisibility(false); };
    onNotices([notif_badge_lbl, notif_badge_box](uint32_t unseen, const std::vector<std::string>&, const std::set<std::string>&) {
        notif_badge_lbl->setText(std::to_string(unseen));
        notif_badge_box->setVisibility(unseen > 0);
    });
    notif_tbar_btn->setPadding(6);
    notif_tbar_btn->setBackgroundColor({0.0f, 0.0f, 0.0f, 0.0f}); // reassignment reset styling

    // ── Virtual Keyboard Panel ── (shell_vkb.cc; fills vkb_anchor and vkb_panel, declared above)
    buildVirtualKeyboard(vkb_anchor, vkb_panel);

    // ── File Chooser Overlay ── (shell_file_chooser.cc)
    const FileChooserWidgets fc = buildFileChooser();
    auto fc_overlay = fc.overlay;
    auto fc_request_id = fc.request_id;
    auto fc_current_path = fc.current_path;
    auto fc_filter_mime = fc.filter_mime;
    auto fc_save_mode = fc.save_mode;
    auto fc_title_w = fc.title_w;
    auto fc_ok_btn = fc.ok_btn;
    auto fc_cancel_btn = fc.cancel_btn;
    auto fc_back_btn = fc.back_btn;
    auto fc_save_field = fc.save_field;
    auto fc_sel_w = fc.sel_w;
    auto fc_selected = fc.selected;
    auto rebuild_fc = fc.rebuild;

    // ── Clipboard History Overlay ── (shell_clipboard.cc)
    const ClipboardWidgets ch = buildClipboardHistory();
    auto ch_entries = ch.entries;
    auto ch_list_col_ptr = ch.list_col_ptr;
    auto ch_clear_btn = ch.clear_btn;
    auto ch_selected_text = ch.selected_text;
    auto ch_xform_status = ch.xform_status;
    auto ch_overlay = ch.overlay;

    // ── Color Picker overlay (Super+P) ── (shell_color_picker.cc)
    const ColorPickerWidgets cpk = buildColorPicker();
    auto cp_h = cpk.h;
    auto cp_s = cpk.s;
    auto cp_v = cpk.v;
    auto cp_recent = cpk.recent;
    auto update_cp = cpk.update;
    auto cp_swatch = cpk.swatch;
    auto cp_hex_lbl = cpk.hex_lbl;
    auto cp_rgb_lbl = cpk.rgb_lbl;
    auto cp_h_lbl = cpk.h_lbl;
    auto cp_s_lbl = cpk.s_lbl;
    auto cp_v_lbl = cpk.v_lbl;
    auto cp_recent_row = cpk.recent_row;
    auto cp_copy_hex_btn = cpk.copy_hex_btn;
    auto cp_copy_rgb_btn = cpk.copy_rgb_btn;
    auto cp_overlay = cpk.overlay;

    // ── Screen Time "Time's up" card ── (shell_cards.cc)
    const CardWidgets cards = buildCards();
    auto tu_overlay = cards.times_up;
    auto pc_overlay = cards.consent;

    // fc_save_field only visible in save mode; sel_w only in open mode
    fc_save_field->setVisibility(false);

    // The clock opens the notifications, with the month below them.
    *clock_btn = ButtonWidget(clock_btn->child(), [action_center]() { action_center->setVisibility(!action_center->isVisible()); });
    clock_btn->setPadding(6);
    clock_btn->setBackgroundColor({0.0f, 0.0f, 0.0f, 0.0f}); // reassignment reset styling

    // ── Keyboard shortcut help overlay (Super+/) ── (shell_shortcuts.cc)
    const ShortcutsWidgets shortcuts = buildShortcutsHelp();
    auto shortcuts_overlay = shortcuts.overlay;

    // ── Quick Note Scratchpad overlay (Super+N) ── (shell_quick_note.cc)
    const QuickNoteWidgets quick_note = buildQuickNote();
    auto notes_overlay = quick_note.overlay;

    // Root — two-layer background: solid colour fallback + optional wallpaper image
    auto wallpaper = std::make_shared<ContainerWidget>(nullptr);
    // Transparent: the desktop background is drawn by the compositor (below app
    // windows), so the shell's own desktop area must not paint over apps. Only
    // the shell's panels/overlays draw opaque pixels, on top of apps.
    wallpaper->setBackgroundColor({0.0f, 0.0f, 0.0f, 0.0f});
    wallpaper->setFixedSize(10000, 10000);

    auto desktop = std::make_shared<FlexColumn>(std::vector<std::shared_ptr<Widget>>{
        std::make_shared<Spacer>(1, 1, true),
        taskbar,
        // Lift the floating bar clear of the very bottom edge.
        std::make_shared<Spacer>(1, 12)
    });
    // Stretch children to the column's width (the screen width). Without this the
    // taskbar row is laid out with the unbounded cross-axis sentinel (100000px),
    // so its flexible spacer expands to ~98000px and shoves the whole system tray
    // (clock, CPU, volume, …) far off the right edge of the screen.
    desktop->setCrossAxisAlignment(CrossAxisAlignment::Stretch);

    // NB: wallpaper_img_slot is intentionally NOT in this stack. The compositor
    // now draws the desktop wallpaper below all app windows (see VulkanCompositor::
    // setWallpaper); painting it here (shell surface, above apps) would cover them.
    // The slot stays wired to the Wallpaper service calls below (harmless no-ops on
    // a detached widget) so re-enabling shell-side rendering later is a one-liner.
    auto print_overlay = buildPrintWindow();
    auto ring_overlay = buildRingWindow();
    const EmojiWidgets emoji = buildEmoji();
    ctx.emoji_window = emoji.window;
    auto search_for = std::make_shared<std::string>();       // typed in the Start menu
    std::vector<SearchApp> start_apps;
    for (const auto& app : apps) start_apps.push_back({app.name, app.executable_path, app.identifier, app.icon_path});
    const StartWidgets start = buildStart(std::move(start_apps), bar, [search_for, search_portal](const std::string& typed) {
        *search_for = typed;
        search_portal->setVisibility(true);
    });
    start_menu = start.window;
    ctx.start_menu = start_menu;
    // Under the taskbar and the popups: a click next to them puts them away.
    auto behind = std::make_shared<BehindWidget>([start_menu, action_center, qs_panel, board = ctx.widgets.window] {
        for (const auto& w : std::initializer_list<std::shared_ptr<Widget>>{start_menu, action_center, qs_panel, board}) w->setVisibility(false);
    });
    behind->setVisibility(false);
    auto root_overlay = std::make_shared<StackWidget>(std::vector<std::shared_ptr<Widget>>{
        wallpaper, behind, desktop, start_menu, search_portal, qs_panel, action_center, ctx.widgets.window, snap.assist, bar.popup, snap.panel, vkb_anchor, fc_overlay, ch_overlay, cp_overlay, shortcuts_overlay, osd_overlay, notes_overlay, print_overlay, notices.cards, tu_overlay, pc_overlay, ring_overlay, emoji.window, bar.switcher, capture.preview, capture.area, capture.bar, capture.counting
    });
    root_overlay->setAlignment(Alignment::Center);

    // ── Keyboard: focus for the shell's popups, Esc to close, ↑/↓ in search ──
    // While a popup that can be used from the keyboard is open, the shell asks
    // the compositor for the keyboard (ShellOpcode::KeyboardGrab) — otherwise
    // typing after Super+Space went to the app underneath. Opening search puts
    // the cursor in its field.
    {
        const std::vector<std::shared_ptr<Widget>> kb_popups{
            search_portal, start_menu, action_center, qs_panel, ch_overlay, cp_overlay,
            notes_overlay, shortcuts_overlay, fc_overlay, print_overlay, pc_overlay, tu_overlay, ring_overlay, emoji.window, capture.bar, capture.area, snap.keys,
            ctx.widgets.window};
        auto grabbed = std::make_shared<bool>(false);
        auto search_was_open = std::make_shared<bool>(false);
        auto emoji_was_open = std::make_shared<bool>(false);
        auto fc_was_open = std::make_shared<bool>(false);
        // Taskbar theme state: design colours of its items, and the theme last applied.
        auto tb_design = std::make_shared<taskbar_theme::DesignMap>();
        auto tb_applied_dark = std::make_shared<int>(-1);   // -1: not yet applied
        // The three that open from the taskbar: one at a time.
        auto open_panel = std::make_shared<std::shared_ptr<Widget>>();
        XApplication::setOnFrame([quick = ctx.quick, calendar = ctx.calendar, start, behind, open_panel, qs_panel, search_for, kb_popups, grabbed, emoji, emoji_was_open, search_was_open, search_portal, search_input, search, action_center,
                                  fc_was_open, fc_overlay, fc_save_mode, fc_save_field, fc_back_btn,
                                  taskbar, start_row, start_btn, start_place, start_lit = std::make_shared<int>(-1), logo_on_dark, logo_on_light, bar, capture,
                                  tb_design, tb_applied_dark, snap, board = ctx.widgets]() {
            bar.frame();
            board.frame();
            snap.frame();
            capture.frame();
            for (const std::shared_ptr<Widget>& w : {start.window, quick.window, std::shared_ptr<Widget>(action_center), board.window}) {
                if (!w->isVisible() || w == *open_panel) continue;
                if (*open_panel) (*open_panel)->setVisibility(false);
                *open_panel = w;
                if (w == start.window) { start.opened(); (void)XApplication::focusWidget(start.input); }
                else if (w == quick.window) quick.opened();
                else if (w == board.window) { board.opened(); break; }    // (it comes in from the left)
                else calendar.opened();
                slideUp(w);
                break;
            }
            if (*open_panel && !(*open_panel)->isVisible()) open_panel->reset();
            behind->setVisibility(*open_panel != nullptr);
            quick.frame();
            // The taskbar follows the theme. Re-applied every frame in the light
            // theme (items such as window chips are rebuilt with dark-design
            // colours), once on the switch back to dark.
            const bool dark = g_shell_dark;
            const bool switched = *tb_applied_dark != static_cast<int>(dark);
            if (switched || !dark) {
                for (const auto& item : taskbar->children()) taskbar_theme::apply(item, dark, *tb_design);
                taskbar_theme::prune(*tb_design);
            }
            if (switched)   // the bar's own glass
                taskbar->setBackgroundColor(dark ? withAlpha(shellTheme().background, 0.88f)
                                                 : Color{0.96f, 0.96f, 0.97f, 0.88f});
            if (switched) {
                start_row->clearChildren();
                start_row->addChild(dark ? logo_on_dark : logo_on_light);
                *tb_applied_dark = static_cast<int>(dark);
            }
            {   // The start button lit (taskbar_theme::startLit); after the theme pass, which
                // would take its fill for a design colour.
                float px = 0, py = 0;
                XApplication::cursorPosition(px, py);
                const auto lit = taskbar_theme::startLit(start.window->isVisible(), start_place->under(px, py));
                if (static_cast<int>(lit) != *start_lit || !dark) {
                    if (lit == taskbar_theme::StartLit::Open) start_btn->setBackgroundColor(ThemeRole::AccentSubtle);
                    else start_btn->setBackgroundColor(lit == taskbar_theme::StartLit::None ? Color{0, 0, 0, 0}
                                                       : dark ? Color{1, 1, 1, 0.14f} : Color{0, 0, 0, 0.10f});
                    if (static_cast<int>(lit) != *start_lit) XApplication::requestFrame();
                    *start_lit = static_cast<int>(lit);
                }
            }

            const bool want = std::any_of(kb_popups.begin(), kb_popups.end(),
                                          [](const auto& w) { return w && w->isVisible(); });
            if (want != *grabbed && g_shell_xbus) {
                *grabbed = want;
                uint32_t on = want ? 1u : 0u;
                g_shell_xbus->Call("com.freebsdx.Shell", static_cast<uint32_t>(ShellOpcode::KeyboardGrab),
                                   {reinterpret_cast<const uint8_t*>(&on), sizeof(on)}, nullptr);
            }
            const bool search_open = search_portal->isVisible();
            if (search_open && !*search_was_open) {
                search.opened();
                (void)XApplication::focusWidget(search_input);
                if (!search_for->empty()) {
                    search_input->setText(std::exchange(*search_for, {}));
                    if (search_input->onChange()) search_input->onChange()(search_input->text());
                }
            }
            if (!search_open && *search_was_open) search.closed();
            noticesLookedAt(action_center->isVisible());
            *search_was_open = search_open;
            const bool emoji_open = emoji.window->isVisible();
            if (emoji_open && !*emoji_was_open) { emoji.opened(); (void)XApplication::focusWidget(emoji.input); }
            *emoji_was_open = emoji_open;
            // The picker opens ready for the keyboard: the name field when
            // saving; for opening, Tab goes from Back into the files.
            const bool fc_open = fc_overlay->isVisible();
            if (fc_open && !*fc_was_open) {
                if (*fc_save_mode) (void)XApplication::focusWidget(fc_save_field);
                else               (void)XApplication::focusWidget(fc_back_btn);
            }
            *fc_was_open = fc_open;
        });
        // Esc closes the topmost open popup (not the permission / Time's-up
        // cards: those need an answer) and cancels the file chooser. In search, ↓ / ↑
        // move through the results (Enter opens one).
        const std::vector<std::shared_ptr<Widget>> esc_order{
            emoji.window, shortcuts_overlay, notes_overlay, cp_overlay, ch_overlay, search_portal,
            start_menu, action_center, qs_panel, ctx.widgets.window};
        XApplication::setOnShortcut([esc_order, start, emoji, search_portal, search, fc_overlay, fc_cancel_btn, capture, snap, board = ctx.widgets](const InputMessage& in) {
            if (in.type_ != InputEventType::KeyPress || in.value_b_ == 0 || (in.modifiers_ & (2u | 4u | 8u)))
                return false;
            constexpr int kEsc = 1, kUp = 103, kDown = 108, kLeft = 105, kRight = 106, kEnter = 28, kPadEnter = 96, kMenu = 127, kF10 = 68;
            // The widgets board: arrows between widgets, Enter opens one, Menu (Shift+F10) its menu.
            if ((in.value_a_ == kUp || in.value_a_ == kDown || in.value_a_ == kLeft || in.value_a_ == kRight) &&
                board.move(in.value_a_ == kLeft ? -1 : in.value_a_ == kRight ? 1 : 0, in.value_a_ == kUp ? -1 : in.value_a_ == kDown ? 1 : 0))
                return true;
            if ((in.value_a_ == kEnter || in.value_a_ == kPadEnter) && board.enter()) return true;
            if ((in.value_a_ == kMenu || (in.value_a_ == kF10 && (in.modifiers_ & 1u))) && board.menu()) return true;
            if (in.value_a_ == kEsc) {
                if (capture.cancel()) return true;
                if (snap.cancel()) return true;
                if (fc_overlay->isVisible()) { fc_cancel_btn->click(); return true; }
                if (g_cancel_print && g_cancel_print()) return true;
                for (const auto& w : esc_order)
                    if (w && w->isVisible()) { w->setVisibility(false); return true; }
                return false;
            }
            if ((in.value_a_ == kUp || in.value_a_ == kDown || in.value_a_ == kLeft || in.value_a_ == kRight) &&
                snap.move(in.value_a_ == kLeft ? -1 : in.value_a_ == kRight ? 1 : 0, in.value_a_ == kUp ? -1 : in.value_a_ == kDown ? 1 : 0))
                return true;
            if ((in.value_a_ == kEnter || in.value_a_ == kPadEnter) && snap.enter()) return true;
            if (emoji.window->isVisible() && (in.value_a_ == kUp || in.value_a_ == kDown || in.value_a_ == kLeft || in.value_a_ == kRight)) {
                emoji.move(in.value_a_ == kLeft ? -1 : in.value_a_ == kRight ? 1 : 0, in.value_a_ == kUp ? -1 : in.value_a_ == kDown ? 1 : 0);
                return true;
            }
            if (start.window->isVisible() && (in.value_a_ == kUp || in.value_a_ == kDown || in.value_a_ == kLeft || in.value_a_ == kRight)) {
                start.move(in.value_a_ == kLeft ? -1 : in.value_a_ == kRight ? 1 : 0, in.value_a_ == kUp ? -1 : in.value_a_ == kDown ? 1 : 0);
                return true;
            }
            if ((in.value_a_ == kDown || in.value_a_ == kUp) && search_portal->isVisible()) {
                search.move(in.value_a_ == kDown);
                return true;
            }
            return false;
        });
    }

    return XApplication::Run(root_overlay, "/tmp/freebsdx.sock", false, true,
        [&ctx, clock_w, net_btn, search_portal, action_center, qs_wifi_switch, qs_bt_switch, qs_dnd_switch, qs_dark_switch, qs_bright_slider, qs_bright_val,
         qs_vol_slider, qs_vol_val, bt_btn, vol_btn, qp_conn_w, qp_ip_w, qp_signal_w, qp_disc_btn, rebuild_bt_devices, update_bt_ui, ws_pips, bar, snap,
         apps, load_tray, fc_overlay, fc_request_id, fc_current_path, fc_filter_mime, fc_save_mode, fc_title_w, fc_ok_btn, fc_save_field, fc_sel_w,
         fc_selected, ch_overlay, ch_entries, ch_list_col_ptr, ch_clear_btn, cp_overlay, cp_h, cp_s, cp_v, cp_recent, cp_swatch, cp_hex_lbl,
         cp_rgb_lbl, cp_h_lbl, cp_s_lbl, cp_v_lbl, update_cp, cp_copy_hex_btn, cp_copy_rgb_btn, cp_recent_row, rebuild_fc, update_battery,
         shortcuts_overlay, update_upd_btn, notes_overlay, update_cf_ui, update_kb_bl_ui, update_ap_ui, rebuild_aout, update_mic_mute_ui,
         update_reduce_motion_ui, update_nl_ui, ch_selected_text, ch_xform_status, update_wl_ui, update_monoaud_ui](XBusClient& xbus)
    {
        g_shell_xbus = &xbus;
        LOG_INFO("Shell connected to XBus. Starting status polling...");
        const bool session_begins = runAutostart();   // the session's compositor is up: launch login items
        // Sandboxed once this returns, like the apps (shell_sandbox.h).
        // FBX_NO_SANDBOX=1 keeps it out, for debugging.
        // Every app's icon read now: in the sandbox no path opens, and an icon first drawn
        // later (a pin read from the settings, an app started) was blank. (The drawing is
        // kept by its path; drawn at any size from it.)
        for (const auto& app : apps)
            if (app.icon_path.ends_with(".svg")) (void)fbx::xrender::ImageDecoder::decode(app.icon_path, 32, 32);
        fbx::xkit::signin::keepFaces();   // (Start's account picture: read in the folder after the sandbox)
        if (const char* no = std::getenv("FBX_NO_SANDBOX"); !(no && std::strcmp(no, "1") == 0))
            XApplication::sandboxShell();
        std::vector<SearchApp> all_apps;
        for (const auto& app : apps) all_apps.push_back({app.name, app.executable_path, app.identifier, app.icon_path});
        startShellSettings(session_begins, std::move(all_apps), [](const std::string& exec) {
            const auto id = g_app_ids.find(exec);
            if (id == g_app_ids.end() || !g_autostarted.contains(id->second)) launchApp(exec);
        });
        // The desktop's icons (#39): Files, on a surface of its own under the windows. Not
        // counted as opening Files. (A second one, the shell started again, is refused by
        // the compositor and ends.)
        for (const auto& [exec, id] : g_app_ids)
            if (id == "com.freebsdx.files") {
                if (!XBusClient::noteRequest("launch desktop") && fbx::xshell::sandbox::launch(exec, "desktop:") <= 0)
                    LOG_WARN("The desktop's icons couldn't be started");
                break;
            }
        // A first sign-in: the welcome (#41), until it's been seen ("welcome.done" set;
        // the compositor sets it for anyone who had settings before it).
        if (session_begins) {
            char key[32] = "welcome.done";
            xbus.Call("com.freebsdx.Configuration", 0x01, {reinterpret_cast<const uint8_t*>(key), sizeof(key)}, [](const XBusMessage& r) {
                if (r.payload_[0] != 0) return;
                for (const auto& [exec, id] : g_app_ids)
                    if (id == "com.freebsdx.welcome") { launchApp(exec); break; }
            });
        }
        // The workspace and the windows there are: after a crash, not none.
        xbus.Call("com.freebsdx.Shell", static_cast<uint32_t>(ShellOpcode::GetState), {}, nullptr);
        if (g_shell_again) LOG_INFO("Started again after a crash: picking the session up");
        loadRecentFiles();
        loadRecentQueries();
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
        loadAppUses();

        // Audio player for notification chime (kept alive for the session)
        auto audio = std::make_shared<AudioPlayer>(xbus);

        if (load_tray && *load_tray) (*load_tray)(0);

        // ── Updates: check once on connect ───────────────────────────────────
        xbus.Call("com.freebsdx.Update",
            static_cast<uint32_t>(UpdateOpcode::CheckForUpdates), {},
            [update_upd_btn](const XBusMessage& r) {
                UpdateAvailableState st{};
                std::memcpy(&st, r.payload_, sizeof(st));
                update_upd_btn(st.count_);
            });

        // ── Lock: fetch initial timeout to sync auto-lock toggle ──────────────
        xbus.Call("com.freebsdx.Lock",
            static_cast<uint32_t>(LockOpcode::GetTimeout), {},
            [](const XBusMessage& r) {
                LockTimeoutRequest rep{};
                std::memcpy(&rep, r.payload_, sizeof(rep));
                g_idle_lock_secs.store(rep.seconds_);        // (what Battery Saver puts back)
            });

        // ── Battery: fetch initial state ─────────────────────────────────────
        xbus.Call("com.freebsdx.Power",
            static_cast<uint32_t>(PowerOpcode::GetPowerState), {},
            [update_battery](const XBusMessage& r) {
                PowerState ps{};
                std::memcpy(&ps, r.payload_, sizeof(ps));
                (*update_battery)(ps);
            });

        // ── Notifications: those there are, and the muted apps ───────────────
        loadNotices();

        // ── Clipboard history: load initial entries ──────────────────────────
        auto rebuild_ch = std::make_shared<std::function<void()>>();
        *rebuild_ch = [ch_entries, ch_list_col_ptr, ch_overlay,
                       ch_selected_text, ch_xform_status, &xbus]() {
            auto lc_base = *ch_list_col_ptr;
            if (!lc_base) return;
            auto lc = std::dynamic_pointer_cast<FlexColumn>(lc_base);
            if (!lc) return;
            lc->clearChildren();

            if (ch_entries->empty()) {
                auto empty_lbl = std::make_shared<TextWidget>("No clipboard history", 13.0f);
                empty_lbl->setColor(ThemeRole::TextSecondary);
                empty_lbl->setPadding(16);
                lc->addChild(empty_lbl);
                return;
            }

            // Detect whether a clipboard entry is an image file path
            auto is_image_path = [](const std::string& t) -> bool {
                if (t.empty() || t[0] != '/') return false;
                if (t.find('\n') != std::string::npos) return false;
                const char* exts[] = { ".png", ".jpg", ".jpeg", ".gif",
                                       ".webp", ".bmp", nullptr };
                for (int i = 0; exts[i]; ++i) {
                    size_t el = std::strlen(exts[i]);
                    if (t.size() >= el &&
                        t.compare(t.size() - el, el, exts[i]) == 0)
                        return true;
                }
                return false;
            };

            for (const auto& [id, text] : *ch_entries) {
                std::string entry_text = text;
                auto paste_and_close = [entry_text, ch_overlay, ch_selected_text,
                                        ch_xform_status, &xbus]() {
                    *ch_selected_text = entry_text;
                    ch_xform_status->setText("");
                    char buf[256] = {};
                    std::strncpy(buf, entry_text.c_str(), sizeof(buf) - 1);
                    xbus.Call("com.freebsdx.Clipboard", 0x01,
                              {reinterpret_cast<const uint8_t*>(buf), sizeof(buf)},
                              [](const XBusMessage&){});
                    ch_overlay->setVisibility(false);
                };

                if (is_image_path(text)) {
                    // Render a thumbnail with the file path below it
                    auto thumb = std::make_shared<ImageWidget>(text);
                    thumb->setFixedSize(0, 100);
                    thumb->setFitMode(ImageFitMode::Contain);

                    auto path_lbl = std::make_shared<TextWidget>(
                        text.substr(text.rfind('/') + 1), 11.0f);
                    path_lbl->setColor(ThemeRole::TextSecondary);
                    path_lbl->setPadding(4);

                    auto card_col = std::make_shared<FlexColumn>(
                        std::vector<std::shared_ptr<Widget>>{ thumb, path_lbl });
                    card_col->setBackgroundColor(ThemeRole::Surface);

                    auto row = std::make_shared<ButtonWidget>(card_col, paste_and_close);
                    row->setPadding(0);
                    lc->addChild(row);
                } else {
                    // Plain text preview — first 60 chars, newlines → spaces
                    std::string preview;
                    size_t count = 0;
                    for (char c : text) {
                        if (count >= 60) { preview += "..."; break; }
                        preview += (c == '\n') ? ' ' : c;
                        ++count;
                    }
                    auto row = std::make_shared<ButtonWidget>(preview, paste_and_close);
                    row->setFixedSize(0, 42);
                    row->setPadding(14);
                    row->setFontSize(13.0f);
                    lc->addChild(row);
                }
            }
            // Keep the action-center clipboard panel in sync
        };

        // Wire Clear All button now that xbus is available
        ch_clear_btn->onClick([ch_entries, ch_list_col_ptr, ch_overlay, rebuild_ch, &xbus]() {
            xbus.Call("com.freebsdx.ClipboardHistory",
                      static_cast<uint32_t>(ClipboardHistoryOpcode::Clear), {},
                      [ch_entries, rebuild_ch](const XBusMessage&) {
                          ch_entries->clear();
                          if (*rebuild_ch) (*rebuild_ch)();
                      });
        });

        // Initial load of clipboard history
        auto load_ch_page = std::make_shared<std::function<void(uint32_t)>>();
        *load_ch_page = [ch_entries, rebuild_ch, load_ch_page, &xbus](uint32_t page) {
            ClipHistoryPageRequest req{};
            req.page_ = page;
            xbus.Call("com.freebsdx.ClipboardHistory",
                      static_cast<uint32_t>(ClipboardHistoryOpcode::GetPage),
                      {reinterpret_cast<const uint8_t*>(&req), sizeof(req)},
                      [page, ch_entries, rebuild_ch, load_ch_page](const XBusMessage& ack) {
                          ClipHistoryPage pg{};
                          std::memcpy(&pg, ack.payload_, sizeof(pg));
                          if (pg.valid_) {
                              pg.entry_.text_[sizeof(pg.entry_.text_) - 1] = '\0';
                              ch_entries->emplace_back(pg.entry_.id_,
                                                       std::string(pg.entry_.text_));
                          }
                          if (pg.has_more_ && *load_ch_page)
                              (*load_ch_page)(page + 1);
                          else if (*rebuild_ch)
                              (*rebuild_ch)();
                      });
        };
        (*load_ch_page)(0);

        auto reload_ch = std::make_shared<std::function<void()>>();
        *reload_ch = [ch_entries, load_ch_page]() {
            ch_entries->clear();
            if (*load_ch_page) (*load_ch_page)(0);
        };

        // ── Color picker: HSV→RGB helper and update lambda ────────────────────
        auto hsv_to_rgb = [](float h, float s, float v,
                             float& r, float& g, float& b) {
            float c = v * s;
            float x = c * (1.0f - std::fabs(std::fmod(h / 60.0f, 2.0f) - 1.0f));
            float m = v - c;
            if      (h < 60)  { r=c+m; g=x+m; b=m;   }
            else if (h < 120) { r=x+m; g=c+m; b=m;   }
            else if (h < 180) { r=m;   g=c+m; b=x+m; }
            else if (h < 240) { r=m;   g=x+m; b=c+m; }
            else if (h < 300) { r=x+m; g=m;   b=c+m; }
            else              { r=c+m; g=m;   b=x+m; }
        };

        *update_cp = [=, &hsv_to_rgb]() {
            float r = 0, g = 0, b = 0;
            hsv_to_rgb(*cp_h, *cp_s, *cp_v, r, g, b);

            // Swatch background
            cp_swatch->setBackgroundColor({r, g, b, 1.0f});

            // Hex label
            uint8_t ri = static_cast<uint8_t>(r * 255.0f);
            uint8_t gi = static_cast<uint8_t>(g * 255.0f);
            uint8_t bi = static_cast<uint8_t>(b * 255.0f);
            char hex[8];
            std::snprintf(hex, sizeof(hex), "#%02X%02X%02X", ri, gi, bi);
            cp_hex_lbl->setText(hex);

            // RGB label
            char rgb_buf[32];
            std::snprintf(rgb_buf, sizeof(rgb_buf), "rgb(%d, %d, %d)", ri, gi, bi);
            cp_rgb_lbl->setText(rgb_buf);

            // Slider labels
            char hlbl[12], slbl[12], vlbl[12];
            std::snprintf(hlbl, sizeof(hlbl), "H %3d", static_cast<int>(*cp_h));
            std::snprintf(slbl, sizeof(slbl), "S %3d%%", static_cast<int>(*cp_s * 100));
            std::snprintf(vlbl, sizeof(vlbl), "V %3d%%", static_cast<int>(*cp_v * 100));
            cp_h_lbl->setText(hlbl);
            cp_s_lbl->setText(slbl);
            cp_v_lbl->setText(vlbl);
        };

        // Initialise display with default values
        (*update_cp)();

        // Copy HEX to clipboard
        cp_copy_hex_btn->onClick([cp_h, cp_s, cp_v, cp_recent, cp_recent_row,
                                  &xbus, &hsv_to_rgb]() {
            float r = 0, g = 0, b = 0;
            hsv_to_rgb(*cp_h, *cp_s, *cp_v, r, g, b);
            uint8_t ri = static_cast<uint8_t>(r * 255.0f);
            uint8_t gi = static_cast<uint8_t>(g * 255.0f);
            uint8_t bi = static_cast<uint8_t>(b * 255.0f);
            char hex[8];
            std::snprintf(hex, sizeof(hex), "#%02X%02X%02X", ri, gi, bi);

            // Write to clipboard
            xbus.Call("com.freebsdx.Clipboard", 0x01,
                      {reinterpret_cast<const uint8_t*>(hex), std::strlen(hex) + 1},
                      [](const XBusMessage&){});

            // Add to recent
            std::array<float,3> col = {r, g, b};
            auto it = std::find(cp_recent->begin(), cp_recent->end(), col);
            if (it != cp_recent->end()) cp_recent->erase(it);
            cp_recent->insert(cp_recent->begin(), col);
            if (cp_recent->size() > 8) cp_recent->resize(8);

            // Rebuild recent swatches
            cp_recent_row->clearChildren();
            for (const auto& c : *cp_recent) {
                auto sw = std::make_shared<FlexRow>();
                sw->setFixedSize(24, 24);
                sw->setBackgroundColor({c[0], c[1], c[2], 1.0f});
                cp_recent_row->addChild(sw);
            }
        });

        // Copy RGB to clipboard
        cp_copy_rgb_btn->onClick([cp_h, cp_s, cp_v, &xbus, &hsv_to_rgb]() {
            float r = 0, g = 0, b = 0;
            hsv_to_rgb(*cp_h, *cp_s, *cp_v, r, g, b);
            uint8_t ri = static_cast<uint8_t>(r * 255.0f);
            uint8_t gi = static_cast<uint8_t>(g * 255.0f);
            uint8_t bi = static_cast<uint8_t>(b * 255.0f);
            char rgb_buf[32];
            std::snprintf(rgb_buf, sizeof(rgb_buf), "rgb(%d, %d, %d)", ri, gi, bi);

            xbus.Call("com.freebsdx.Clipboard", 0x01,
                      {reinterpret_cast<const uint8_t*>(rgb_buf), std::strlen(rgb_buf) + 1},
                      [](const XBusMessage&){});
        });

        // ── Broadcasts → dispatchShellBroadcast (shell_broadcast.cc) ──
        // The handles it needs that weren't in ctx yet, copied in at the point
        // where the former lambda captured them, so it sees the same values.
        ctx.ch_overlay = ch_overlay;
        ctx.ch_entries = ch_entries;
        ctx.ch_list_col_ptr = ch_list_col_ptr;
        ctx.rebuild_ch = rebuild_ch;
        ctx.reload_ch = reload_ch;
        ctx.cp_overlay = cp_overlay;
        ctx.search_portal = search_portal;
        ctx.action_center = action_center;
        ctx.ws_pips = ws_pips;
        ctx.bar = bar;
        ctx.snap = snap;
        ctx.apps = apps;
        ctx.net_btn = net_btn;
        ctx.update_reduce_motion_ui = update_reduce_motion_ui;
        ctx.qs_wifi_switch = qs_wifi_switch;
        ctx.qs_bt_switch = qs_bt_switch;
        ctx.bt_btn = bt_btn;
        ctx.qs_dark_switch = qs_dark_switch;
        ctx.fc_overlay = fc_overlay;
        ctx.fc_request_id = fc_request_id;
        ctx.fc_current_path = fc_current_path;
        ctx.fc_filter_mime = fc_filter_mime;
        ctx.fc_save_mode = fc_save_mode;
        ctx.fc_title_w = fc_title_w;
        ctx.fc_ok_btn = fc_ok_btn;
        ctx.fc_save_field = fc_save_field;
        ctx.fc_sel_w = fc_sel_w;
        ctx.fc_selected = fc_selected;
        ctx.rebuild_fc = rebuild_fc;
        ctx.audio = audio;
        ctx.shortcuts_overlay = shortcuts_overlay;
        ctx.qs_dnd_switch = qs_dnd_switch;
        ctx.notes_overlay = notes_overlay;
        ctx.update_monoaud_ui = update_monoaud_ui;
        xbus.OnBroadcast([&ctx](const XBusMessage& msg) { dispatchShellBroadcast(ctx, msg); });

        // Once a second, on the UI thread (a widget changed from another one, while it's
        // being drawn, crashed the shell).
        const auto every_second = [&xbus, clock_w, net_btn, qp_conn_w, qp_ip_w, qp_signal_w, qp_disc_btn, qs_wifi_switch, qs_bright_slider, qs_bright_val,
                                   qs_vol_slider, qs_vol_val, vol_btn, qs_bt_switch, bt_btn, qs_dark_switch, update_upd_btn, update_battery, update_wl_ui](uint32_t tick) {
            const auto ask = [&xbus](const char* service, auto op, std::function<void(const XBusMessage&)> then) { xbus.Call(service, static_cast<uint32_t>(op), {}, std::move(then)); };
            const std::time_t now = std::time(nullptr);
            std::tm at{};
            ::localtime_r(&now, &at);
            char ts[16];
            std::strftime(ts, sizeof(ts), XApplication::hour12() ? "%I:%M %p" : "%H:%M", &at);
            clock_w->setText(ts);
            shellSettingsSecond();

            ask("com.freebsdx.Network", NetworkOpcode::GetStatus, [net_btn, qp_conn_w, qp_ip_w, qp_signal_w, qp_disc_btn, qs_wifi_switch](const XBusMessage& r) {
                NetworkStatus n{};
                std::memcpy(&n, r.payload_, sizeof(n));
                const bool wifi = n.is_connected_ && n.current_ssid_[0];
                const std::string name = wifi ? n.current_ssid_ : "Ethernet", bars = wifi ? signalBars(n.signal_strength_) : ICON_NETWORK;
                net_btn->setText(!n.is_connected_ ? ICON_BLOCK : bars.empty() ? name : wifi ? bars + " " + name : bars);
                net_btn->setAccessibilityLabel(!n.is_connected_ ? "Not connected" : "Connected: " + name);
                qp_conn_w->setText(n.is_connected_ ? ICON_DOT " " + name : ICON_RING " Not connected");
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
                vol_btn->setText(s.muted_ ? ICON_MUTE : ICON_VOLUME);
            });
            ask("com.freebsdx.Bluetooth", BluetoothOpcode::GetState, [qs_bt_switch, bt_btn](const XBusMessage& r) {
                BluetoothState s{};
                std::memcpy(&s, r.payload_, sizeof(s));
                qs_bt_switch->setValue(s.enabled_ != 0);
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
                    if (s.battery_state_ == 1) g_last_batt_warned.store(100);      // charging: warned anew
                    if (s.battery_state_ != 0) return;
                    const int left = static_cast<int>(s.battery_life_), warned = g_last_batt_warned.load();
                    if (!((left <= 5 && warned > 5) || (left <= 10 && warned > 10) || (left <= 20 && warned > 20))) return;
                    g_last_batt_warned.store(left);
                    postNotice("Battery", std::format("Battery low: {}%", left), left <= 5 ? "Plug in now, or the computer shuts down." : "Plug in soon.");
                });
            }
            if (g_dnd_suppressed_count && !g_dnd) {                  // Do Not Disturb is over
                const uint32_t count = g_dnd_suppressed_count.exchange(0);
                std::string from;
                {
                    std::lock_guard<std::mutex> lk(g_dnd_digest_mtx);
                    for (const auto& [app, _] : g_dnd_suppressed_apps) from += (from.empty() ? "From " : ", ") + app;
                    g_dnd_suppressed_apps.clear();
                }
                noticeHere("System", std::to_string(count) + (count == 1 ? " notification" : " notifications") + " while Do Not Disturb was on",
                           from.empty() ? "They're in the list." : from);
            }

            // Programs that ended, and how.
            std::vector<std::string> crashed;
            {
                std::lock_guard<std::mutex> lk(g_child_pids_mtx);
                // Apps exit as children of the launcher, which reports them; login items
                // (started before the sandbox) are our own.
                std::vector<std::pair<pid_t, int>> gone = fbx::xshell::sandbox::exited();
                int how = 0;
                for (pid_t p; (p = waitpid(-1, &how, WNOHANG)) > 0;) gone.emplace_back(p, how);
                for (const auto& [pid, status] : gone) {
                    const auto it = g_child_pids.find(pid);
                    if (it == g_child_pids.end()) continue;
                    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) crashed.push_back(it->second);
                    g_child_pids.erase(it);
                }
            }
            for (const auto& name : crashed) postNotice("System", "App crashed: " + name, "The application exited unexpectedly.");

            if (tick % 3600 == 0) {
                ask("com.freebsdx.Disk", DiskOpcode::ListZpools, [](const XBusMessage& r) {
                    ZpoolListPage pg{};
                    std::memcpy(&pg, r.payload_, sizeof(pg));
                    const uint64_t total = pg.pool_.used_bytes_ + pg.pool_.free_bytes_;
                    if (!pg.count_ || !total) return;
                    const int used = static_cast<int>(pg.pool_.used_bytes_ / (total / 100 + 1));
                    const std::string name(pg.pool_.name_, ::strnlen(pg.pool_.name_, sizeof(pg.pool_.name_)));
                    if (used < 85) g_warned_disks.erase(name);
                    else if (used >= 90 && g_warned_disks.insert(name).second) postNotice("Storage", "Little room left on " + name, std::format("{}% of it is used.", used));
                });
                ask("com.freebsdx.Update", UpdateOpcode::CheckForUpdates, [update_upd_btn](const XBusMessage& r) {
                    UpdateAvailableState s{};
                    std::memcpy(&s, r.payload_, sizeof(s));
                    update_upd_btn(s.count_);
                });
            }
        };
        std::thread([every_second] {
            auto waiting = std::make_shared<std::atomic<bool>>(false);   // one at a time, if the UI is busy
            for (uint32_t tick = 1;; ++tick) {
                if (g_freeze_for_test.exchange(false))
                    XApplication::post([] { std::cerr << "[xshell] Frozen, for a test\n"; for (;;) ::pause(); });
                if (!waiting->exchange(true))
                    XApplication::post([every_second, waiting, tick] { waiting->store(false); every_second(tick); });
                std::this_thread::sleep_for(std::chrono::seconds(1));
            }
        }).detach();
    }, /*transparent_bg=*/true);
}
