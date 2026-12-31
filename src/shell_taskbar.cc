// The taskbar's icons, the pictures of an app's windows over them, and Alt+Tab. The shell
// only says where a picture goes: the compositor draws it (WindowOpcode::Pictures).
#include "shell_panels.h"
#include "shell_windows.h"
#include "shell_taskbar_theme.h"
#include "xkit/application.h"
#include "xkit/translator.h"
#include "xkit/element.h"
#include "xkit/menu.h"
#include "xkit/overlay.h"
#include "xkit/render_node.h"
#include <chrono>
#include <tuple>
#include <vector>
#include "shared/icons.h"
#include "shared/snap_layouts.h"

namespace bar = fbx::xshell::bar;
namespace snaps = fbx::shared::snaps;

namespace {

using Widgets = std::vector<std::shared_ptr<Widget>>;
using Clock = std::chrono::steady_clock;
const Color kNone = kTransparent, kWhite = shellTheme().text, kDim = shellTheme().textSecondary,
            kCard = withAlpha(shellTheme().background, 0.97f), kOpen = shellTheme().textSecondary;

// ── Pictures ─────────────────────────────────────────────────────────────────

// Where each picture on the screen is.
std::map<const void*, WindowPicture> g_shown;

class PictureWidget : public Widget {
public:
    PictureWidget(uint32_t id, float w, float h) : id_(id) { setFixedSize(w, h); }
    [[nodiscard]] std::shared_ptr<Element> createElement() noexcept override;
    [[nodiscard]] uint32_t id() const noexcept { return id_; }
private:
    uint32_t id_;
};
class PictureElement : public Element {
public:
    explicit PictureElement(std::shared_ptr<PictureWidget> w) {
        renderNode_ = std::make_shared<RenderBox>(w->fixedWidth(), w->fixedHeight());
        renderNode_->setFixedSize(w->fixedWidth(), w->fixedHeight());
        widget_ = std::move(w);
    }
    ~PictureElement() noexcept override { g_shown.erase(this); }
    void mount(std::shared_ptr<Element> p) noexcept override { parent_ = p; renderNode_->setOwnerElement(shared_from_this()); XApplication::requestFrame(); }
    void update(std::shared_ptr<Widget> w) noexcept override { widget_ = std::move(w); }
    void unmount() noexcept override { g_shown.erase(this); parent_.reset(); }
    void syncState() noexcept override {                     // (as it was laid out last)
        const Offset o = renderNode_->getAbsoluteOffset();
        const Size s = renderNode_->getSize();
        if (s.width_ <= 0 || s.height_ <= 0) { XApplication::requestFrame(); return; }
        g_shown[this] = {static_cast<PictureWidget&>(*widget_).id(), o.x_, o.y_, s.width_, s.height_};
    }
};
std::shared_ptr<Element> PictureWidget::createElement() noexcept { return std::make_shared<PictureElement>(std::static_pointer_cast<PictureWidget>(shared_from_this())); }

void tellPictures() {
    static std::vector<WindowPicture> told;
    std::vector<WindowPicture> now;
    for (const auto& [_, p] : g_shown) now.push_back(p);
    const auto same = [](const WindowPicture& a, const WindowPicture& b) { return std::memcmp(&a, &b, sizeof(a)) == 0; };
    if (std::equal(now.begin(), now.end(), told.begin(), told.end(), same) || !g_shell_xbus) return;
    told = now;
    for (size_t at = 0; at == 0 || at < now.size(); at += std::size(WindowPictures{}.pictures_)) {
        WindowPictures m{};
        m.more_ = at ? 1 : 0;
        m.count_ = static_cast<uint32_t>(std::min(std::size(m.pictures_), now.size() - at));
        std::copy_n(now.begin() + static_cast<std::ptrdiff_t>(at), m.count_, m.pictures_);
        g_shell_xbus->Call("com.freebsdx.Window", static_cast<uint32_t>(WindowOpcode::Pictures), {reinterpret_cast<const uint8_t*>(&m), sizeof(m)}, nullptr);
    }
}

void tell(WindowOpcode op, uint32_t id) {
    if (g_shell_xbus) g_shell_xbus->Call("com.freebsdx.Window", static_cast<uint32_t>(op), {reinterpret_cast<const uint8_t*>(&id), sizeof(id)}, nullptr);
}

std::string cutTo(const std::string& s, size_t most) {
    if (s.size() <= most) return s;
    size_t n = most;
    while (n && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) --n;
    return s.substr(0, n) + "…";
}

// ── The row of icons ─────────────────────────────────────────────────────────

// Around the icons: it takes the pointer for all of them, so one can be dragged over others.
struct RowHandler {
    std::function<void(float x, bool right)> press;
    std::function<void(float x)> move, release;
};
class IconRowWidget : public Widget {
public:
    IconRowWidget(std::shared_ptr<Widget> row, RowHandler on) : row(std::move(row)), on(std::move(on)) {}
    [[nodiscard]] std::shared_ptr<Element> createElement() noexcept override;
    std::shared_ptr<Widget> row;
    RowHandler on;
    std::weak_ptr<RenderNode> node;
};
class IconRowElement : public Element {
public:
    explicit IconRowElement(std::shared_ptr<IconRowWidget> w) { widget_ = std::move(w); renderNode_ = std::make_shared<RenderFlexRow>(); }
    void mount(std::shared_ptr<Element> p) noexcept override {
        parent_ = p;
        renderNode_->setOwnerElement(shared_from_this());
        me().node = renderNode_;
        child_ = me().row->createElement();
        child_->mount(shared_from_this());
        renderNode_->addChild(child_->getRenderNode());
    }
    void update(std::shared_ptr<Widget> w) noexcept override { widget_ = std::move(w); }
    void unmount() noexcept override { if (child_) child_->unmount(); renderNode_->clearChildren(); parent_.reset(); }
    void onThemeChanged(const Theme& t) noexcept override { if (child_) child_->onThemeChanged(t); }
    void syncState() noexcept override { if (child_) child_->syncState(); }
    [[nodiscard]] bool handleEvent(const InputMessage& e) noexcept override {
        const auto x = static_cast<float>(e.value_a_);
        if (e.type_ == InputEventType::MouseMove) { me().on.move(x); return true; }
        if (e.type_ != InputEventType::MouseButton) return child_ && child_->handleEvent(e);
        const auto button = XApplication::pointerButton(e);
        if (button == XApplication::PointerButton::Middle) return false;
        if (e.char_value_ != 0) me().on.press(x, button == XApplication::PointerButton::Right);
        else if (button != XApplication::PointerButton::Right) me().on.release(x);
        return true;
    }
private:
    IconRowWidget& me() const { return static_cast<IconRowWidget&>(*widget_); }
    std::shared_ptr<Element> child_;
};
std::shared_ptr<Element> IconRowWidget::createElement() noexcept { return std::make_shared<IconRowElement>(std::static_pointer_cast<IconRowWidget>(shared_from_this())); }

struct Bar {
    static constexpr size_t kNo = static_cast<size_t>(-1);
    static constexpr float kIcon = 44.0f, kHigh = 40.0f;

