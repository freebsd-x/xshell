// Quick Settings: tiles that are pressed on and off, the sliders, what's playing. Behind the
// arrows: the Wi-Fi networks, the Bluetooth devices and what the sound comes out of. All that
// isn't needed every day is in the Settings app.
#include "shell_panels.h"
#include "shell_windows.h"
#include "shared/icons.h"
#include "xkit/application.h"
#include "xkit/element.h"
#include "xkit/render_node.h"

#include <algorithm>
#include <cstring>
#include <format>

namespace bar = fbx::xshell::bar;

namespace {

using Widgets = std::vector<std::shared_ptr<Widget>>;
constexpr Color kNone{0, 0, 0, 0}, kWhite{0.95f, 0.95f, 0.97f, 1}, kDim{0.66f, 0.68f, 0.74f, 1}, kCard{0.10f, 0.11f, 0.16f, 0.97f},
                kButton{1, 1, 1, 0.08f};
constexpr float kWide = 102, kHigh = 64, kGap = 8;
constexpr float kMore = 34;   // a tile's "›" part
constexpr size_t kAcross = 3;

const std::string kSettings = "com.freebsdx.settings";

struct Tile {
    std::string id, icon, name;
    std::shared_ptr<SwitchWidget> sw;                // what it is, and what pressing it does
    bool inverse = false;                            // on, when the switch is off ("Microphone": muted)
    std::function<void()> press;                     // without a switch
    std::function<void()> more;                      // the arrow's
    bool first = false;                              // shown, until the user chose
    bool on = false;
    std::shared_ptr<ButtonWidget> shown, arrow;
    std::shared_ptr<TextWidget> sign;
};

template <typename T>
void tell(const char* service, uint32_t op, const T& what) {
    if (g_shell_xbus) g_shell_xbus->Call(service, op, {reinterpret_cast<const uint8_t*>(&what), sizeof(what)}, nullptr);
}
void tell(const char* service, uint32_t op) { if (g_shell_xbus) g_shell_xbus->Call(service, op, {}, nullptr); }

struct Quick {
    QuickParts parts;
    std::vector<Tile> tiles;
    std::vector<std::string> chosen;                 // their ids
    bool loaded = false, editing = false, light = true, wifi = true;   // what the computer has
    enum class At { Home, Wifi, Bluetooth, Sound } at = At::Home;
    At next = At::Home;                       // what it opens on (QuickWidgets::next)

    std::shared_ptr<FlexColumn> window = std::make_shared<FlexColumn>();
    std::shared_ptr<TextWidget> battery = std::make_shared<TextWidget>("", 13.0f);
    bool vpn = false, game = false, remote = false;
    bool remote_password = false;

    Tile* tile(const std::string& id) {
        const auto it = std::ranges::find(tiles, id, &Tile::id);
        return it == tiles.end() ? nullptr : &*it;
    }
    bool isOn(const Tile& t) const {
        if (t.sw) return t.sw->value() != t.inverse;
        return t.id == "vpn" ? vpn : t.id == "game" ? game : t.id == "remote" ? remote : false;
    }
    bool has(const Tile& t) const { return t.id == "keylight" ? light : t.id != "wifi" || wifi; }

    void press(Tile& t) {
        if (t.sw) {
            const bool now = !t.sw->value();
            t.sw->setValue(now);
            if (t.sw->onChanged()) t.sw->onChanged()(now);
        } else if (t.press) t.press();
        colour();
    }

