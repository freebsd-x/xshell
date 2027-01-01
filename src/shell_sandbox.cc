#include "xshell/shell_sandbox.h"

#include "shared/user_env.h"
#include "xshell/app_discovery.h"

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <poll.h>
#include <sstream>
#include <sys/param.h>
#include <sys/mount.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __FreeBSD__
#include <sys/capsicum.h>
#include <sys/sysctl.h>
#endif

extern "C" char** environ;

namespace fbx::xshell::sandbox {
namespace {

// ---- the launcher -----------------------------------------------------------
//
// Messages on a SOCK_SEQPACKET pair (one message each):
//   shell → launcher   "L" exec_path '\0' file_path
//                      "A": look for the apps again
//                      "B": the second screen's taskbar (this program, --second-bar)
//   launcher → shell   "P<pid>" (started) or "E" (refused or failed)
//                      "D" identifier, name, executable, bundle, icon, each with a
//                      '\0' (an app there is), and "Z" after the last
//                      "X<pid> <wait status> <0|1>" (an app it started exited;
//                      1: the system ended it, as memory had run out)

constexpr size_t kMostApp = 8192;                  // (a "D" message)
int g_launcher = -1;                              // the shell's end
std::mutex g_launch_mtx;
std::vector<Exit> g_exits;       // read while waiting for a "P"

bool parseExit(const char* m, size_t n, Exit& out) {
    if (n < 2 || m[0] != 'X') return false;
    std::string s(m + 1, n - 1);
    long pid = 0, st = 0;
    int no_memory = 0;
    if (std::sscanf(s.c_str(), "%ld %ld %d", &pid, &st, &no_memory) != 3) return false;
    out = {static_cast<pid_t>(pid), static_cast<int>(st), no_memory != 0};
    return true;
}

// The kernel's messages; "" where they can't be read. (Not from inside the sandbox.)
std::string kernelMessages() {
    std::string out;
#ifdef __FreeBSD__
    size_t n = 0;
    if (::sysctlbyname("kern.msgbuf", nullptr, &n, nullptr, 0) != 0) return out;
    out.resize(n + 4096);                         // (more may be written meanwhile)
    n = out.size();
    if (::sysctlbyname("kern.msgbuf", out.data(), &n, nullptr, 0) != 0) n = 0;
    out.resize(n);
#endif
    return out;
}

void sendText(int fd, const std::string& s) {
    (void)::send(fd, s.data(), s.size(), MSG_EOR);
}

// The launcher's loop: single-threaded, outside the sandbox. It starts only
// the apps it found itself, so a shell that was taken over can't make it run
// anything else.
constexpr size_t kMostRequest = 16384;           // bytes of what the launcher is asked
[[noreturn]] void launcherMain(int fd) {
    std::map<std::string, std::string> apps;      // executable → identifier
    const auto look = [&apps](const std::function<void(const AppMetadata&)>& each) {
        apps.clear();
        for (const auto& folder : AppDiscoveryService::appsFolders())
            for (const auto& a : AppDiscoveryService::discoverApps(folder)) {
                if (a.executable_path.empty()) continue;
                apps[a.executable_path] = a.identifier;
                if (each) each(a);
            }
    };
    look({});
    // This program, for the second screen's taskbar (nothing else is started by "B").
    std::string self;
#ifdef __FreeBSD__
    {
        char path[1024];
        size_t len = sizeof(path);
        const int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PATHNAME, -1};
        if (::sysctl(mib, 4, path, &len, nullptr, 0) == 0 && len > 1) self.assign(path, ::strnlen(path, len));
    }
#endif