    std::vector<SearchApp> apps;
    std::vector<std::string> pinned, order;
    std::vector<bar::Win> windows;                  // the one used last first; the workspace in view's before the others'
    uint8_t desk = 0;                               // that workspace
    std::shared_ptr<FlexRow> numbers = std::make_shared<FlexRow>();   // the workspaces, once there are several
    std::vector<uint8_t> numbered;
    uint8_t numbered_at = 0;
    std::vector<bar::Group> groups;
    bar::Rows rows;
    bool loaded = false;
    std::function<void(const std::vector<bar::Win>&)> changed;

    struct Icon { std::shared_ptr<ButtonWidget> shown; std::shared_ptr<ContainerWidget> mark; taskbar_theme::Badged badge; };
    std::map<std::string, Icon> icons;
    std::shared_ptr<FlexRow> row = std::make_shared<FlexRow>();
    std::shared_ptr<IconRowWidget> around;
    std::shared_ptr<FlexColumn> popup = std::make_shared<FlexColumn>(), switcher = std::make_shared<FlexColumn>();
    // All the windows (three fingers up): over the screen, dimmed; a click on one brings
    // it to the front, on nothing (or Esc, or three fingers down) puts it away.
    std::shared_ptr<FlexColumn> view_card = std::make_shared<FlexColumn>();
    std::shared_ptr<ContainerWidget> view_dim = std::make_shared<ContainerWidget>(1, 1);
    std::shared_ptr<StackWidget> view;
    bool view_was = false;

    size_t hover = kNo, held = kNo;
    float  held_at = 0;
    bool   dragging = false;
    Clock::time_point since{}, away{};
    std::string popped;                             // whose windows are shown
    uint32_t at = 0;                                // where Alt+Tab is
    std::map<uint32_t, std::shared_ptr<FlexColumn>> tiles;

    const SearchApp* appOf(const std::string& key) const {
        for (const auto& a : apps) if (a.id == key) return &a;
        return nullptr;
    }
    std::string nameOf(const std::string& key) const {
        if (const auto* a = appOf(key)) return a->name;
        if (key.starts_with("~")) return cutTo(key.substr(1), 40);
        return key.substr(key.rfind('.') + 1);
    }
    std::shared_ptr<Widget> picture(const std::string& key, float size) const {
        if (const auto* a = appOf(key); a && !a->icon.empty()) {
            auto p = std::make_shared<ImageWidget>(a->icon);
            p->setFixedSize(size, size);
            return p;
        }
        std::string first = nameOf(key);            // its first letter
        size_t n = 1;
        while (n < first.size() && (static_cast<unsigned char>(first[n]) & 0xC0) == 0x80) ++n;
        auto letter = std::make_shared<TextWidget>(first.empty() ? "?" : first.substr(0, n), size * 0.55f);
        letter->setColor(kWhite);
        auto tile = std::make_shared<FlexColumn>(Widgets{letter});
        tile->setFixedSize(size, size);
        tile->setBackgroundColor(ThemeRole::AccentSubtle);
        tile->setBorderRadius(size * 0.25f);
        tile->setMainAxisAlignment(MainAxisAlignment::Center);
        tile->setCrossAxisAlignment(CrossAxisAlignment::Center);
        return tile;
    }
    Icon& iconOf(const std::string& key) {
        Icon& i = icons[key];
        if (i.shown) return i;
        i.mark = std::make_shared<ContainerWidget>(6.0f, 3.0f);
        i.mark->setBorderRadius(radius::pill(3.0f));
        i.badge = taskbar_theme::badged(picture(key, 26.0f), 26.0f);
        auto inside = std::make_shared<FlexColumn>(Widgets{i.badge.shown, std::make_shared<Spacer>(1, 4), i.mark});
        inside->setCrossAxisAlignment(CrossAxisAlignment::Center);
        // (Pressed with the keyboard, it's clicked in its middle: the row sees that.)
        i.shown = std::make_shared<ButtonWidget>(inside, nullptr);
        i.shown->setFixedSize(kIcon, kHigh);
        i.shown->setPadding(3);
        i.shown->setBorderRadius(radius::control);
        return i;
    }

