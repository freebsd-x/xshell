// Snap layouts and snap assist (#38), the shell's part. The compositor says when the panel
// of layouts goes up under a window's maximize button (or with Super+Z) and what snap
// assist offers; the shell draws them and says what was chosen (ShellOpcode::SnapPlace).
// Where the panel and its tiles are comes from shared/snap_layouts.h, as the compositor's.
#include "shell_panels.h"
#include "shell_windows.h"
#include "shared/snap_layouts.h"
#include "xkit/application.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

namespace snaps = fbx::shared::snaps;
namespace bar = fbx::xshell::bar;

namespace {

using Widgets = std::vector<std::shared_ptr<Widget>>;
const Color kCard = withAlpha(shellTheme().background, 0.97f), kTile = shellTheme().surfaceRaised, kZone = shellTheme().pressed,
            kWhite = shellTheme().text, kDim = shellTheme().textSecondary,
            kAssist = withAlpha(shellTheme().background, 0.78f), kNone = kTransparent;

void send(uint32_t surface_id, uint32_t group, uint8_t layout, uint8_t zone) {
    if (!g_shell_xbus) return;
    SnapPlace p{};
    p.surface_id_ = surface_id;
    p.group_ = group;
    p.layout_ = layout;
    p.zone_ = zone;
    g_shell_xbus->Call("com.freebsdx.Shell", static_cast<uint32_t>(ShellOpcode::SnapPlace), {reinterpret_cast<const uint8_t*>(&p), sizeof(p)}, nullptr);
}

std::string cut(const std::string& s, size_t most) {
    if (s.size() <= most) return s;
    size_t n = most;
    while (n && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) --n;
    return s.substr(0, n) + "…";
}

struct Snap {
    std::function<const std::vector<bar::Win>&()> windows;
    std::shared_ptr<FlexColumn> panel = std::make_shared<FlexColumn>(), assist = std::make_shared<FlexColumn>();
    std::shared_ptr<Spacer> keys = std::make_shared<Spacer>(0, 0);     // visible: the keyboard is wanted

    // ── The panel of layouts ──
    SnapPanel shown{};
    snaps::Rect at{};
    struct Zone { uint8_t layout, zone; std::shared_ptr<ButtonWidget> button; };
    std::vector<Zone> zones;                       // as they're in the panel, first first
    size_t lit = static_cast<size_t>(-1);          // the one the pointer or the arrows are on

