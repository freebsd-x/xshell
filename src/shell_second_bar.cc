// The taskbar on the second screen: `xshell --second-bar`, a process of its own with a
// surface of its own (kSecondBarSurfaceId), which the compositor puts along the bottom of
// the second screen and hides while there's none. It shows the Start button, the windows on
// that screen and the time. The first screen's taskbar is the shell's, as it was.
//
// Turned off in Settings (taskbar.all_screens "0") it ends; the shell starts it again when
// it's turned on (secondBarHeard).
#include "shell_panels.h"
#include "shell_windows.h"
#include "shell_taskbar_theme.h"
#include "xkit/application.h"
#include "xkit/translator.h"
#include "xkit/local_time.h"
#include "xrender/font_manager.h"
#include "xshell/app_discovery.h"
#include "xshell/shell_sandbox.h"
#include "shared/logger.h"
#include "shared/protocol/system.h"
#include <sys/file.h>
#include <fcntl.h>
#include <unistd.h>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <map>
#include <thread>

namespace bar = fbx::xshell::bar;

namespace {

using Widgets = std::vector<std::shared_ptr<Widget>>;
constexpr const char* kKey = "taskbar.all_screens";
constexpr uint8_t kScreen = 1;                      // the second one
constexpr float kIcon = 44.0f, kHigh = 40.0f;

std::string field(const char* s, size_t n) { return {s, ::strnlen(s, n)}; }

struct App { std::string name, icon; };

struct SecondBar {
    std::map<std::string, App> apps;                // by id
    XBusClient* xbus = nullptr;
    bar::Rows rows;
    std::vector<bar::Win> windows;                  // the one used last first
    uint8_t desk = 0;
    std::shared_ptr<FlexRow> row = std::make_shared<FlexRow>();
    std::shared_ptr<TextWidget> clock = std::make_shared<TextWidget>("--:--", textSize(TextRole::Subtitle));

    std::string nameOf(const bar::Win& w) const {
        if (const auto a = apps.find(w.app); a != apps.end()) return a->second.name;
        return bar::programIn(w.title);
    }
    std::shared_ptr<Widget> picture(const bar::Win& w) const {
        constexpr float size = 26.0f;
        if (const auto a = apps.find(w.app); a != apps.end() && !a->second.icon.empty()) {
            auto p = std::make_shared<ImageWidget>(a->second.icon);
            p->setFixedSize(size, size);
            return p;
        }
        const std::string name = nameOf(w);       // its first letter
        size_t n = 1;
        while (n < name.size() && (static_cast<unsigned char>(name[n]) & 0xC0) == 0x80) ++n;
        auto letter = std::make_shared<TextWidget>(name.empty() ? "?" : name.substr(0, n), size * 0.55f);
        letter->setColor(shellTheme().text);
        auto tile = std::make_shared<FlexColumn>(Widgets{letter});
        tile->setFixedSize(size, size);
        tile->setBackgroundColor(ThemeRole::AccentSubtle);
        tile->setBorderRadius(size * 0.25f);
        tile->setMainAxisAlignment(MainAxisAlignment::Center);
        tile->setCrossAxisAlignment(CrossAxisAlignment::Center);
        return tile;
    }
    void tell(WindowOpcode op, uint32_t id) const {
        if (xbus) xbus->Call("com.freebsdx.Window", static_cast<uint32_t>(op), {reinterpret_cast<const uint8_t*>(&id), sizeof(id)}, nullptr);
    }