    // How many have room: the others are in a menu at the end.
    size_t shownOf(size_t all) const {
        int w = 0, h = 0;
        XApplication::windowSize(w, h);
        const auto room = static_cast<size_t>(std::max(3.0f, (static_cast<float>(w) - 700.0f) / (kIcon + 4.0f)));
        return all <= room ? all : room - 1;
    }
    void build() {
        groups = bar::groups(order, pinned, windows);
        std::erase_if(icons, [&](const auto& i) { return std::ranges::none_of(groups, [&](const auto& g) { return g.key == i.first; }); });
        row->clearChildren();
        const size_t n = shownOf(groups.size());
        for (size_t i = 0; i < n; ++i) {
            const auto& g = groups[i];
            Icon& c = iconOf(g.key);
            c.mark->setFixedSize(g.front ? 18.0f : g.windows.size() > 1 ? 11.0f : 6.0f, 3.0f);
            if (g.windows.empty()) c.mark->setBackgroundColor(kNone);
            else if (g.front)      c.mark->setBackgroundColor(ThemeRole::Accent);
            else                   c.mark->setBackgroundColor(kOpen);
            c.badge.say(bar::badgeText(g.badge));
            c.shown->setAccessibilityLabel(nameOf(g.key) + (g.windows.empty() ? "" : g.windows.size() == 1 ? tr(", open") : trf(", {0} windows", {std::to_string(g.windows.size())}))
                                           + (g.badge ? trf(", {0} waiting", {std::to_string(g.badge)}) : ""));
            // Its name on hovering it; an open one shows its windows' pictures instead.
            if (g.windows.empty()) row->addChild(taskbar_theme::tip(c.shown, nameOf(g.key)));
            else row->addChild(c.shown);
        }
        if (n < groups.size()) {
            static auto more = [] { auto b = std::make_shared<ButtonWidget>("»", nullptr); b->setFixedSize(kIcon, kHigh); b->setBackgroundColor(kNone); b->setAccessibilityLabel(tr("More apps")); return b; }();
            static auto more_tip = taskbar_theme::tip(more, "More apps");
            row->addChild(more_tip);
        }
        colour();
        XApplication::requestFrame();
    }
    void colour() {
        const Theme& bar = ThemeManager::getInstance().theme(g_shell_dark);   // (the bar follows light mode)
    const Color lit = bar.pressed, in_use = bar.hover;
        for (size_t i = 0; i < groups.size(); ++i)
            if (const auto it = icons.find(groups[i].key); it != icons.end())
                it->second.shown->setBackgroundColor(i == held || i == hover ? lit : groups[i].front ? in_use : kNone);
    }

    // ── The pointer ──
    size_t under(float x) const {
        const auto node = around->node.lock();
        if (!node) return kNo;
        const float in = x - node->getAbsoluteOffset().x_;
        const auto i = static_cast<size_t>(std::max(0.0f, in) / (kIcon + 4.0f));
        return in < 0 || i >= row->children().size() ? kNo : i;
    }
    overlay::Rect placeOf(size_t i) const {
        const auto node = around->node.lock();
        if (!node) return {};
        const Offset o = node->getAbsoluteOffset();
        return {o.x_ + static_cast<float>(i) * (kIcon + 4.0f), o.y_, kIcon, node->getSize().height_};
    }
    bool isMore(size_t i) const { return i != kNo && i + 1 == row->children().size() && shownOf(groups.size()) < groups.size(); }