    void showPanel(const SnapPanel& p) {
        shown = p;
        const auto list = snaps::shown(p.layouts_);
        if (list.empty()) { hidePanel(false); return; }
        at = snaps::panelAt(p.anchor_x_, p.anchor_y_, {static_cast<float>(p.area_x_), static_cast<float>(p.area_y_),
                            static_cast<float>(p.area_w_), static_cast<float>(p.area_h_)}, list.size());
        zones.clear();
        lit = static_cast<size_t>(-1);
        Widgets parts;
        const snaps::Rect here{0, 0, at.w, at.h};
        for (size_t i = 0; i < list.size(); ++i) {
            const snaps::Layout& l = snaps::kAll[list[i]];
            const snaps::Rect t = snaps::tileAt(here, i);
            auto tile = std::make_shared<ContainerWidget>(t.w, t.h);
            tile->setBackgroundColor(kTile);
            tile->setBorderRadius(radius::control);
            tile->setStackAnchor(StackAnchor::TopLeft);
            tile->setMargin(t.y, 0, 0, t.x);
            parts.push_back(tile);
            for (uint8_t z = 0; z < l.count; ++z) {
                const snaps::Rect r = snaps::zoneIn({t.x + 3, t.y + 3, t.w - 6, t.h - 6}, l.zones[z]);
                const uint8_t layout = list[i];
                auto b = std::make_shared<ButtonWidget>(std::make_shared<Spacer>(1, 1), [this, layout, z] { choose(layout, z); });
                b->setFixedSize(r.w, r.h);
                b->setPadding(0);
                b->setBorderRadius(3);
                b->setBackgroundColor(kZone);
                b->setStackAnchor(StackAnchor::TopLeft);
                b->setMargin(r.y, 0, 0, r.x);
                b->setAccessibilityLabel(fbx::xkit::trf("{0}, part {1} of {2}", {fbx::xkit::tr(l.name), std::to_string(z + 1), std::to_string(l.count)}));
                zones.push_back({layout, z, b});
                parts.push_back(b);
            }
        }
        auto inside = std::make_shared<StackWidget>(std::move(parts));
        inside->setFixedSize(at.w, at.h);
        panel->clearChildren();
        panel->addChild(inside);
        panel->setFixedSize(at.w, at.h);
        panel->setMargin(at.y, 0, 0, at.x);
        panel->setVisibility(true);
        keys->setVisibility(p.by_keys_ != 0 || assist->isVisible());
        if (p.by_keys_) light(0);
        XApplication::requestFrame();
    }
    // `told`: the compositor's to know (it put it away itself otherwise).
    void hidePanel(bool told) {
        const bool was = panel->isVisible();
        panel->setVisibility(false);
        panel->clearChildren();
        zones.clear();
        lit = static_cast<size_t>(-1);
        keys->setVisibility(assist->isVisible());
        if (was && told) send(0, 0, 0, 0);
        XApplication::requestFrame();
    }
    void choose(uint8_t layout, uint8_t zone) {
        const uint32_t id = shown.surface_id_;
        hidePanel(false);
        send(id, 0, layout, zone);
    }
    void light(size_t i) {
        if (i == lit) return;
        if (lit < zones.size()) zones[lit].button->setBackgroundColor(kZone);
        lit = i;
        if (lit < zones.size()) {
            zones[lit].button->setBackgroundColor(ThemeRole::Accent);
            if (shown.by_keys_) XApplication::announce(zones[lit].button->accessibilityLabel());
        }
        XApplication::requestFrame();
    }
    // Arrows: along the zones, or to the row of layouts above or below.
    bool move(int dx, int dy) {
        if (!panel->isVisible() || !shown.by_keys_ || zones.empty()) return false;
        if (lit >= zones.size()) { light(0); return true; }
        if (dx) { light(static_cast<size_t>(std::clamp<long>(static_cast<long>(lit) + dx, 0, static_cast<long>(zones.size()) - 1))); return true; }
        const auto list = snaps::shown(shown.layouts_);
        const auto tile = static_cast<long>(std::find(list.begin(), list.end(), zones[lit].layout) - list.begin());
        const long to = tile + dy * static_cast<long>(snaps::kPerRow);
        if (to < 0 || to >= static_cast<long>(list.size())) return true;
        for (size_t i = 0; i < zones.size(); ++i) if (zones[i].layout == list[static_cast<size_t>(to)]) { light(i); break; }
        return true;
    }

    // ── Snap assist ──
    SnapAssist offered{};
    void showAssist(const SnapAssist& a) {
        offered = a;
        const auto& all = windows();
        std::vector<const bar::Win*> may;
        for (uint32_t i = 0; i < std::min<uint32_t>(a.count_, std::size(a.ids_)); ++i)
            for (const auto& w : all) if (w.id == a.ids_[i]) may.push_back(&w);
        if (may.empty() || a.w_ < 120 || a.h_ < 100) { hideAssist(false); return; }
        constexpr float kPad = 18, kGap = 12, kHead = 34;
        const float room_w = a.w_ - 2 * kPad, room_h = a.h_ - 2 * kPad - kHead;
        // As many across as are wide enough; as many rows as there's room for.
        const auto across = static_cast<size_t>(std::max(1.0f, std::floor((room_w + kGap) / (170.0f + kGap))));
        const float wide = std::min(240.0f, (room_w - static_cast<float>(across - 1) * kGap) / static_cast<float>(across));
        const float high = wide * 0.62f, tile_h = high + 30.0f;
        const auto rows = static_cast<size_t>(std::max(1.0f, std::floor((room_h + kGap) / (tile_h + kGap))));
        auto title = std::make_shared<TextWidget>(fbx::xkit::tr("Choose a window to put here"), textSize(TextRole::Subtitle));
        title->setColor(kWhite);
        assist->clearChildren();
        assist->addChild(title);
        for (size_t r = 0; r < rows && r * across < may.size(); ++r) {
            auto line = std::make_shared<FlexRow>(Widgets{});
            line->setGap(kGap);
            for (size_t k = r * across; k < std::min(may.size(), (r + 1) * across); ++k) line->addChild(tile(*may[k], wide, high));
            assist->addChild(line);
        }
        assist->setFixedSize(a.w_, a.h_);
        assist->setMargin(a.y_, 0, 0, a.x_);
        assist->setVisibility(true);
        keys->setVisibility(true);
        XApplication::announce(fbx::xkit::tr("Choose a window to put beside it"));
        XApplication::requestFrame();
    }
    std::shared_ptr<Widget> tile(const bar::Win& w, float wide, float high) {
        const auto shape = bar::pictureOf(w, wide, high);
        auto middle = std::make_shared<FlexColumn>(Widgets{windowPicture(w.id, shape.w, shape.h)});
        middle->setFixedSize(wide, high);
        middle->setMainAxisAlignment(MainAxisAlignment::Center);
        middle->setCrossAxisAlignment(CrossAxisAlignment::Center);
        auto name = std::make_shared<TextWidget>(cut(w.title.empty() ? bar::keyOf(w) : w.title, static_cast<size_t>(wide / 8.0f)), 12.0f);
        name->setColor(w.minimized ? kDim : kWhite);
        auto inside = std::make_shared<FlexColumn>(Widgets{middle, name});
        inside->setGap(6);
        auto b = std::make_shared<ButtonWidget>(inside, [this, id = w.id] {
            const SnapAssist a = offered;
            hideAssist(false);
            send(id, a.group_, a.layout_, a.zone_);
        });
        b->setBackgroundColor(kNone);
        b->setPadding(4);
        b->setBorderRadius(radius::control);
        b->setAccessibilityLabel(w.title.empty() ? bar::keyOf(w) : w.title);
        return b;
    }
    void hideAssist(bool told) {
        const bool was = assist->isVisible();
        assist->setVisibility(false);
        assist->clearChildren();
        offered = {};
        keys->setVisibility(panel->isVisible() && shown.by_keys_);
        if (was && told) send(0, 0, 0, 0);
        XApplication::requestFrame();
    }

