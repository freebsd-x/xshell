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
#include "shell_tiles.h"
#include "shell_taskbar_theme.h"
#include "shell_popup_keys.h"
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
std::mutex               g_child_pids_mtx;
std::map<pid_t, std::string> g_child_pids; // pid → display name (capped at 64)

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

// (The quick-settings tile shapes: shell_tiles.h. The taskbar's theme, the Start button's
// place and slideUp: shell_taskbar_theme.h.)

// Started anew after a crash, in a session that goes on (the desktop sets FBX_SHELL_AGAIN).
static bool g_shell_again = false;
// A test's (FBX_UI_DUMP=1): SIGUSR2 freezes the UI thread, as a bug might, to see the desktop
// find out (ShellOpcode::Alive) and start another shell.
std::atomic<bool> g_freeze_for_test{false};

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
    // (shell_popup_keys.cc)
    const std::vector<std::shared_ptr<Widget>> kb_popups{
        search_portal, start_menu, action_center, qs_panel, ch_overlay, cp_overlay,
        notes_overlay, shortcuts_overlay, fc_overlay, print_overlay, pc_overlay, tu_overlay, ring_overlay, emoji.window, capture.bar, capture.area, snap.keys,
        ctx.widgets.window};
    const std::vector<std::shared_ptr<Widget>> esc_order{
        emoji.window, shortcuts_overlay, notes_overlay, cp_overlay, ch_overlay, search_portal,
        start_menu, action_center, qs_panel, ctx.widgets.window};
    installPopupKeys(ctx, {start, behind, search_for, emoji, search, action_center, fc, taskbar, start_row, start_btn, start_place,
                           logo_on_dark, logo_on_light, bar, capture, snap, kb_popups, esc_order});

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

        // ── Clipboard history: load initial entries ── (shell_clipboard.cc)
        const ClipboardLoaders ch_load = wireClipboardHistory({ch_entries, ch_list_col_ptr, ch_clear_btn, ch_selected_text, ch_xform_status, ch_overlay}, xbus);
        auto rebuild_ch = ch_load.rebuild;
        auto reload_ch = ch_load.reload;

        // ── Color picker: its display and Copy buttons ── (shell_color_picker.cc)
        wireColorPicker({cp_h, cp_s, cp_v, cp_recent, update_cp, cp_swatch, cp_hex_lbl, cp_rgb_lbl, cp_h_lbl, cp_s_lbl, cp_v_lbl,
                         cp_recent_row, cp_copy_hex_btn, cp_copy_rgb_btn, cp_overlay}, xbus);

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

        // Once a second, on the UI thread: the clock, the status of the network, theme, brightness,
        // sound and Bluetooth, and the notices that come of them. (shell_every_second.cc)
        startEverySecond(xbus, {clock_w, net_btn, qp_conn_w, qp_ip_w, qp_signal_w, qp_disc_btn, qs_wifi_switch, qs_bright_slider,
                                qs_bright_val, qs_vol_slider, qs_vol_val, vol_btn, qs_bt_switch, bt_btn, qs_dark_switch,
                                update_upd_btn, update_battery, update_wl_ui});
    }, /*transparent_bg=*/true);
}
