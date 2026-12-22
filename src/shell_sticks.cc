// USB sticks, memory cards, phones and cameras: what's said when one is plugged in, opened,
// ejected, or taken out too early. (The compositor looks after them: com.freebsdx.Sticks.)
#include "shell_panels.h"
#include "shared/personal_data.h"
#include <cstring>

namespace {

constexpr const char* kApp = "USB sticks and cards";
constexpr const char* kDevices = "Phones and cameras";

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
        if (ok) noticeHere(kApp, says.empty() ? fbx::xkit::trf("{0} can be taken out now.", {name}) : fbx::xkit::tr(says), "");
        else noticeAsks(kApp, fbx::xkit::trf("{0} isn't ejected", {name}), fbx::xkit::tr(says), {{"Eject Again", [dev, name] { eject(dev, name); }}});
    });
}

void open(const std::string& dev, const std::string& name) {
    ask(StickOpcode::Open, dev, [dev, name](bool ok, const std::string& path, const std::string& says) {
        if (ok) return openIn("com.freebsdx.files", path);
        noticeAsks(kApp, fbx::xkit::trf("{0} can't be opened", {name}), fbx::xkit::tr(says), {{"Eject", [dev, name] { eject(dev, name); }}});
    });
}

// A phone or camera: no parts, nothing to repair; a phone shows nothing while it's locked.
void deviceEvent(const StickEvent& e, StickKind kind, const std::string& dev, const std::string& name, const std::string& path) {
    const bool phone = kind == StickKind::Phone;
    const std::pair<std::string, std::function<void()>> out{"Eject", [dev, name] { eject(dev, name); }};
    switch (e.kind_) {
        case StickEventKind::Came:
            noticeAsks(kDevices, fbx::xkit::trf("{0} is connected", {name}), phone ? fbx::xkit::tr("Unlock it, and on it choose File transfer, to see its photos and files.")
                                                               : fbx::xkit::tr("Open it to see its photos."),
                       {{"Open", [dev, name] { open(dev, name); }}, out});
            break;
        case StickEventKind::Opened:
            noticeAsks(kDevices, fbx::xkit::trf("{0} is open in Files", {name}), phone ? fbx::xkit::tr("If it looks empty, unlock the phone. Eject it before you unplug it.")
                                                                   : fbx::xkit::tr("Eject it before you unplug it."),
                       {{"Show Files", [path] { openIn("com.freebsdx.files", path); }}, out});
            break;
        case StickEventKind::Failed:
            noticeAsks(kDevices, fbx::xkit::trf("{0} can't be opened", {name}), phone ? fbx::xkit::tr("Unlock the phone, and on it choose File transfer. Then open it again.")
                                                                  : fbx::xkit::tr("Turn the camera on. Then open it again."),
                       {{"Open", [dev, name] { open(dev, name); }}});
            break;
        case StickEventKind::Lost:
            postNotice(kDevices, fbx::xkit::trf("{0} was unplugged while open", {name}), fbx::xkit::tr("Files that were being copied may be incomplete. Next time, press Eject first."));
            break;
    }
}

}  // namespace

void stickEvent(const StickEvent& e) {
    const std::string dev = text(e.stick_.dev_), name = text(e.stick_.name_), path = text(e.stick_.path_);
    const auto kind = static_cast<StickKind>(e.stick_.kind_);
    if (kind == StickKind::Phone || kind == StickKind::Camera) return deviceEvent(e, kind, dev, name, path);
    const std::string more = e.volumes_ > 1 ? " " + fbx::xkit::trf("It has {0} parts; all of them are in Files.", {std::to_string(e.volumes_)}) : "";
    const std::pair<std::string, std::function<void()>> out{"Eject", [dev, name] { eject(dev, name); }};
    switch (e.kind_) {
        case StickEventKind::Came:
            noticeAsks(kApp, fbx::xkit::trf("{0} is plugged in", {name}), fbx::xkit::tr("It hasn't been opened yet.") + more, {{"Open", [dev, name] { open(dev, name); }}, out});
            break;
        case StickEventKind::Opened:
            noticeAsks(kApp, fbx::xkit::trf("{0} is ready", {name}), fbx::xkit::tr("Eject it before you take it out.") + more, {{"Show Files", [path] { openIn("com.freebsdx.files", path); }}, out});
            break;
        case StickEventKind::Failed:
            noticeAsks(kApp, fbx::xkit::trf("{0} can't be opened", {name}), e.stick_.unreadable_ ? fbx::xkit::tr("FreeBSD-X can't read what is on it. Nothing on it was changed.")
                                                                             : fbx::xkit::tr("It couldn't be opened. Nothing on it was changed."), {out});
            break;
        case StickEventKind::Lost:
            // (In the list too: it may have been pulled out while nobody was looking.)
            postNotice(kApp, fbx::xkit::trf("{0} was taken out too early", {name}), fbx::xkit::tr("Files that were being written to it may be incomplete. Next time, press Eject first."));
            break;
    }
}