    void press(float x, bool right) {
        const size_t i = under(x);
        if (i == kNo) return;
        if (right) { if (!isMore(i)) menu(i); return; }
        held = i;
        held_at = x;
        dragging = false;
        colour();
        XApplication::requestFrame();
    }
    void move(float x) {
        const size_t i = under(x);
        if (held != kNo && !isMore(held)) {
            if (!dragging && std::abs(x - held_at) > 10.0f) { dragging = true; close(); }
            if (dragging && i != kNo && !isMore(i) && i != held) {
                bar::moveTo(order, held, i);
                held = i;
                build();
            }
        }
        if (i != hover) {
            hover = i;
            since = Clock::now();
            colour();
            XApplication::requestFrame();
        }
    }
    void release(float x) {
        const size_t i = std::exchange(held, kNo);
        if (std::exchange(dragging, false)) {
            // (The pinned ones as they now are.)
            std::vector<std::string> now;
            for (const auto& k : order) if (std::ranges::find(pinned, k) != pinned.end()) now.push_back(k);
            if (now != pinned) { pinned = std::move(now); save(); }
        } else if (i != kNo && i == under(x)) {
            if (isMore(i)) rest(i);
            else click(i);
        }
        colour();
        XApplication::requestFrame();
    }
    void click(size_t i) {
        const bar::Group g = groups[i];
        switch (bar::click(g)) {
            case bar::Does::Open:     close(); open(g.key); break;
            case bar::Does::Raise:    close(); tell(WindowOpcode::Raise, g.windows[0].id); break;
            case bar::Does::Minimize: close(); tell(WindowOpcode::Minimize, g.windows[0].id); break;
            case bar::Does::Choose:   if (popped == g.key && popup->isVisible() && !by_hover) close(); else { show(i); by_hover = false; } break;
        }
    }
    void open(const std::string& key) { if (const auto* a = appOf(key)) launchApp(a->exec); }

    // ── Menus ──
    void menu(size_t i) {
        close();
        const bar::Group g = groups[i];
        const auto* a = appOf(g.key);
        std::vector<MenuItem> items;
        if (a) items.push_back({.label = tr(g.windows.empty() ? "Open" : "New Window"), .on_tap = [this, k = g.key] { open(k); }});
        if (a) items.push_back({.label = tr(g.pinned ? "Unpin from Taskbar" : "Pin to Taskbar"), .on_tap = [this, k = g.key] { pin(k); }});
        if (!g.windows.empty()) {
            if (!items.empty()) items.push_back(MenuItem::sep());
            items.push_back({.label = g.windows.size() == 1 ? tr("Close Window") : trf("Close All {0} Windows", {std::to_string(g.windows.size())}),
                             .on_tap = [g] { for (const auto& w : g.windows) tell(WindowOpcode::Close, w.id); }});
        }
        if (!items.empty()) Menu::showBelow(placeOf(i), std::move(items));
        XApplication::requestFrame();
    }
    void rest(size_t i) {
        close();
        std::vector<MenuItem> items;
        for (size_t n = shownOf(groups.size()); n < groups.size(); ++n)
            items.push_back({.label = nameOf(groups[n].key), .on_tap = [this, k = groups[n].key] {
                for (const auto& w : windows) if (bar::keyOf(w) == k) { tell(WindowOpcode::Raise, w.id); return; }
                open(k);
            }});
        Menu::showBelow(placeOf(i), std::move(items));
        XApplication::requestFrame();
    }

    // ── Pinning ──
    bool isPinned(const std::string& id) const { return std::ranges::find(pinned, id) != pinned.end(); }
    void pin(const std::string& id) {
        if (std::erase(pinned, id) == 0) {
            std::vector<std::string> now;             // where its icon is, if it has one
            pinned.push_back(id);
            for (const auto& k : order) if (isPinned(k)) now.push_back(k);
            if (std::ranges::find(now, id) == now.end()) now.push_back(id);
            pinned = std::move(now);
        }
        save();
        build();
    }
    static std::string setting(size_t i) { return i ? "shell.pinned." + std::to_string(i) : "shell.pinned"; }
    void save() {
        if (!g_shell_xbus || !loaded) return;
        auto pieces = bar::inPieces(pinned, sizeof(ConfigValue{}.value_) - 1);
        pieces.emplace_back();                        // (an empty one: no more)
        for (size_t i = 0; i < pieces.size() && i < 20; ++i) {
            ConfigValue kv{};
            std::strncpy(kv.key_, setting(i).c_str(), sizeof(kv.key_) - 1);
            std::strncpy(kv.value_, pieces[i].c_str(), sizeof(kv.value_) - 1);
            g_shell_xbus->Call("com.freebsdx.Configuration", 0x02, {reinterpret_cast<const uint8_t*>(&kv), sizeof(kv)}, nullptr);
        }
    }
    // A pinned setting changed (by the Welcome, #41): read them again, unless it's what's
    // here already (as after this shell's own save).
    unsigned reading = 0;                             // (a later reading drops an earlier one)
    // One that changes while they're being read starts that over: what was read of it already
    // is the old list, and stayed so until the desktop was restarted.
    void pinsChanged(size_t i, const std::string& value) {
        if (!asked) return;                           // (not read at all yet)
        const auto pieces = bar::inPieces(pinned, sizeof(ConfigValue{}.value_) - 1);
        if (loaded && value == (i < pieces.size() ? pieces[i] : std::string())) return;
        ++reading;
        pinned.clear();
        loaded = false;
        load();
    }
    void load(size_t i = 0) {
        if (!g_shell_xbus) return;
        char key[32]{};
        std::strncpy(key, setting(i).c_str(), sizeof(key) - 1);
        g_shell_xbus->Call("com.freebsdx.Configuration", 0x01, {reinterpret_cast<const uint8_t*>(key), sizeof(key)}, [this, i, now = reading](const XBusMessage& r) {
            if (now != reading) return;
            const char* v = reinterpret_cast<const char*>(r.payload_);
            const std::string piece(v, ::strnlen(v, sizeof(ConfigValue{}.value_) - 1));
            bar::addPiece(pinned, piece);
            if (!piece.empty() && i < 19) { load(i + 1); return; }
            std::erase_if(pinned, [this](const std::string& k) { return !appOf(k); });
            loaded = true;
            build();
        });
        if (i == 0) g_shell_xbus->Call("com.freebsdx.Shell", static_cast<uint32_t>(ShellOpcode::WindowRows), {}, nullptr);
    }