    // ── What's chosen ───────────────────────────────────────────────────────
    void load() {
        if (!g_shell_xbus) return;
        char key[32] = "shell.tiles";
        g_shell_xbus->Call("com.freebsdx.Configuration", 0x01, {reinterpret_cast<const uint8_t*>(key), sizeof(key)}, [this](const XBusMessage& r) {
            const char* v = reinterpret_cast<const char*>(r.payload_);
            std::vector<std::string> ids;
            bar::addPiece(ids, std::string(v, ::strnlen(v, sizeof(ConfigValue{}.value_) - 1)));
            std::erase_if(ids, [this](const std::string& id) { return !tile(id); });
            if (!ids.empty()) chosen = std::move(ids);
            loaded = true;
            if (window->isVisible()) show();
        });
    }
    void save() {
        ConfigValue kv{};
        std::strncpy(kv.key_, "shell.tiles", sizeof(kv.key_) - 1);
        const auto pieces = bar::inPieces(chosen, sizeof(kv.value_) - 1);
        if (!pieces.empty()) std::strncpy(kv.value_, pieces[0].c_str(), sizeof(kv.value_) - 1);
        tell("com.freebsdx.Configuration", 0x02, kv);
    }

    // ── Showing it ──────────────────────────────────────────────────────────
    void opened() {
        if (!loaded) load();
        editing = false;
        at = std::exchange(next, At::Home);
        ask();
        show();
        if (at == At::Wifi && parts.scan) parts.scan();
    }
    void ask() {
        if (!g_shell_xbus) return;
        const auto hear = [this](const XBusMessage& m) { heard(m); };
        g_shell_xbus->Call("com.freebsdx.Network", static_cast<uint32_t>(NetworkOpcode::GetStatus), {}, hear);
        g_shell_xbus->Call("com.freebsdx.VPN", static_cast<uint32_t>(VpnOpcode::GetStatus), {}, hear);
        g_shell_xbus->Call("com.freebsdx.GameMode", static_cast<uint32_t>(GameModeOpcode::GetState), {}, hear);
        g_shell_xbus->Call("com.freebsdx.RemoteDesktop", static_cast<uint32_t>(RemoteDesktopOpcode::GetStatus), {}, hear);
        g_shell_xbus->Call("com.freebsdx.KeyboardBacklight", static_cast<uint32_t>(KeyboardBacklightOpcode::GetState), {}, hear);
        g_shell_xbus->Call("com.freebsdx.Power", static_cast<uint32_t>(PowerOpcode::GetPowerState), {}, hear);
    }
    void close() { window->setVisibility(false); XApplication::requestFrame(); }
    void settings(const std::string& page) { close(); openIn(kSettings, page); }

    static std::shared_ptr<ButtonWidget> small(const std::string& what, const std::string& says, std::function<void()> go) {
        auto b = std::make_shared<ButtonWidget>(what, std::move(go));
        b->setPadding(8);
        b->setBorderRadius(8);
        b->setBackgroundColor(kButton);
        b->setColor(kWhite);
        b->setFontSize(13);
        b->setAccessibilityLabel(says);
        return b;
    }
    static std::shared_ptr<FlexRow> line(Widgets w, float gap = 8) {
        auto r = std::make_shared<FlexRow>(std::move(w));
        r->setGap(gap);
        r->setCrossAxisAlignment(CrossAxisAlignment::Center);
        return r;
    }
    static std::shared_ptr<TextWidget> text(const std::string& s, float size = 13.0f, Color c = kWhite) {
        auto t = std::make_shared<TextWidget>(s, size);
        t->setColor(c);
        return t;
    }
    static std::shared_ptr<Widget> push() { return std::make_shared<Spacer>(1, 1, true); }

