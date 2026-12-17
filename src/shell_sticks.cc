// USB sticks and memory cards: what's said when one is plugged in, opened, ejected, or taken
// out too early. (The compositor looks after them: com.freebsdx.Sticks.)
#include "shell_panels.h"
#include "shared/personal_data.h"
#include <cstring>

namespace {

constexpr const char* kApp = "USB sticks and cards";

template <size_t N> std::string text(const char (&s)[N]) { return std::string(s, ::strnlen(s, N)); }

void ask(StickOpcode op, const std::string& dev, std::function<void(bool ok, const std::string& path, const std::string& says)> then) {
    if (!g_shell_xbus) return;
    StickName n{};
    fbx::shared::personal::put(n.dev_, dev);
    g_shell_xbus->Call("com.freebsdx.Sticks", static_cast<uint32_t>(op), {reinterpret_cast<const uint8_t*>(&n), sizeof(n)}, [then](const XBusMessage& m) {
        StickReply r{};
        std::memcpy(&r, m.payload_, sizeof(r));
        then(r.ok_ != 0, text(r.path_), text(r.text_));
    });
}

void eject(const std::string& dev, const std::string& name) {
    ask(StickOpcode::Eject, dev, [dev, name](bool ok, const std::string&, const std::string& says) {
        if (ok) noticeHere(kApp, says.empty() ? name + " can be taken out now." : says, "");
        else noticeAsks(kApp, name + " isn't ejected", says, {{"Eject Again", [dev, name] { eject(dev, name); }}});
    });
}

void open(const std::string& dev, const std::string& name) {
    ask(StickOpcode::Open, dev, [dev, name](bool ok, const std::string& path, const std::string& says) {
        if (ok) return openIn("com.freebsdx.files", path);
        noticeAsks(kApp, name + " can't be opened", says, {{"Eject", [dev, name] { eject(dev, name); }}});
    });
}

}  // namespace

void stickEvent(const StickEvent& e) {
    const std::string dev = text(e.stick_.dev_), name = text(e.stick_.name_), path = text(e.stick_.path_);
    const std::string more = e.volumes_ > 1 ? " It has " + std::to_string(e.volumes_) + " parts; all of them are in Files." : "";
    const std::pair<std::string, std::function<void()>> out{"Eject", [dev, name] { eject(dev, name); }};
    switch (e.kind_) {
        case StickEventKind::Came:
            noticeAsks(kApp, name + " is plugged in", "It hasn't been opened yet." + more, {{"Open", [dev, name] { open(dev, name); }}, out});
            break;
        case StickEventKind::Opened:
            noticeAsks(kApp, name + " is ready", "Eject it before you take it out." + more, {{"Show Files", [path] { openIn("com.freebsdx.files", path); }}, out});
            break;
        case StickEventKind::Failed:
            noticeAsks(kApp, name + " can't be opened", e.stick_.unreadable_ ? "FreeBSD-X can't read what is on it. Nothing on it was changed."
                                                                             : "It couldn't be opened. Nothing on it was changed.", {out});
            break;
        case StickEventKind::Lost:
            // (In the list too: it may have been pulled out while nobody was looking.)
            postNotice(kApp, name + " was taken out too early", "Files that were being written to it may be incomplete. Next time, press Eject first.");
            break;
    }
}