    // ── An app's windows ──
    bool by_hover = false;
    std::shared_ptr<FlexColumn> tile(const bar::Win& w, float wide, float high, bool closes, bool icon) {
        const auto shape = bar::pictureOf(w, wide, high);
        auto title = std::make_shared<TextWidget>(cutTo(w.title.empty() ? nameOf(bar::keyOf(w)) : w.title, static_cast<size_t>(wide / 8.5f)), 12.0f);
        title->setColor(w.minimized ? kDim : kWhite);
        auto head = std::make_shared<FlexRow>(Widgets{});
        head->setGap(7);
        head->setCrossAxisAlignment(CrossAxisAlignment::Center);
        if (icon) head->addChild(picture(bar::keyOf(w), 16.0f));
        head->addChild(title);
        head->addChild(std::make_shared<Spacer>(1, 1, true));
        if (closes) {
            auto x = std::make_shared<ButtonWidget>(ICON_CLOSE, [id = w.id] { tell(WindowOpcode::Close, id); });
            x->setBackgroundColor(kNone);
            x->setColor(kDim);
            x->setFixedSize(26, 24);
            x->setAccessibilityLabel(trf("Close {0}", {w.title}));
            head->addChild(x);
        }
        head->setFixedSize(wide, 24);
        auto middle = std::make_shared<FlexColumn>(Widgets{std::make_shared<PictureWidget>(w.id, shape.w, shape.h)});
        middle->setFixedSize(wide, high);
        middle->setMainAxisAlignment(MainAxisAlignment::Center);
        middle->setCrossAxisAlignment(CrossAxisAlignment::Center);
        auto b = std::make_shared<ButtonWidget>(middle, [this, id = w.id] { close(); endView(); tell(WindowOpcode::Raise, id); });
        b->setBackgroundColor(kNone);
        b->setPadding(0);
        b->setAccessibilityLabel(w.title);
        auto t = std::make_shared<FlexColumn>(Widgets{head, std::make_shared<Spacer>(1, 6), b});
        t->setPadding(10);
        t->setBorderRadius(radius::card);
        return t;
    }
    // Windows snapped together (#38): one picture of them as they share the screen; a
    // click brings them all back.
    std::shared_ptr<Widget> groupTile(uint32_t group, float wide, float high) {
        std::vector<const bar::Win*> in;
        for (const auto& w : windows) if (w.group == group && snaps::known(w.layout, w.zone)) in.push_back(&w);
        if (in.size() < 2) return nullptr;
        Widgets parts;
        auto screen = std::make_shared<ContainerWidget>(wide, high);
        screen->setBackgroundColor(ThemeRole::Background);
        screen->setBorderRadius(4);
        screen->setStackAnchor(StackAnchor::TopLeft);
        parts.push_back(screen);
        std::string names;
        for (const bar::Win* w : in) {
            const snaps::Rect r = snaps::zoneIn({0, 0, wide, high}, snaps::kAll[w->layout].zones[w->zone]);
            const auto shape = bar::pictureOf(*w, r.w, r.h);
            auto p = windowPicture(w->id, shape.w, shape.h);
            p->setStackAnchor(StackAnchor::TopLeft);
            p->setMargin(r.y + (r.h - shape.h) * 0.5f, 0, 0, r.x + (r.w - shape.w) * 0.5f);
            parts.push_back(p);
            names += (names.empty() ? "" : ", ") + (w->title.empty() ? nameOf(bar::keyOf(*w)) : w->title);
        }
        auto picture = std::make_shared<StackWidget>(std::move(parts));
        picture->setFixedSize(wide, high);
        auto title = std::make_shared<TextWidget>(cutTo(trf("Snapped: {0}", {names}), static_cast<size_t>(wide / 8.5f)), 12.0f);
        title->setColor(kWhite);
        auto head = std::make_shared<FlexRow>(Widgets{title});
        head->setFixedSize(wide, 24);
        head->setCrossAxisAlignment(CrossAxisAlignment::Center);
        auto b = std::make_shared<ButtonWidget>(picture, [this, id = in.front()->id] { close(); tell(WindowOpcode::RaiseGroup, id); });
        b->setBackgroundColor(kNone);
        b->setPadding(0);
        b->setAccessibilityLabel(trf("Snapped together: {0}", {names}));
        auto t = std::make_shared<FlexColumn>(Widgets{head, std::make_shared<Spacer>(1, 6), b});
        t->setPadding(10);
        t->setBorderRadius(radius::card);
        return t;
    }
    void show(size_t i) {
        const bar::Group& g = groups[i];
        if (g.windows.empty()) { close(); return; }
        int sw = 0, sh = 0;
        XApplication::windowSize(sw, sh);
        std::vector<uint32_t> snapped;                  // the groups its windows are in
        for (const auto& w : g.windows)
            if (w.group && std::ranges::find(snapped, w.group) == snapped.end() &&
                std::ranges::count_if(windows, [&](const bar::Win& o) { return o.group == w.group; }) > 1) snapped.push_back(w.group);
        const auto n = static_cast<float>(g.windows.size() + snapped.size());
        const float wide = std::clamp((static_cast<float>(sw) - 60.0f) / n - 24.0f, 70.0f, 220.0f), high = wide * 0.62f;
        auto line = std::make_shared<FlexRow>(Widgets{});
        line->setGap(4);
        for (const uint32_t group : snapped) if (auto t = groupTile(group, wide, high)) line->addChild(t);
        for (const auto& w : g.windows) line->addChild(tile(w, wide, high, true, false));
        popup->clearChildren();
        popup->addChild(line);
        const float all = n * (wide + 20.0f) + (n - 1) * 4.0f + 12.0f;
        const auto p = placeOf(i);
        const float x = std::clamp(p.x + p.w * 0.5f - all * 0.5f, 8.0f, std::max(8.0f, static_cast<float>(sw) - all - 8.0f));
        popup->setMargin(0, 0, static_cast<float>(sh) - p.y + 14.0f, x);
        popup->setVisibility(true);
        popped = g.key;
        shown_size = {x, p.y - 14.0f - (high + 62.0f), all, high + 62.0f};
        away = {};
        XApplication::requestFrame();
    }
    overlay::Rect shown_size{};
    void close() {
        since = Clock::now() + std::chrono::milliseconds(600);      // (not up again under a pointer that stays)
        if (!popup->isVisible()) return;
        popup->setVisibility(false);
        popup->clearChildren();
        popped.clear();
        XApplication::requestFrame();
    }