    std::vector<char> buf(kMostRequest);
    for (;;) {
        pollfd p{fd, POLLIN, 0};
        const int r = ::poll(&p, 1, 250);
        if (r > 0 && (p.revents & (POLLIN | POLLHUP | POLLERR))) {
            const ssize_t n = ::recv(fd, buf.data(), buf.size(), 0);
            if (n <= 0) break;                    // the shell is gone
            if (n == 1 && buf[0] == 'A') {
                look([fd](const AppMetadata& a) {
                    std::string m = "D";
                    for (const auto* s : {&a.identifier, &a.name, &a.executable_path, &a.bundle_path, &a.icon_path}) (m += *s).push_back('\0');
                    if (m.size() <= kMostApp) sendText(fd, m);
                });
                sendText(fd, "Z");
                continue;
            }
            std::string exec;
            std::vector<std::string> files;
            const bool second_bar = n == 1 && buf[0] == 'B';
            const bool again = buf[0] == 'R';    // (as it was in the last session: any number of files)
            bool ok = buf[0] == 'L' || again;
            if (ok) {
                const char* m = buf.data() + 1;
                const size_t len = static_cast<size_t>(n) - 1;
                const void* nul = std::memchr(m, 0, len);
                ok = nul != nullptr;
                if (ok) {
                    const size_t el = static_cast<const char*>(nul) - m;
                    exec.assign(m, el);
                    std::string rest(m + el + 1, len - el - 1);
                    for (size_t at = 0; again && at < rest.size();) {
                        const size_t end = std::min(rest.find('\0', at), rest.size());
                        files.push_back(rest.substr(at, end - at));
                        at = end + 1;
                    }
                    if (!again && !rest.empty()) files.push_back(std::move(rest));
                }
            }
            auto it = ok ? apps.find(exec) : apps.end();
            // A file argument is a path, never another option.
            ok = second_bar ? !self.empty()
                            : it != apps.end() && std::ranges::all_of(files, [](const std::string& f) {
                                  return !f.empty() && f[0] != '-' && f.find('\0') == std::string::npos;
                              });
            if (!ok) {
                sendText(fd, "E");
            } else {
                std::vector<std::string> extra;
                if (!second_bar && !it->second.empty()) extra.push_back("XAPP_ID=" + it->second);
                std::vector<std::string> env_strs = childEnv(extra);
                std::vector<std::string> args{second_bar ? self : exec};
                if (second_bar) args.push_back("--second-bar");
                if (again) args.push_back("--again");
                for (auto& f : files) { args.push_back("--open"); args.push_back(std::move(f)); }
                std::vector<char*> envp, argv;
                for (auto& e : env_strs) envp.push_back(e.data());
                envp.push_back(nullptr);
                for (auto& a : args) argv.push_back(a.data());
                argv.push_back(nullptr);
                const pid_t pid = ::fork();
                if (pid == 0) {
                    ::closefrom(STDERR_FILENO + 1);
                    ::execve(argv[0], argv.data(), envp.data());
                    static const char kMsg[] = "[xshell launcher] execve failed\n";
                    (void)!::write(STDERR_FILENO, kMsg, sizeof(kMsg) - 1);
                    ::_exit(127);
                }
                sendText(fd, pid > 0 ? "P" + std::to_string(pid) : std::string("E"));
            }
        }
        int st = 0;
        pid_t done;
        while ((done = ::waitpid(-1, &st, WNOHANG)) > 0) {
            const bool no_memory = WIFSIGNALED(st) && WTERMSIG(st) == SIGKILL && endedForMemory(kernelMessages(), done);
            sendText(fd, "X" + std::to_string(done) + " " + std::to_string(st) + (no_memory ? " 1" : " 0"));
        }
    }
    ::_exit(0);
}

// ---- folders ----------------------------------------------------------------

int g_state = -1;   // ~/.local/state/freebsdx/shell
std::string g_state_dir;   // its path
int g_root = -1;    // "/", read-only

// The shell's state files, once ~/.freebsdx-<name>.
constexpr const char* kStateNames[] = {
    "dnd-exceptions", "dnd-sched", "recent-emoji", "recent-files", "recent-queries", "session",
    "startup-apps", "wp-rotate",
};

// `path` as a folder handle and a path relative to it: an absolute path goes
// through the read-only root once it is open; before that, or for a relative
// path (which works only outside the sandbox), the working folder.
std::pair<int, std::string> at(const std::string& path) {
    if (!path.empty() && path[0] == '/' && g_root >= 0) {
        size_t i = path.find_first_not_of('/');
        return {g_root, i == std::string::npos ? std::string(".") : path.substr(i)};
    }
    return {AT_FDCWD, path};
}

bool readAll(int fd, std::string& out) {
    char b[8192];
    for (;;) {
        const ssize_t n = ::read(fd, b, sizeof(b));
        if (n < 0) { if (errno == EINTR) continue; return false; }
        if (n == 0) return true;
        out.append(b, static_cast<size_t>(n));
    }
}

#ifdef __FreeBSD__
void limit(int fd, cap_rights_t* rights) {
    if (fd >= 0 && ::cap_rights_limit(fd, rights) < 0 && errno != ENOSYS)
        std::fprintf(stderr, "[xshell] cap_rights_limit: %s\n", std::strerror(errno));
}
#endif

}  // namespace

