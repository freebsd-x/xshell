// Test-only definitions of the file-scope state that shell_panels.cc borrows
// from main.cc. In the real binary these live in main.cc (promoted from
// static to external linkage during the Phase-2 globals-promotion). Here they
// are inert defaults + no-op persistence helpers so the panel builders can be
// linked and constructed without the full shell/XBus/Vulkan process.

#include "shell_panels.h"
#include "xshell/shell_sandbox.h"

// ── Promoted globals ─────────────────────────────────────────────────────────
XBusClient* g_shell_xbus;
bool g_dnd;
uint32_t g_accent_idx;
std::vector<std::pair<std::string,std::string>> g_recent_files;
std::array<std::string, kNumClipSlots> g_clip_slots;
std::atomic<uint32_t> g_idle_ticks;
std::atomic<uint32_t> g_idle_lock_secs;
std::string g_wifi_ssid;
bool g_dnd_sched_on;
int  g_dnd_sched_start;
int  g_dnd_sched_end;
bool g_ns_sched_on;
int  g_ns_sched_start;
int  g_ns_sched_end;
int g_theme_preset;
bool g_bat_saver;
uint32_t g_bat_saver_prev_lock;
int  g_keymap_idx;
std::array<uint32_t, 24> g_app_hourly;
std::string g_scratch_note;
std::vector<PomoLogEntry> g_pomo_log;
std::mutex g_pomo_log_mtx;
std::function<void(const AppTimeLimitReached&)> g_show_times_up;
std::function<void(const AppSandboxConsentRequest&)> g_show_consent;

// ── Persistence / launch helpers (no-ops in tests) ───────────────────────────
void saveWpRotate() noexcept {}
void saveAppHeatmap() noexcept {}
void saveSession() noexcept {}
std::string signalBars(int32_t) noexcept { return {}; }
void launchApp(const std::string&, const std::string&) noexcept {}
bool g_shell_dark = true;
void noticeHere(const std::string&, const std::string&, const std::string&) {}
void postNotice(const std::string&, const std::string&, const std::string&, const std::string&, const std::string&, std::vector<std::pair<std::string, std::function<void()>>>) {}
void openPath(const std::string&) {}
int fbx::xshell::sandbox::openFile(const std::string&) noexcept { return -1; }
fbx::xshell::sandbox::Room fbx::xshell::sandbox::roomAt(const std::string&) noexcept { return {}; }
bool fbx::xshell::sandbox::list(const std::string&, std::vector<fbx::xshell::sandbox::Entry>&) noexcept { return false; }
bool fbx::xshell::sandbox::exists(const std::string&) noexcept { return false; }
bool fbx::xshell::sandbox::isDir(const std::string&) noexcept { return false; }
std::vector<std::string> fbx::xshell::sandbox::drivesIn(const std::string&) noexcept { return {}; }
std::string fbx::xshell::sandbox::statePath(std::string_view) noexcept { return {}; }
void noticeAsks(const std::string&, const std::string&, const std::string&, std::vector<std::pair<std::string, std::function<void()>>>) {}
void openIn(const std::string&, const std::string&) {}

namespace fbx::xshell::sandbox {
std::string readState(std::string_view) noexcept { return {}; }
bool writeState(std::string_view, std::string_view) noexcept { return true; }
}