    // ── Alt+Tab ──
    void showSwitcher(uint32_t to) {
        close();
        if (!switcher->isVisible() || !tiles.contains(to)) {
            int sw = 0, sh = 0;
            XApplication::windowSize(sw, sh);
            const auto here = bar::onDesk(windows, desk);       // (it goes through this workspace's)
            const size_t n = here.size();
            float wide = n <= 4 ? 260.0f : n <= 10 ? 210.0f : n <= 18 ? 160.0f : 120.0f;
            const float most = static_cast<float>(sw) * 0.86f;
            wide = std::min(wide, most - 48.0f);
            const auto across = std::max<size_t>(1, static_cast<size_t>((most - 28.0f) / (wide + 28.0f)));
            switcher->clearChildren();
            tiles.clear();
            for (size_t i = 0; i < n; i += across) {
                auto line = std::make_shared<FlexRow>(Widgets{});
                line->setGap(8);
                for (size_t k = i; k < std::min(n, i + across); ++k) {
                    auto t = tile(here[k], wide, wide * 0.62f, false, true);
                    tiles[here[k].id] = t;
                    line->addChild(t);
                }
                switcher->addChild(line);
            }
            switcher->setVisibility(true);
        }
        at = to;
        for (auto& [id, t] : tiles) {
            if (id == at) t->setBackgroundColor(ThemeRole::AccentSubtle);
            else          t->setBackgroundColor(kNone);
        }
        for (const auto& w : windows) if (w.id == at) XApplication::announce(w.title);
        XApplication::requestFrame();
    }
    void endSwitcher() {
        if (!switcher->isVisible()) return;
        switcher->setVisibility(false);
        switcher->clearChildren();
        tiles.clear();
        XApplication::requestFrame();
    }

    // ── All the windows ──
    void showView() {
        close();
        endSwitcher();
        const auto here = bar::onDesk(windows, desk);
        if (here.empty()) { told(false); return; }
        int sw = 0, sh = 0;
        XApplication::windowSize(sw, sh);
        const size_t n = here.size();
        float wide = n <= 2 ? 440.0f : n <= 4 ? 360.0f : n <= 9 ? 280.0f : n <= 16 ? 210.0f : 160.0f;
        const float most = static_cast<float>(sw) * 0.9f;
        wide = std::min(wide, most - 48.0f);
        const auto across = std::max<size_t>(1, static_cast<size_t>((most - 28.0f) / (wide + 28.0f)));
        view_card->clearChildren();
        for (size_t i = 0; i < n; i += across) {
            auto line = std::make_shared<FlexRow>(Widgets{});
            line->setGap(12);
            for (size_t k = i; k < std::min(n, i + across); ++k) line->addChild(tile(here[k], wide, wide * 0.62f, true, true));
            view_card->addChild(line);
        }
        view_dim->setFixedSize(static_cast<float>(sw), static_cast<float>(sh));
        view->setVisibility(true);
        view_was = true;
        XApplication::announce(n == 1 ? tr("1 window") : trf("{0} windows", {std::to_string(n)}));
        XApplication::requestFrame();
    }
    void endView() {
        if (!view->isVisible()) return;
        view->setVisibility(false);
        view_card->clearChildren();
        XApplication::requestFrame();
    }
    // The compositor is told it's over (however it went: a window picked, Esc, a click
    // on nothing), so three fingers down then shows the desktop again.
    static void told(bool open) {
        if (!g_shell_xbus) return;
        uint32_t on = open ? 1u : 0u;
        g_shell_xbus->Call("com.freebsdx.Shell", static_cast<uint32_t>(ShellOpcode::AllWindows),
                           {reinterpret_cast<const uint8_t*>(&on), sizeof(on)}, nullptr);
    }