bool endedForMemory(std::string_view messages, pid_t pid) noexcept {
    // "pid 10073 (terminal), jid 0, uid 1001, was killed: failed to reclaim memory"
    char start[32];
    const int n = std::snprintf(start, sizeof(start), "pid %ld (", static_cast<long>(pid));
    const std::string_view who(start, static_cast<size_t>(n));
    for (size_t at = 0; (at = messages.find(who, at)) != std::string_view::npos; at += who.size()) {
        const std::string_view line = messages.substr(at, messages.find('\n', at) - at);
        const size_t why = line.find(" was killed: ");
        if (why == std::string_view::npos) continue;
        for (const std::string_view reason : {"reclaim memory", "swap space", "allocate a page"})
            if (line.find(reason, why) != std::string_view::npos) return true;
    }
    return false;
}

bool startLauncher() noexcept {
    int sv[2];
    if (::socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sv) != 0) return false;
    const pid_t pid = ::fork();
    if (pid < 0) {
        ::close(sv[0]);
        ::close(sv[1]);
        return false;
    }
    if (pid == 0) {
        ::close(sv[0]);
        launcherMain(sv[1]);
    }
    ::close(sv[1]);
    g_launcher = sv[0];
    return true;
}

pid_t launch(const std::string& exec_path, const std::string& file_path) noexcept {
    std::string req = "L" + exec_path;
    req.push_back('\0');
    req += file_path;
    return ask(req);
}

pid_t launchAgain(const std::string& exec_path, const std::vector<std::string>& files) noexcept {
    std::string req = "R" + exec_path;
    req.push_back('\0');
    for (const auto& f : files) {
        if (req.size() + f.size() + 1 > kMostRequest) break;       // (the rest stay closed)
        (req += f).push_back('\0');
    }
    return ask(req);
}

pid_t launchSecondBar() noexcept { return ask("B"); }

pid_t ask(const std::string& req) noexcept {
    std::lock_guard<std::mutex> lk(g_launch_mtx);
    if (g_launcher < 0) return -1;
    if (::send(g_launcher, req.data(), req.size(), MSG_EOR) < 0) return -1;
    char m[64];
    for (int waited = 0; waited < 50; ) {                 // 5 s
        pollfd p{g_launcher, POLLIN, 0};
        if (::poll(&p, 1, 100) <= 0) { ++waited; continue; }
        const ssize_t n = ::recv(g_launcher, m, sizeof(m) - 1, 0);
        if (n <= 0) return -1;
        Exit ex;
        if (parseExit(m, static_cast<size_t>(n), ex)) { g_exits.push_back(ex); continue; }
        if (m[0] == 'P') { m[n] = '\0'; return static_cast<pid_t>(std::atol(m + 1)); }
        return -1;
    }
    return -1;
}

std::optional<std::vector<AppMetadata>> appsNow() noexcept {
    std::lock_guard<std::mutex> lk(g_launch_mtx);
    if (g_launcher < 0 || ::send(g_launcher, "A", 1, MSG_EOR) < 0) return std::nullopt;
    std::vector<AppMetadata> out;
    std::vector<char> m(kMostApp);
    for (int waited = 0; waited < 50; ) {                 // 5 s
        pollfd p{g_launcher, POLLIN, 0};
        if (::poll(&p, 1, 100) <= 0) { ++waited; continue; }
        const ssize_t n = ::recv(g_launcher, m.data(), m.size(), 0);
        if (n <= 0) return std::nullopt;
        Exit ex;
        if (parseExit(m.data(), static_cast<size_t>(n), ex)) { g_exits.push_back(ex); continue; }
        if (m[0] == 'Z') return out;
        if (m[0] != 'D') continue;
        AppMetadata a;
        const char* at = m.data() + 1;
        const char* const end = m.data() + n;
        for (auto* s : {&a.identifier, &a.name, &a.executable_path, &a.bundle_path, &a.icon_path}) {
            const char* nul = std::find(at, end, '\0');
            if (nul == end) break;
            s->assign(at, nul);
            at = nul + 1;
        }
        out.push_back(std::move(a));
    }
    return std::nullopt;
}