    // One button a window: a click brings it to the front, or minimizes the one in use.
    void build() {
        const bar::OnScreen here = bar::onScreen(windows, kScreen, desk);
        row->clearChildren();
        for (size_t i = 0; i < here.windows.size(); ++i) {
            const bar::Win& w = here.windows[i];
            const bool front = i == here.front;
            auto mark = std::make_shared<ContainerWidget>(front ? 18.0f : 6.0f, 3.0f);
            mark->setBorderRadius(radius::pill(3.0f));
            mark->setBackgroundColor(front ? Color(ThemeManager::getInstance().theme(true).accent) : shellTheme().textSecondary);
            const auto with = taskbar_theme::badged(picture(w), 26.0f);
            with.say(bar::badgeText(w.badge));
            auto inside = std::make_shared<FlexColumn>(Widgets{with.shown, std::make_shared<Spacer>(1, 4), mark});
            inside->setCrossAxisAlignment(CrossAxisAlignment::Center);
            auto b = std::make_shared<ButtonWidget>(inside, [this, id = w.id, front] {
                tell(front ? WindowOpcode::Minimize : WindowOpcode::Raise, id);
            });
            b->setFixedSize(kIcon, kHigh);
            b->setPadding(3);
            b->setBorderRadius(radius::control);
            b->setBackgroundColor(front ? ThemeManager::getInstance().theme(true).hover : kTransparent);
            b->setAccessibilityLabel((w.title.empty() ? nameOf(w) : w.title) + (w.badge ? trf(", {0} waiting", {std::to_string(w.badge)}) : ""));
            row->addChild(b);
        }
        XApplication::requestFrame();
    }
    void tick() {
        const std::time_t now = std::time(nullptr);
        std::tm at{};
        ::localtime_r(&now, &at);
        const std::string t = localTime(at, XApplication::hour12() ? "%-I:%M %p" : "%H:%M", kClock, XApplication::hour12());
        if (t != clock->getText()) { clock->setText(t); XApplication::requestFrame(); }
    }
    void heard(const XBusMessage& m) {
        const auto from = [&](const char* s) { return std::strcmp(m.service_name_, s) == 0; };
        if (from("com.freebsdx.Shell") && m.opcode_ == static_cast<uint32_t>(ShellOpcode::WindowRows)) {
            WindowRow r{};
            std::memcpy(&r, m.payload_, sizeof(r));
            if (auto got = rows.take(r)) { windows = std::move(*got); build(); }
        } else if (from("com.freebsdx.Shell") && m.opcode_ == static_cast<uint32_t>(ShellOpcode::WorkspaceChanged)) {
            WorkspaceChangedPayload p{};
            std::memcpy(&p, m.payload_, sizeof(p));
            desk = static_cast<uint8_t>(p.index_);
            build();
        } else if (from("com.freebsdx.AppManager") && m.opcode_ == static_cast<uint32_t>(AppManagerOpcode::InstallProgress)) {
            // An app was installed or removed: the shell starts this again, which finds them.
            AppInstallProgress p{};
            std::memcpy(&p, m.payload_, sizeof(p));
            if (p.status_ == 1) std::exit(0);
        } else if (from("com.freebsdx.Configuration") && m.opcode_ == 0x03) {
            ConfigValue kv{};
            std::memcpy(&kv, m.payload_, sizeof(kv));
            if (field(kv.key_, sizeof(kv.key_)) == kKey && field(kv.value_, sizeof(kv.value_)) == "0") {
                LOG_INFO("The second screen's taskbar is turned off: it ends");
                std::exit(0);
            }
        }
    }
};

}  // namespace

// Only one at a time: the setting written "on" again (a reset, say) while one runs
// started another, and both took the same place. Held until it ends, however it ends;
// one turned off and on again quickly is waited for a moment.
bool theOnlyOne() {
    const char* dir = std::getenv("XDG_RUNTIME_DIR");
    const std::string path = (dir && *dir ? std::string(dir) : "/tmp/xshell-" + std::to_string(::getuid())) + "/xshell-second-bar.lock";
    const int fd = ::open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0) return true;                        // (not to be told: run, as before)
    for (int tries = 0; tries < 20; ++tries) {
        if (::flock(fd, LOCK_EX | LOCK_NB) == 0) return true;   // (the fd stays open: held)
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    ::close(fd);
    return false;
}

