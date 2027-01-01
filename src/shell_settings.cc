// What's set for the desktop in Settings and is the shell's to do: opening what was open the
// last time, another wallpaper now and then, and who may interrupt Do Not Disturb. They're
// in the configuration ("shell.…"); the compositor tells when one changes.
#include "shell_panels.h"
#include "shell_windows.h"
#include "xshell/shell_sandbox.h"

#include <algorithm>
#include <charconv>
#include <cstring>
#include <filesystem>
#include <format>
#include <set>
#include <sstream>
#include <unistd.h>

namespace sandbox = fbx::xshell::sandbox;


namespace {

constexpr uint32_t kGet = 0x01, kSet = 0x02, kChanged = 0x03;
constexpr int kStill = 20;                           // seconds the windows stay as they are, before they're kept

std::vector<std::string> linesOf(const char* state) {
    std::vector<std::string> out;
    std::istringstream in(sandbox::readState(state));
    for (std::string l; std::getline(in, l);) out.push_back(l);
    return out;
}
int number(const std::string& s, int otherwise) {
    int n = otherwise;
    return std::from_chars(s.data(), s.data() + s.size(), n).ec == std::errc{} ? n : otherwise;
}
std::string joined(const std::vector<std::string>& all, char between) {
    std::string s;
    for (const auto& one : all) { if (one.empty()) continue; if (!s.empty()) s += between; s += one; }
    return s;
}
void set(const char* key, const std::string& value) {
    ConfigValue kv{};
    if (!g_shell_xbus || value.size() >= sizeof(kv.value_)) return;
    std::strncpy(kv.key_, key, sizeof(kv.key_) - 1);
    std::strncpy(kv.value_, value.c_str(), sizeof(kv.value_) - 1);
    g_shell_xbus->Call("com.freebsdx.Configuration", kSet, {reinterpret_cast<const uint8_t*>(&kv), sizeof(kv)}, nullptr);
}
template <typename T>
void tell(const char* service, uint32_t op, const T& what) {
    if (g_shell_xbus) g_shell_xbus->Call(service, op, {reinterpret_cast<const uint8_t*>(&what), sizeof(what)}, nullptr);
}

struct Kept {
    std::function<void(const std::string& id, const std::vector<std::string>& files)> open;
    // What was open
    bool restore = false, first = false;             // first: the session has only begun
    std::vector<std::string> windows, kept;          // the apps with a window now; those in the file
    int still = 0;
    // The wallpaper
    bool rotate = false;
    int every = 1800, left = 0;
    std::string folder;
    std::vector<std::string> pictures;
    size_t at = 0;

    // The daily look for updates: on unless switched off; a notice only for what it finds, not
    // for what somebody is looking at in Settings.
    bool updates = true, looking = false;

    void heard(const std::string& key, const std::string& v) {
        if (key == "shell.updates") { updates = v != "0"; return; }
        if (key == "shell.restore") {
            restore = v == "1";
            if (std::exchange(first, false) && restore) again();
        } else if (key == "shell.rotate") {
            const size_t a = v.find('|'), b = a == v.npos ? a : v.find('|', a + 1);
            if (b == v.npos) return;
            const bool was = rotate;
            rotate = v[0] == '1';
            every = std::max(60, number(v.substr(a + 1, b - a - 1), 1800));
            const std::string now = v.substr(b + 1);
            if (now != folder) at = 0;
            folder = now;
            left = !was && rotate && !first_look ? 0 : every;       // (turned on just now: the first at once)
            look();
        }
        first_look = first_look && key != "shell.rotate";
    }
    bool first_look = true;

    // What was open in the last session: each program with the files it had, and the apps that
    // had none, once.
    void again() {
        g_shell_xbus->Call("com.freebsdx.OpenFiles", static_cast<uint32_t>(OpenFilesOpcode::Last), {}, [this, apps = kept](const XBusMessage& m) {
            uint32_t size = 0;
            std::memcpy(&size, m.payload_, sizeof(size));
            const auto fd = g_shell_xbus->takeIncomingFd();
            std::string text(fd ? size : 0, '\0');
            if (!text.empty() && ::pread(fd.get(), text.data(), text.size(), 0) != static_cast<ssize_t>(text.size())) text.clear();
            std::set<std::string> opened;
            std::istringstream in(text);
            for (std::string line; std::getline(in, line);) {
                std::vector<std::string> parts;
                std::istringstream cut(line);
                for (std::string one; std::getline(cut, one, '\t');) parts.push_back(one);
                if (parts.size() < 2) continue;
                opened.insert(parts[0]);
                open(parts[0], {parts.begin() + 1, parts.end()});
            }
            for (const auto& id : apps) if (!opened.contains(id)) open(id, {});
        });
    }