    void show() {
        window->clearChildren();
        switch (at) {
            case At::Home: home(); break;
            case At::Wifi:
                head("Wi-Fi", "wifi", small("Look Again", "Look for networks again", [this] { if (parts.scan) parts.scan(); }));
                window->addChild(parts.network_says);
                window->addChild(parts.wifi_password);
                scrolled(parts.networks);
                break;
            case At::Bluetooth:
                head("Bluetooth", "bluetooth", parts.bluetooth_scan);
                window->addChild(parts.bluetooth_says);
                scrolled(parts.devices);
                break;
            case At::Sound:
                head("Sound comes out of", "sound", nullptr);
                // (The sound icon opens it here.) In a row, as on the tiles' page: it
                // grows along the row there, and alone in the column it grew tall.
                parts.volume->setFlexGrow(1.0f);
                window->addChild(line({parts.volume}, 6));
                window->addChild(parts.output_name);
                scrolled(parts.outputs);           // (a computer with many: its head went off the screen)
                break;
        }
        colour();
    }
    void go(At where) {
        at = where;
        show();
        if (where == At::Wifi && parts.scan) parts.scan();
    }
    void head(const std::string& what, const std::string& page, std::shared_ptr<Widget> other) {
        auto r = line({small(ICON_CHEVRON_LEFT, "Back", [this] { at = At::Home; show(); }), text(what, 16.0f), push()});
        if (other) r->addChild(std::move(other));
        r->addChild(small(ICON_SETTINGS, what + " settings", [this, page] { settings(page); }));
        window->addChild(r);
    }
    void scrolled(const std::shared_ptr<Widget>& w) {
        auto s = std::make_shared<ScrollViewWidget>(w);
        s->setFixedSize(0, 320);
        window->addChild(s);
    }

    void home() {
        std::vector<Tile*> some;
        if (editing) for (Tile& t : tiles) { if (has(t)) some.push_back(&t); }
        else for (const auto& id : chosen) if (Tile* t = tile(id); t && has(*t)) some.push_back(t);
        if (editing) window->addChild(line({text("Press those you want here", 14.0f), push()}));
        if (!editing) {             // (first: what's changed most, never scrolled to)
            window->addChild(parts.brightness);
            parts.volume->setFlexGrow(1.0f);
            window->addChild(line({parts.volume, small(ICON_CHEVRON_RIGHT, "What the sound comes out of", [this] { go(At::Sound); })}, 6));
            window->addChild(std::make_shared<DividerWidget>(0.4f));
        }
        auto grid = std::make_shared<FlexColumn>();
        grid->setGap(10);
        std::shared_ptr<FlexRow> row;
        for (size_t i = 0; i < some.size(); ++i) {
            if (i % kAcross == 0) { row = std::make_shared<FlexRow>(); row->setGap(kGap); grid->addChild(row); }
            row->addChild(one(*some[i]));
        }
        window->addChild(grid);
        if (!editing && playing()) {
            window->addChild(std::make_shared<DividerWidget>(0.4f));
            window->addChild(parts.media);
        }
        window->addChild(std::make_shared<DividerWidget>(0.4f));
        auto foot = line({battery, push()});
        foot->addChild(editing ? small("Done", "Done", [this] { editing = false; show(); }) : small(ICON_PENCIL, "Choose the tiles", [this] { editing = true; show(); }));
        foot->addChild(small(ICON_SETTINGS, "All settings", [this] { settings(""); }));
        window->addChild(foot);
    }
    std::shared_ptr<Widget> one(Tile& t) {
        const bool arrow = t.more && !editing;
        t.sign = text(t.icon, 18.0f);
        auto name = text(t.name, 11.5f);
        auto inside = std::make_shared<FlexColumn>(Widgets{t.sign, name});
        inside->setGap(4);
        inside->setCrossAxisAlignment(CrossAxisAlignment::Center);
        t.shown = std::make_shared<ButtonWidget>(inside, [this, &t] {
            if (!editing) { press(t); return; }
            if (std::erase(chosen, t.id) == 0) {
                chosen.push_back(t.id);              // (in the order of the list)
                std::ranges::stable_sort(chosen, {}, [this](const std::string& id) { return tile(id) - tiles.data(); });
            } else if (chosen.empty()) chosen.push_back(t.id);       // one stays
            save();
            colour();
        });
        // The "›" (its list) is a third of the tile, as in Windows 11: a thin strip at
        // the edge made a tap for Wi-Fi's networks turn Wi-Fi off.
        t.shown->setFixedSize(arrow ? kWide - kMore - 2 : kWide, kHigh);
        t.shown->setBorderRadius(10);
        t.shown->setPadding(6);
        auto row = std::make_shared<FlexRow>(Widgets{t.shown});
        t.arrow.reset();
        if (arrow) {
            t.arrow = small(ICON_CHEVRON_RIGHT, "More about " + t.name, t.more);
            t.arrow->setFixedSize(kMore, kHigh);
            t.arrow->setBorderRadius(10);
            t.arrow->setPadding(2);
            t.arrow->setFontSize(12);
            row->setGap(2);
            row->addChild(t.arrow);
        }
        row->setFixedSize(kWide, kHigh);
        return row;
    }
    void colour() {
        for (Tile& t : tiles) {
            if (!t.shown) continue;
            t.on = editing ? std::ranges::find(chosen, t.id) != chosen.end() : isOn(t);
            // On: the accent's button fill, with the text made for it (dark on Orange).
            if (t.on) t.shown->setBackgroundColor(ThemeRole::AccentFill);
            else      t.shown->setBackgroundColor(kButton);
            if (t.arrow) {
                if (t.on) t.arrow->setBackgroundColor(ThemeRole::Accent);
                else      t.arrow->setBackgroundColor(kButton);
            }
            if (t.sign) {
                if (t.on) t.sign->setColor(ThemeRole::OnAccent);
                else      t.sign->setColor(editing ? kDim : kWhite);
            }
            if (t.on) t.shown->setColor(ThemeRole::OnAccent);
            else      t.shown->setColor(kWhite);
            t.shown->setAccessibilityLabel(t.name + (editing ? (t.on ? ", shown here" : ", not shown here") : t.id == "capture" || t.id == "textsize" ? "" : t.on ? ", on" : ", off"));
        }
        XApplication::requestFrame();
    }
    bool playing() const { return parts.media_title && !parts.media_title->text().empty() && parts.media_title->text() != "Nothing playing"; }