int runSecondBar() {
    if (!theOnlyOne()) {
        std::fprintf(stderr, "[xshell-bar] the second screen's taskbar runs already\n");
        return 0;
    }
    ThemeManager::getInstance().keepDark();          // (navy, as the shell's panels are)
    Logger::init("xshell-bar");
    fbx::xrender::FontManager::init();
    static SecondBar b;
    for (const auto& folder : AppDiscoveryService::appsFolders())
        for (const auto& a : AppDiscoveryService::discoverApps(folder)) {
            if (a.identifier.empty()) continue;
            b.apps[a.identifier] = {tr(a.name), a.icon_path};
            // Read now: the files can't be opened once it's sandboxed (as the shell does).
            keepIcon(a.icon_path);
        }

    auto start_btn = std::make_shared<ButtonWidget>(taskbar_theme::logo(255), [] {
        if (b.xbus) b.xbus->Call("com.freebsdx.Shell", static_cast<uint32_t>(ShellOpcode::OpenStart), {}, nullptr);
    });
    start_btn->setBackgroundColor(kTransparent);
    start_btn->setFixedSize(48, 40);
    start_btn->setAccessibilityLabel(tr("Start"));
    start_btn->setBorderRadius(radius::control);
    b.row->setGap(4);
    b.row->setCrossAxisAlignment(CrossAxisAlignment::Center);
    b.clock->setColor(ThemeRole::Text);
    auto taskbar = std::make_shared<FlexRow>(Widgets{
        std::make_shared<Spacer>(14, 1), start_btn, std::make_shared<Spacer>(20, 1),
        b.row, std::make_shared<Spacer>(1, 1, true),
        b.clock, std::make_shared<Spacer>(20, 1)});
    taskbar->setPadding(8);
    taskbar->setBackgroundColor(ThemeRole::Background, 0.88f);
    taskbar->setCrossAxisAlignment(CrossAxisAlignment::Center);

    return XApplication::Run(taskbar, "/tmp/freebsdx.sock", false, true, [](XBusClient& xbus) {
        b.xbus = &xbus;
        xbus.OnBroadcast([](const XBusMessage& m) { b.heard(m); });
        // Turned off: not started, or ended if it was turned off meanwhile.
        char key[32] = {};
        std::strncpy(key, kKey, sizeof(key) - 1);
        xbus.Call("com.freebsdx.Configuration", 0x01, {reinterpret_cast<const uint8_t*>(key), sizeof(key)}, [](const XBusMessage& r) {
            if (field(reinterpret_cast<const char*>(r.payload_), sizeof(ConfigValue{}.value_) - 1) == "0") std::exit(0);
        });
        xbus.Call("com.freebsdx.Shell", static_cast<uint32_t>(ShellOpcode::WindowRows), {}, nullptr);
        b.tick();
        std::thread([] {
            for (;;) {
                std::this_thread::sleep_for(std::chrono::seconds(1));
                XApplication::post([] { b.tick(); });
            }
        }).detach();
        if (const char* no = std::getenv("FBX_NO_SANDBOX"); !(no && std::strcmp(no, "1") == 0))
            XApplication::sandboxShell();
    }, false, fbx::shared::kSecondBarSurfaceId);
}

// The shell's side: it starts the second screen's taskbar (unless it's turned off), and
// again when it's turned on. (Turned off, it ends by itself.)
void startSecondBar() {
    if (fbx::xshell::sandbox::launchSecondBar() <= 0) LOG_WARN("The second screen's taskbar couldn't be started");
}
void secondBarHeard(const XBusMessage& m) {
    if (std::strcmp(m.service_name_, "com.freebsdx.Configuration") != 0 || m.opcode_ != 0x03) return;
    ConfigValue kv{};
    std::memcpy(&kv, m.payload_, sizeof(kv));
    if (field(kv.key_, sizeof(kv.key_)) == kKey && field(kv.value_, sizeof(kv.value_)) != "0") startSecondBar();
}