    // ── Workspaces ──
    void deskIs(uint8_t now) {
        desk = now;
        number();
    }
    void number() {
        const auto shown = bar::desks(windows, desk);
        if (shown == numbered && numbered_at == desk) return;
        numbered = shown;
        numbered_at = desk;
        numbers->clearChildren();
        for (const uint8_t d : shown) {
            auto b = std::make_shared<ButtonWidget>(std::to_string(d + 1), [d] {
                if (!g_shell_xbus) return;
                WinWorkspaceRequest q{};                     // (no window: just go there)
                q.workspace_idx_ = d;
                g_shell_xbus->Call("com.freebsdx.Window", static_cast<uint32_t>(WindowOpcode::SetWorkspace),
                                   {reinterpret_cast<const uint8_t*>(&q), sizeof(q)}, nullptr);
            });
            b->setKey("workspace:" + std::to_string(d));
            b->setFixedSize(26.0f, 28.0f);
            b->setPadding(3);
            b->setBorderRadius(radius::control);
            if (d == desk) b->setBackgroundColor(ThemeRole::AccentSubtle);
            else           b->setBackgroundColor(kNone);
            b->setAccessibilityLabel(trf(d == desk ? "Workspace {0}, in view" : "Workspace {0}", {std::to_string(d + 1)}));
            numbers->addChild(b);
        }
        numbers->setVisibility(!shown.empty());
        XApplication::requestFrame();
    }

    void sees(const WindowRow& r) {
        auto list = rows.take(r);
        if (!list || *list == windows) return;
        windows = std::move(*list);
        if (changed) changed(windows);
        build();
        number();
        if (view->isVisible()) showView();               // (one closed from it, or opened)
        if (popup->isVisible()) {                       // one closed, or a title changed
            for (size_t i = 0; i < groups.size(); ++i) if (groups[i].key == popped && !groups[i].windows.empty()) { const bool h = by_hover; show(i); by_hover = h; return; }
            close();
        }
    }

    // Before each frame, on the thread that draws: everything here is.
    bool asked = false;
    void frame() {
        if (!asked && g_shell_xbus) { asked = true; load(); }      // what's pinned, what's open already
        if (view_was && !view->isVisible()) {
            view_was = false;
            view_card->clearChildren();
            told(false);
        }
        if (view->isVisible() && bar::onDesk(windows, desk).empty()) endView();      // (the last one closed in it)
        float x = 0, y = 0;
        XApplication::cursorPosition(x, y);
        const auto now = Clock::now();
        const auto inside = [&](const overlay::Rect& r) { return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; };
        const auto row_at = [&] {
            const auto node = around->node.lock();
            if (!node) return false;
            const Offset o = node->getAbsoluteOffset();
            return inside({o.x_, o.y_ - 8.0f, node->getSize().width_, node->getSize().height_ + 16.0f});
        };
        const bool on_row = row_at();
        if (!on_row && hover != kNo) { hover = kNo; held = kNo; dragging = false; colour(); }
        bool waiting = false;
        bool menu_open = false;
        for (const auto& o : OverlayManager::instance().overlays()) menu_open |= o.interactive;
        if (hover != kNo && !dragging && held == kNo && !menu_open && !switcher->isVisible() && hover < groups.size() && !isMore(hover) &&
            !groups[hover].windows.empty() && popped != groups[hover].key) {
            // At once if another's are up: going along the icons.
            if (popup->isVisible() || now - since > std::chrono::milliseconds(400)) { show(hover); by_hover = true; }
            else waiting = true;
        }
        if (popup->isVisible()) {
            const bool over = inside(shown_size) || (on_row && hover != kNo && hover < groups.size() && groups[hover].key == popped);
            if (over) away = {};
            else if (away == Clock::time_point{}) away = now;
            if (!over && now - away > std::chrono::milliseconds(350)) close();
            else waiting |= !over;
        }
        tellPictures();
        tellSpots();
        if (g_shown.size() != had_) { had_ = g_shown.size(); settle_ = 4; }
        if (waiting || settle_ > 0) { if (settle_) --settle_; XApplication::requestFrame(); }
    }
    // Where each window's button is, for the compositor: a minimized one shrinks into it.
    // (Sent when it's changed; known once the row is laid out, so it's looked at each frame.)
    std::vector<std::tuple<uint32_t, int16_t, int16_t>> spots_told_;
    void tellSpots() {
        if (!g_shell_xbus) return;
        std::vector<std::tuple<uint32_t, int16_t, int16_t>> spots;
        const size_t shown = std::min(row->children().size(), groups.size());
        for (size_t i = 0; i < shown && spots.size() < 31; ++i) {
            if (isMore(i)) continue;
            const overlay::Rect r = placeOf(i);
            if (r.w <= 0) return;                         // (not laid out yet)
            for (const auto& w : groups[i].windows)
                if (spots.size() < 31) spots.emplace_back(w.id, static_cast<int16_t>(r.x + r.w * 0.5f), static_cast<int16_t>(r.y + r.h * 0.5f));
        }
        if (spots == spots_told_) return;
        spots_told_ = spots;
        TaskbarSpots m{};
        m.count_ = static_cast<uint32_t>(spots.size());
        for (size_t k = 0; k < spots.size(); ++k)
            m.spots_[k] = {std::get<0>(spots[k]), std::get<1>(spots[k]), std::get<2>(spots[k])};
        g_shell_xbus->Call("com.freebsdx.Shell", static_cast<uint32_t>(ShellOpcode::TaskbarSpots), {reinterpret_cast<const uint8_t*>(&m), sizeof(m)}, nullptr);
    }