    // Before each frame: the switches follow the desktop, the tiles follow the switches.
    bool was_playing = false;
    void frame() {
        if (!window->isVisible()) return;
        if (const bool now = playing(); std::exchange(was_playing, now) != now && at == At::Home && !editing) show();
        if (!editing && std::ranges::any_of(tiles, [this](const Tile& t) { return t.shown && t.on != isOn(t); })) colour();
    }

    void heard(const XBusMessage& m) {
        const std::string from(m.service_name_, ::strnlen(m.service_name_, sizeof(m.service_name_)));
        const auto is = [&m](auto op) { return m.opcode_ == static_cast<uint32_t>(op); };
        const auto read = [&m](auto& into) { std::memcpy(&into, m.payload_, sizeof(into)); };
        if (from == "com.freebsdx.Configuration") {
            // The tiles chosen elsewhere (the Welcome, #41): read again, unless they're these.
            ConfigValue kv{};
            read(kv);
            if (m.opcode_ != 0x03 || std::string_view(kv.key_, ::strnlen(kv.key_, sizeof(kv.key_))) != "shell.tiles") return;
            const auto pieces = bar::inPieces(chosen, sizeof(kv.value_) - 1);
            if (loaded && std::string_view(kv.value_, ::strnlen(kv.value_, sizeof(kv.value_))) != (pieces.empty() ? std::string() : pieces[0])) load();
            return;
        }
        if (from == "com.freebsdx.VPN" && (is(VpnOpcode::GetStatus) || is(VpnOpcode::VpnChanged))) {
            VpnStatus s{};
            read(s);
            vpn = s.connected_ != 0;
        } else if (from == "com.freebsdx.GameMode" && (is(GameModeOpcode::GetState) || is(GameModeOpcode::StateChanged))) {
            GameModeState s{};
            read(s);
            game = s.enabled_ != 0;
        } else if (from == "com.freebsdx.RemoteDesktop" && (is(RemoteDesktopOpcode::GetStatus) || is(RemoteDesktopOpcode::StatusChanged))) {
            RemoteDesktopStatus s{};
            read(s);
            remote = s.running_ != 0;
            remote_password = s.password_set_ != 0;
        } else if (from == "com.freebsdx.KeyboardBacklight" && (is(KeyboardBacklightOpcode::GetState) || is(KeyboardBacklightOpcode::StateChanged))) {
            KeyboardBacklightState s{};
            read(s);
            if (std::exchange(light, s.available_ != 0) != light && window->isVisible() && at == At::Home) show();
        } else if (from == "com.freebsdx.Network" && is(NetworkOpcode::NetworkChanged)) {
            // (It says only that something changed: its payload is empty, and read as a
            // status it said there was no Wi-Fi, so turning it off hid the tile.)
            if (g_shell_xbus)
                g_shell_xbus->Call("com.freebsdx.Network", static_cast<uint32_t>(NetworkOpcode::GetStatus), {},
                                   [this](const XBusMessage& r) { heard(r); });
        } else if (from == "com.freebsdx.Network" && is(NetworkOpcode::GetStatus)) {
            NetworkStatus s{};
            read(s);
            if (std::exchange(wifi, s.wifi_ != 0) != wifi && window->isVisible() && at == At::Home) show();
        } else if (from == "com.freebsdx.Power" && (is(PowerOpcode::GetPowerState) || is(PowerOpcode::PowerChanged))) {
            PowerState s{};
            read(s);
            std::string says;
            if (s.battery_state_ != 3) {
                says = std::format(ICON_BATTERY "  {}%", std::min(s.battery_life_, 100u));
                if (const std::string t = batteryTime(s); !t.empty()) says += "  " + t;
            }
            battery->setText(says);
        } else return;
        colour();
    }
};

class RenderBehind : public RenderNode {
public:
    RenderBehind() { setTakesPointer(true); }
    [[nodiscard]] Size performLayout(const Constraints& c) noexcept override { return c.clamp({c.max_width_, c.max_height_}); }
    void paintSelf(fbx::xrender::DisplayList&, Offset) noexcept override {}
};
class BehindElement : public Element {
public:
    explicit BehindElement(std::shared_ptr<BehindWidget> w) { renderNode_ = std::make_shared<RenderBehind>(); widget_ = std::move(w); }
    void mount(std::shared_ptr<Element> p) noexcept override { parent_ = p; renderNode_->setOwnerElement(shared_from_this()); }
    void update(std::shared_ptr<Widget> w) noexcept override { widget_ = std::move(w); }
    void unmount() noexcept override { parent_.reset(); }
    [[nodiscard]] bool handleEvent(const InputMessage& e) noexcept override {
        if (!(e.type_ == InputEventType::MouseButton && e.char_value_ != 0) && e.type_ != InputEventType::TouchDown) return false;
        if (const auto go = static_cast<BehindWidget&>(*widget_).pressed) go();
        XApplication::requestFrame();
        return true;
    }
};

}  // namespace