    void heard(const XBusMessage& m) {
        if (m.opcode_ == static_cast<uint32_t>(ShellOpcode::SnapPanel)) {
            SnapPanel p{};
            std::memcpy(&p, m.payload_, sizeof(p));
            if (p.surface_id_) showPanel(p); else hidePanel(false);
        } else if (m.opcode_ == static_cast<uint32_t>(ShellOpcode::SnapAssist)) {
            SnapAssist a{};
            std::memcpy(&a, m.payload_, sizeof(a));
            if (a.group_) showAssist(a); else hideAssist(false);
        }
    }
    // Esc: whichever is up goes, the panel first.
    bool cancel() {
        if (panel->isVisible()) { hidePanel(true); return true; }
        if (assist->isVisible()) { hideAssist(true); return true; }
        return false;
    }
    bool enter() {
        if (!panel->isVisible() || !shown.by_keys_ || lit >= zones.size()) return false;
        choose(zones[lit].layout, zones[lit].zone);
        return true;
    }
    // The zone under the pointer lights up, as in Windows 11.
    void frame() {
        if (!panel->isVisible() || zones.empty()) return;
        float x = 0, y = 0;
        XApplication::cursorPosition(x, y);
        snaps::Spot s{};
        if (!snaps::spotAt(at, shown.layouts_, x, y, s)) { if (!shown.by_keys_) light(static_cast<size_t>(-1)); return; }
        for (size_t i = 0; i < zones.size(); ++i) if (zones[i].layout == s.layout && zones[i].zone == s.zone) { light(i); break; }
    }
};

}  // namespace

SnapWidgets buildSnap(std::function<const std::vector<bar::Win>&()> windows) {
    auto* s = new Snap;                                 // (as long as the desktop runs)
    s->windows = std::move(windows);
    for (const auto& card : {s->panel, s->assist}) {
        card->setStackAnchor(StackAnchor::TopLeft);
        card->setVisibility(false);
    }
    s->panel->setBackgroundColor(kCard);
    s->panel->setBorderRadius(radius::card);
    s->assist->setBackgroundColor(kAssist);
    s->assist->setBorderRadius(radius::card);
    s->assist->setPadding(18);
    s->assist->setGap(12);
    s->keys->setVisibility(false);
    return {s->panel, s->assist, s->keys,
            [s] { s->frame(); },
            [s](const XBusMessage& m) { s->heard(m); },
            [s](int dx, int dy) { return s->move(dx, dy); },
            [s] { return s->enter(); },
            [s] { return s->cancel(); }};
}