    void look() {
        pictures.clear();
        if (!rotate || folder.empty()) return;
        std::vector<sandbox::Entry> entries;         // (read-only, through the sandbox)
        sandbox::list(folder, entries);
        for (const auto& e : entries) {
            auto ext = std::filesystem::path(e.name).extension().string();
            for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (e.is_file && (ext == ".png" || ext == ".jpg" || ext == ".jpeg")) pictures.push_back(folder + "/" + e.name);
        }
        std::ranges::sort(pictures);
    }
    void second() {
        // (Kept only once they've stayed: at the end of a session they go one after another.)
        if (restore && windows != kept && ++still >= kStill) {
            still = 0;
            kept = windows;
            std::string s = "1\n";
            for (const auto& id : kept) s += id + "\n";
            sandbox::writeState("session", s);
        }
        if (!rotate || --left > 0) return;
        left = every;
        look();                                      // (there may be others by now)
        if (pictures.size() < 2) return;
        at = (at + 1) % pictures.size();
        WallpaperSetRequest r{};
        if (pictures[at].size() >= sizeof(r.path_)) return;
        std::strncpy(r.path_, pictures[at].c_str(), sizeof(r.path_) - 1);
        tell("com.freebsdx.Wallpaper", static_cast<uint32_t>(WallpaperOpcode::SetWallpaper), r);
        sandbox::writeState("wp-rotate", std::format("{}\n{}\n{}\n{}\n", 1, every, folder, at));
    }

    // Set in the panels there were before: carried over, once.
    void before(const std::string& key, const std::function<const std::string&(const std::string&)>& exec_to_id) {
        if (key == "shell.restore") {
            const auto l = linesOf("session");
            set(key.c_str(), !l.empty() && l[0] == "1" ? "1" : "0");
            for (auto& one : kept) if (const std::string& id = exec_to_id(one); !id.empty()) one = id;
        } else if (key == "shell.interrupt") {
            if (const auto l = linesOf("dnd-exceptions"); !l.empty()) set(key.c_str(), joined(l, ','));
            // The same evening, the same morning: by the compositor now.
            if (const auto l = linesOf("dnd-sched"); l.size() >= 3 && l[0] == "1") {
                NotifSchedule s{};
                s.enabled_ = 1;
                s.start_hour_ = static_cast<uint32_t>(std::clamp(number(l[1], 22), 0, 23));
                s.end_hour_ = static_cast<uint32_t>(std::clamp(number(l[2], 7), 0, 23));
                s.allow_alarms_ = 1;
                tell("com.freebsdx.NotifSchedule", static_cast<uint32_t>(NotifScheduleOpcode::SetSchedule), s);
                sandbox::writeState("dnd-sched", "0\n");
            }
        } else if (const auto l = linesOf("wp-rotate"); key == "shell.rotate" && l.size() >= 3) {
            set(key.c_str(), std::format("{}|{}|{}", l[0] == "1" ? 1 : 0, number(l[1], 1800), l[2]));
        }
    }
};
Kept& kept() { static Kept k; return k; }

}  // namespace

namespace { const auto g_all = std::make_shared<std::vector<SearchApp>>(); }
void shellSettingsApps(std::vector<SearchApp> apps) { *g_all = std::move(apps); }