    int settle_ = 4;                                    // (where a picture is is known the frame after;
    size_t had_ = 0;                                    //  that they've gone, too)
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
        const auto& panels = static_cast<BehindWidget&>(*widget_).panels;
        if (const auto stack = parent_.lock())
            for (const auto& n : stack->getRenderNode()->children()) {
                const auto owner = n->getOwnerElement();
                const auto w = owner ? owner->sourceWidget() : nullptr;
                if (!w || !w->isVisible() || std::ranges::find(panels, w) == panels.end()) continue;
                const Offset o = n->getAbsoluteOffset();
                const auto size = n->getSize();
                const float x = static_cast<float>(e.value_a_), y = static_cast<float>(e.value_b_);
                if (x >= o.x_ && y >= o.y_ && x < o.x_ + size.width_ && y < o.y_ + size.height_) return true;
            }
        if (const auto go = static_cast<BehindWidget&>(*widget_).pressed) go();
        XApplication::requestFrame();
        return true;
    }
};

}  // namespace

std::shared_ptr<Element> BehindWidget::createElement() noexcept { return std::make_shared<BehindElement>(std::static_pointer_cast<BehindWidget>(shared_from_this())); }

std::shared_ptr<Widget> windowPicture(uint32_t id, float w, float h) { return std::make_shared<PictureWidget>(id, w, h); }

std::function<void(size_t, const std::string&)> g_pins_changed;

TaskbarWidgets buildTaskbar(std::vector<SearchApp> apps, std::function<void(const std::vector<bar::Win>&)> changed) {
    auto* b = new Bar;                                  // (as long as the desktop runs)
    b->apps = std::move(apps);
    b->changed = std::move(changed);
    b->row->setGap(4);
    b->row->setCrossAxisAlignment(CrossAxisAlignment::Center);
    b->around = std::make_shared<IconRowWidget>(b->row, RowHandler{[b](float x, bool r) { b->press(x, r); }, [b](float x) { b->move(x); }, [b](float x) { b->release(x); }});
    for (const auto& card : {b->popup, b->switcher}) {
        card->setBackgroundColor(kCard);
        card->setBorderRadius(radius::card);
        card->setVisibility(false);
    }
    b->popup->setPadding(6);
    b->popup->setStackAnchor(StackAnchor::BottomLeft);
    b->switcher->setPadding(14);
    b->switcher->setGap(8);
    b->switcher->setCrossAxisAlignment(CrossAxisAlignment::Center);
    b->switcher->setStackAnchor(StackAnchor::Center);
    b->numbers->setGap(2);
    b->numbers->setCrossAxisAlignment(CrossAxisAlignment::Center);
    b->numbers->setVisibility(false);
    b->view_card->setBackgroundColor(kNone);
    b->view_card->setGap(14);
    b->view_card->setCrossAxisAlignment(CrossAxisAlignment::Center);
    b->view_card->setStackAnchor(StackAnchor::Center);
    b->view_dim->setBackgroundColor(ThemeRole::Background, 0.62f);
    b->view_dim->setStackAnchor(StackAnchor::TopLeft);
    auto away = std::make_shared<BehindWidget>([b] { b->endView(); });
    away->setStackAnchor(StackAnchor::TopLeft);
    b->view = std::make_shared<StackWidget>(Widgets{b->view_dim, away, b->view_card});
    b->view->setVisibility(false);
    g_pins_changed = [b](size_t i, const std::string& value) { b->pinsChanged(i, value); };
    return {b->around, b->popup, b->switcher, b->view,
            [b] { b->frame(); },
            [b](const WindowRow& r) { b->sees(r); }, [b](uint32_t id) { b->showSwitcher(id); }, [b] { b->endSwitcher(); },
            [b](bool open) { if (open) b->showView(); else b->endView(); },
            [b](const std::string& id) { return b->isPinned(id); }, [b](const std::string& id) { b->pin(id); },
            [b]() -> const std::vector<bar::Win>& { return b->windows; }, b->numbers, [b](uint8_t now) { b->deskIs(now); },
            [b](std::vector<SearchApp> now) {
                b->apps = std::move(now);
                b->icons.clear();                        // (one may have its picture now, or another)
                if (b->loaded) std::erase_if(b->pinned, [b](const std::string& k) { return !b->appOf(k); });
                b->build();
            }};
}