std::shared_ptr<Element> BehindWidget::createElement() noexcept { return std::make_shared<BehindElement>(std::static_pointer_cast<BehindWidget>(shared_from_this())); }

QuickWidgets buildQuick(QuickParts parts) {
    auto* q = new Quick;                             // (as long as the desktop runs)
    q->parts = std::move(parts);
    const QuickParts& p = q->parts;
    q->tiles = {
        {.id = "wifi", .icon = ICON_WIRELESS, .name = "Wi-Fi", .sw = p.wifi, .more = [q] { q->go(Quick::At::Wifi); }, .first = true},
        {.id = "bluetooth", .icon = ICON_BLUETOOTH, .name = "Bluetooth", .sw = p.bluetooth, .more = [q] { q->go(Quick::At::Bluetooth); }, .first = true},
        {.id = "airplane", .icon = ICON_AIRPLANE, .name = "Airplane Mode", .sw = p.airplane, .first = true},
        {.id = "dnd", .icon = ICON_BELL_OFF, .name = "Do Not Disturb", .sw = p.quiet, .first = true},
        {.id = "nightlight", .icon = ICON_SUN, .name = "Night Light", .sw = p.night, .first = true},
        {.id = "dark", .icon = ICON_MOON, .name = "Dark Mode", .sw = p.dark, .first = true},
        {.id = "saver", .icon = ICON_LEAF, .name = "Battery Saver", .sw = p.saver, .first = true},
        {.id = "microphone", .icon = ICON_MIC, .name = "Microphone", .sw = p.microphone_off, .inverse = true, .first = true},
        {.id = "awake", .icon = ICON_COFFEE, .name = "Keep Awake", .sw = p.awake, .first = true},
        {.id = "vpn", .icon = ICON_LOCK, .name = "VPN", .press = [q] {
            VpnConnectRequest r{};                   // (the first there is)
            tell("com.freebsdx.VPN", static_cast<uint32_t>(q->vpn ? VpnOpcode::Disconnect : VpnOpcode::Connect), r);
        }, .more = [q] { q->settings("vpn"); }, .first = true},
        {.id = "capture", .icon = ICON_SCREENSHOT, .name = "Screen Capture", .press = [q] { q->close(); if (g_capture) g_capture(CaptureWhat::Screen, false); }, .first = true},
        {.id = "game", .icon = ICON_GAMEPAD, .name = "Game Mode", .press = [q] {
            tell("com.freebsdx.GameMode", static_cast<uint32_t>(GameModeOpcode::SetEnabled), GameModeEnableRequest{q->game ? 0u : 1u, {}});
        }, .first = true},
        {.id = "filter", .icon = ICON_PALETTE, .name = "Color Filter", .sw = p.filter, .more = [q] { q->settings("colourfilter"); }},
        {.id = "mono", .icon = ICON_HEADPHONES, .name = "Mono Audio", .sw = p.mono},
        {.id = "motion", .icon = ICON_WAVE, .name = "Reduce Motion", .sw = p.motion},
        {.id = "remote", .icon = ICON_REMOTE, .name = "Remote Desktop", .press = [q] {
            // Without a password anyone on the network would be let in: that's set first.
            if (!q->remote && !q->remote_password) { q->settings("remotepassword"); return; }
            tell("com.freebsdx.RemoteDesktop", static_cast<uint32_t>(q->remote ? RemoteDesktopOpcode::Disable : RemoteDesktopOpcode::Enable));
        }, .more = [q] { q->settings("remotepassword"); }},
        {.id = "keylight", .icon = ICON_KEYBOARD, .name = "Keyboard Light", .sw = p.key_light},
        {.id = "textsize", .icon = ICON_ACCESSIBILITY, .name = "Text Size", .press = [q] { q->settings("textsize"); }},
    };
    for (const Tile& t : q->tiles) if (t.first) q->chosen.push_back(t.id);
    q->battery->setColor(kDim);
    q->window->setGap(14);
    q->window->setCrossAxisAlignment(CrossAxisAlignment::Stretch);
    q->window->setPadding(18);
    q->window->setBackgroundColor(kCard);
    q->window->setBorderRadius(16);
    q->window->setFixedSize(360, 0);              // (as tall as what's in it)
    q->window->setStackAnchor(StackAnchor::BottomRight);
    q->window->setMargin(0, 14, 76, 0);              // over the taskbar
    q->window->setVisibility(false);
    return {q->window, [q] { q->opened(); }, [q] { q->frame(); }, [q](const XBusMessage& m) { q->heard(m); },
            [q](int page) { q->next = page >= 0 && page <= 3 ? static_cast<Quick::At>(page) : Quick::At::Home; }};
}