void startShellSettings(bool first, std::vector<SearchApp> apps, std::function<void(const std::string& exec, const std::vector<std::string>& files)> open) {
    if (!g_shell_xbus) return;
    Kept& k = kept();
    const auto all = g_all;
    *all = std::move(apps);
    k.first = first;
    k.open = [all, open = std::move(open)](const std::string& id, const std::vector<std::string>& files) {
        const auto it = std::ranges::find(*all, id, &SearchApp::id);
        if (it != all->end()) open(it->exec, files);
    };
    auto session = linesOf("session");
    if (!session.empty()) k.kept.assign(session.begin() + 1, session.end());
    if (const auto l = linesOf("wp-rotate"); l.size() >= 4) k.at = static_cast<size_t>(std::max(0, number(l[3], 0)));
    for (const char* key : {"shell.restore", "shell.interrupt", "shell.rotate", "shell.updates"}) {
        char asked[256]{};
        std::strncpy(asked, key, sizeof(asked) - 1);
        g_shell_xbus->Call("com.freebsdx.Configuration", kGet, {reinterpret_cast<const uint8_t*>(asked), sizeof(asked)}, [key = std::string(key), all](const XBusMessage& m) {
            const char* v = reinterpret_cast<const char*>(m.payload_);
            const std::string value(v, ::strnlen(v, sizeof(ConfigValue{}.value_)));
            if (!value.empty()) { kept().heard(key, value); return; }
            kept().before(key, [all](const std::string& exec) -> const std::string& {
                static const std::string none;
                const auto it = std::ranges::find(*all, exec, &SearchApp::exec);
                return it == all->end() ? none : it->id;
            });
        });
    }
    // Apps to start with the desktop, chosen in the notifications panel there was.
    if (const auto ids = linesOf("startup-apps"); !ids.empty()) {
        for (const auto& id : ids) {
            const auto it = std::ranges::find(*all, id, &SearchApp::id);
            if (it == all->end()) continue;
            LoginItemRequest r{};
            std::strncpy(r.app_name_, it->name.c_str(), sizeof(r.app_name_) - 1);
            r.enabled_ = 1;
            tell("com.freebsdx.LoginItems", static_cast<uint32_t>(LoginItemOpcode::SetItem), r);
            if (first) k.open(id, {});                   // (the login items have been started)
        }
        sandbox::writeState("startup-apps", "");
    }
}

void shellSettingChanged(const XBusMessage& m) {
    if (m.opcode_ != kChanged) return;
    ConfigValue kv{};
    std::memcpy(&kv, m.payload_, sizeof(kv));
    const std::string key(kv.key_, ::strnlen(kv.key_, sizeof(kv.key_))), value(kv.value_, ::strnlen(kv.value_, sizeof(kv.value_)));
    if (g_pins_changed && key.starts_with("shell.pinned")) {
        size_t i = 0;
        if (key.size() > 13 && key[12] == '.') i = static_cast<size_t>(std::atoi(key.c_str() + 13));
        if (key == "shell.pinned" || (i > 0 && i < 20)) g_pins_changed(i, value);
    }
    kept().heard(key, value);
}

void shellSettingsWindows(const std::vector<fbx::xshell::bar::Win>& windows) {
    std::vector<std::string> now;
    for (const auto& w : windows)
        if (!w.app.empty() && std::ranges::find(now, w.app) == now.end()) now.push_back(w.app);
    std::ranges::sort(now);
    Kept& k = kept();
    if (now == k.windows) return;
    k.windows = std::move(now);
    k.still = 0;
}

void shellSettingsSecond() { kept().second(); }

void lookForUpdates() {
    if (!g_shell_xbus || !kept().updates) return;
    g_shell_xbus->Call("com.freebsdx.PkgUpdates", static_cast<uint32_t>(PkgOpcode::LookDaily), {}, [](const XBusMessage& m) {
        DesktopUpdateState s{};
        std::memcpy(&s, m.payload_, sizeof(s));
        if (s.state_ == DesktopUpdate::Checking) kept().looking = true;
    });
}

void updateState(const XBusMessage& m) {
    if (m.opcode_ != static_cast<uint32_t>(PkgOpcode::DesktopChanged) || !kept().looking) return;
    DesktopUpdateState s{};
    std::memcpy(&s, m.payload_, sizeof(s));
    if (s.state_ == DesktopUpdate::Checking) return;
    kept().looking = false;
    if (s.state_ != DesktopUpdate::Available) return;
    const std::string version(s.available_, ::strnlen(s.available_, sizeof(s.available_)));
    postNotice("Updates", version.empty() ? fbx::xkit::tr("Security updates for FreeBSD") : fbx::xkit::tr("A new version of FreeBSD-X"),
               fbx::xkit::tr("Click to install it in Settings."), "com.freebsdx.settings", "updates");
}