std::vector<Exit> exited() noexcept {
    std::lock_guard<std::mutex> lk(g_launch_mtx);
    std::vector<Exit> out;
    out.swap(g_exits);
    if (g_launcher < 0) return out;
    char m[64];
    ssize_t n;
    while ((n = ::recv(g_launcher, m, sizeof(m), MSG_DONTWAIT)) > 0) {
        Exit ex;
        if (parseExit(m, static_cast<size_t>(n), ex)) out.push_back(ex);
    }
    return out;
}

void openFolders() noexcept {
    const char* home = std::getenv("HOME");
    const char* xdg = std::getenv("XDG_STATE_HOME");
    std::string dir;
    if (xdg && *xdg == '/') dir = std::string(xdg) + "/freebsdx/shell";
    else if (home && *home == '/') dir = std::string(home) + "/.local/state/freebsdx/shell";
    if (!dir.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        ::chmod(dir.c_str(), 0700);
        g_state = ::open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (g_state >= 0) g_state_dir = dir;
    }
    if (g_state >= 0 && home && *home) {
        for (const char* name : kStateNames) {
            struct stat st{};
            if (::fstatat(g_state, name, &st, AT_SYMLINK_NOFOLLOW) == 0) continue;
            const std::string old = std::string(home) + "/.freebsdx-" + name;
            if (::lstat(old.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) continue;
            if (::renameat(AT_FDCWD, old.c_str(), g_state, name) != 0)
                std::fprintf(stderr, "[xshell] couldn't move %s: %s\n", old.c_str(), std::strerror(errno));
        }
    }
    g_root = ::open("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
#ifdef __FreeBSD__
    cap_rights_t state_rights, root_rights, launcher_rights;
    cap_rights_init(&state_rights, CAP_LOOKUP, CAP_READ, CAP_WRITE, CAP_CREATE, CAP_FSTAT,
                    CAP_FSTATAT, CAP_FTRUNCATE, CAP_SEEK, CAP_FCNTL, CAP_FSYNC,
                    CAP_RENAMEAT_SOURCE, CAP_RENAMEAT_TARGET, CAP_UNLINKAT);
    cap_rights_init(&root_rights, CAP_LOOKUP, CAP_READ, CAP_FSTAT, CAP_FSTATAT, CAP_FSTATFS, CAP_SEEK, CAP_FCNTL);
    cap_rights_init(&launcher_rights, CAP_READ, CAP_WRITE, CAP_RECV, CAP_SEND, CAP_EVENT, CAP_FCNTL);
    limit(g_state, &state_rights);
    limit(g_root, &root_rights);
    limit(g_launcher, &launcher_rights);
#endif
}

std::string readState(std::string_view name) noexcept {
    std::string out;
    if (g_state < 0) return out;
    const int fd = ::openat(g_state, std::string(name).c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return out;
    if (!readAll(fd, out)) out.clear();
    ::close(fd);
    return out;
}

std::string statePath(std::string_view name) noexcept {
    return g_state_dir.empty() ? std::string() : g_state_dir + "/" + std::string(name);
}

bool writeState(std::string_view name, std::string_view data) noexcept {
    if (g_state < 0) return false;
    const std::string n(name), tmp = "." + n + ".tmp";
    const int fd = ::openat(g_state, tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) return false;
    size_t off = 0;
    while (off < data.size()) {
        const ssize_t w = ::write(fd, data.data() + off, data.size() - off);
        if (w < 0) {
            if (errno == EINTR) continue;
            ::close(fd);
            ::unlinkat(g_state, tmp.c_str(), 0);
            return false;
        }
        off += static_cast<size_t>(w);
    }
    ::close(fd);
    return ::renameat(g_state, tmp.c_str(), g_state, n.c_str()) == 0;
}

bool list(const std::string& dir, std::vector<Entry>& out) noexcept {
    auto [base, rel] = at(dir);
    const int fd = ::openat(base, rel.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) return false;
    DIR* d = ::fdopendir(fd);
    if (!d) { ::close(fd); return false; }
    while (dirent* e = ::readdir(d)) {
        if (!std::strcmp(e->d_name, ".") || !std::strcmp(e->d_name, "..")) continue;
        Entry en{e->d_name, e->d_type == DT_DIR, e->d_type == DT_REG, e->d_type == DT_LNK};
        if (e->d_type == DT_UNKNOWN || e->d_type == DT_LNK) {
            struct stat st{};
            if (::fstatat(fd, e->d_name, &st, 0) == 0) {
                en.is_dir = S_ISDIR(st.st_mode);
                en.is_file = S_ISREG(st.st_mode);
            }
        }
        out.push_back(std::move(en));
    }
    ::closedir(d);
    return true;
}

std::vector<std::string> drivesIn(const std::string& dir) noexcept {
    std::vector<std::string> out;
    std::vector<Entry> found;
    struct stat top{}, st{};
    auto [base, rel] = at(dir);
    if (::fstatat(base, rel.c_str(), &top, 0) != 0 || !list(dir, found)) return out;
    for (const auto& e : found) {
        auto [b, r] = at(dir + "/" + e.name);
        if (e.is_dir && ::fstatat(b, r.c_str(), &st, 0) == 0 && st.st_dev != top.st_dev) out.push_back(e.name);
    }
    std::sort(out.begin(), out.end());
    return out;
}

bool exists(const std::string& path) noexcept {
    auto [base, rel] = at(path);
    struct stat st{};
    return ::fstatat(base, rel.c_str(), &st, 0) == 0;
}

int openFile(const std::string& path) noexcept {
    auto [base, rel] = at(path);
    return ::openat(base, rel.c_str(), O_RDONLY | O_CLOEXEC);
}

Room roomAt(const std::string& path) noexcept {
    Room r;
    const int fd = openFile(path);
    struct statfs st{};
    if (fd >= 0 && ::fstatfs(fd, &st) == 0 && st.f_blocks > 0) {
        const uint64_t used = st.f_blocks - std::min<uint64_t>(st.f_blocks, st.f_bfree);
        const uint64_t all = used + static_cast<uint64_t>(std::max<int64_t>(0, st.f_bavail));
        r.mounted = st.f_mntonname;
        if (all) r.used = static_cast<int>(static_cast<double>(used) * 100.0 / static_cast<double>(all) + 0.5);
    }
    if (fd >= 0) ::close(fd);
    return r;
}

bool isDir(const std::string& path) noexcept {
    auto [base, rel] = at(path);
    struct stat st{};
    return ::fstatat(base, rel.c_str(), &st, 0) == 0 && S_ISDIR(st.st_mode);
}

std::vector<std::string> childEnv(const std::vector<std::string>& session_extra) {
    std::vector<std::string> env_strs;
    auto overridden = [](std::string_view kv, std::string_view key) {
        return kv.size() > key.size() && kv.substr(0, key.size()) == key && kv[key.size()] == '=';
    };
    std::vector<std::string> keys{"WAYLAND_DISPLAY", "XBUS_SOCKET", "XAPP_ID"};
    const char* xbus = std::getenv("XBUS_SOCKET");   // (the compositor's, inherited)
    std::vector<std::string> extra{"WAYLAND_DISPLAY=wayland-0",
                                   std::string("XBUS_SOCKET=") + (xbus && *xbus ? xbus : "/tmp/freebsdx.sock")};
    for (const auto& kv : session_extra) {
        keys.push_back(kv.substr(0, kv.find('=')));
        extra.push_back(kv);
    }
    if (const char* home = std::getenv("HOME")) {
        std::ifstream f(fbx::shared::userenv::filePath(home));
        std::stringstream body;
        body << f.rdbuf();
        for (auto& v : fbx::shared::userenv::parse(body.str())) {
            if (v.key == "WAYLAND_DISPLAY" || v.key == "XBUS_SOCKET" || v.key == "XAPP_ID") continue;
            keys.push_back(v.key);
            extra.push_back(v.key + "=" + v.value);
        }
    }
    for (char** e = environ; e && *e; ++e) {
        bool skip = false;
        for (const auto& k : keys) skip = skip || overridden(*e, k);
        if (!skip) env_strs.emplace_back(*e);
    }
    env_strs.insert(env_strs.end(), extra.begin(), extra.end());
    return env_strs;
}

}  // namespace fbx::xshell::sandbox
