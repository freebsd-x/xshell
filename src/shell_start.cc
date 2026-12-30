// The Start menu: what's pinned, which can be dragged about, the files used lately, all the
// apps from A to Z, and leaving at the bottom. Typing goes on in the search window.
#include "shell_panels.h"
#include "shell_windows.h"
#include "shared/icons.h"
#include "xkit/application.h"
#include "xkit/translator.h"
#include "xkit/sign_in.h"
#include "xkit/element.h"
#include "xkit/dialog.h"
#include "xkit/menu.h"
#include "xkit/render_node.h"
#include "xshell/shell_sandbox.h"

#include <pwd.h>
#include <unistd.h>

#include <algorithm>
#include <cstring>

namespace bar = fbx::xshell::bar;

namespace {

using Widgets = std::vector<std::shared_ptr<Widget>>;
const Color kNone = kTransparent, kWhite = shellTheme().text, kDim = shellTheme().textSecondary,
            kCard = withAlpha(shellTheme().background, 0.97f), kButton = shellTheme().hover, kLit = shellTheme().pressed,
            kDanger = shellTheme().dangerFill;
constexpr size_t kAcross = 6, kRecent = 6, kNo = static_cast<size_t>(-1);
constexpr float kWide = 96, kHigh = 88, kGap = 4;
// Pinned until it's changed, those there are.
constexpr const char* kFirst[] = {"browser", "files", "mail", "calendar", "notes", "texteditor", "settings", "terminal", "imageviewer",
                                  "musicplayer", "videoplayer", "pdfviewer", "camera", "maps", "weather", "clock", "calculator", "contacts"};

std::string cutTo(const std::string& s, size_t most) {
    if (s.size() <= most) return s;
    size_t n = most;
    while (n && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) --n;
        return s.substr(0, n) + "…";
}

// As much of `s` as fits in `room` px at `size`, with "…" if it was cut. (Counted in
// pixels, not bytes: a Korean letter is three bytes and about one Latin capital wide.)
std::string fitTo(const std::string& s, float room, float size) {
    const float fs = size * fbx::xkit::textScale();
    const auto width = [fs](const std::string& t) { return fbx::xrender::FontManager::measureText(t, fs); };
    if (width(s) <= room) return s;
    size_t n = s.size();
    while (n) {
        do --n; while (n && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80);
        std::string cut = s.substr(0, n);
        while (!cut.empty() && cut.back() == ' ') cut.pop_back();
        if (width(cut + "…") <= room) return cut + "…";
    }
    return "…";
}

// Around the pinned icons: it takes the pointer for all of them, so one can be dragged
// over others. Around a row of All apps: it takes the right button only.
struct GridHandler {
    std::function<void(float x, float y, bool right)> press;
    std::function<void(float x, float y)> move, release;
};
class IconGridWidget : public Widget {
public:
    IconGridWidget(std::shared_ptr<Widget> in, GridHandler on) : in(std::move(in)), on(std::move(on)) {}
    [[nodiscard]] std::shared_ptr<Element> createElement() noexcept override;
    std::shared_ptr<Widget> in;
    GridHandler on;
    std::weak_ptr<RenderNode> node;
};
class IconGridElement : public Element {
public:
    explicit IconGridElement(std::shared_ptr<IconGridWidget> w) { widget_ = std::move(w); renderNode_ = std::make_shared<RenderFlexRow>(); }
    void mount(std::shared_ptr<Element> p) noexcept override {
        parent_ = p;
        renderNode_->setOwnerElement(shared_from_this());
        me().node = renderNode_;
        child_ = me().in->createElement();
        child_->mount(shared_from_this());
        renderNode_->addChild(child_->getRenderNode());
    }
    void update(std::shared_ptr<Widget> w) noexcept override { widget_ = std::move(w); }
    void unmount() noexcept override { if (child_) child_->unmount(); renderNode_->clearChildren(); parent_.reset(); }
    void onThemeChanged(const Theme& t) noexcept override { if (child_) child_->onThemeChanged(t); }
    void syncState() noexcept override { if (child_) child_->syncState(); }
    [[nodiscard]] bool handleEvent(const InputMessage& e) noexcept override {
        const auto x = static_cast<float>(e.value_a_), y = static_cast<float>(e.value_b_);
        const auto button = XApplication::pointerButton(e);
        const bool presses = e.type_ == InputEventType::MouseButton, right = presses && button == XApplication::PointerButton::Right;
        if (!me().on.move && !(right && e.char_value_ != 0)) return child_ && child_->handleEvent(e);   // (only the right button)
        if (e.type_ == InputEventType::MouseMove) { me().on.move(x, y); return true; }
        if (!presses) return child_ && child_->handleEvent(e);
        if (button == XApplication::PointerButton::Middle) return false;
        if (e.char_value_ != 0) me().on.press(x, y, right);
        else if (button != XApplication::PointerButton::Right) me().on.release(x, y);
        return true;
    }
private:
    IconGridWidget& me() const { return static_cast<IconGridWidget&>(*widget_); }
    std::shared_ptr<Element> child_;
};
std::shared_ptr<Element> IconGridWidget::createElement() noexcept { return std::make_shared<IconGridElement>(std::static_pointer_cast<IconGridWidget>(shared_from_this())); }

struct Start {
    std::vector<SearchApp> apps;                     // from A to Z
    TaskbarWidgets bar;
    std::function<void(const std::string&)> search;

    std::shared_ptr<FlexColumn> window = std::make_shared<FlexColumn>(), body = std::make_shared<FlexColumn>(),
                                grid = std::make_shared<FlexColumn>(), foot = std::make_shared<FlexColumn>();
    std::shared_ptr<TextInputWidget> input = std::make_shared<TextInputWidget>("");
    std::shared_ptr<ScrollViewWidget> scroll;
    std::shared_ptr<IconGridWidget> around;
    std::string name, login;

    std::vector<std::string> pinned;
    bool loaded = false, all = false;
    std::vector<std::string> coming;                 // what's pinned, while it's being read
    unsigned reading = 0;                            // (a later reading drops an earlier one)

    // What the arrow keys go over, a row at a time.
    struct Cell { std::shared_ptr<ButtonWidget> shown; std::string says; std::function<void()> open; };
    std::vector<std::vector<Cell>> rows;
    size_t row = kNo, column = 0;

    // The pointer on the pinned ones.
    size_t held = kNo;
    float  held_x = 0, held_y = 0;
    bool   dragging = false;

    void have(std::vector<SearchApp> now) {
        apps = std::move(now);
        std::erase_if(apps, [](const SearchApp& a) { return a.id.empty(); });
        std::ranges::sort(apps, [](const SearchApp& a, const SearchApp& b) { return ::strcasecmp(a.name.c_str(), b.name.c_str()) < 0; });
        if (loaded) std::erase_if(pinned, [this](const std::string& k) { return !appOf(k); });
    }
    const SearchApp* appOf(const std::string& id) const {
        const auto it = std::ranges::find(apps, id, &SearchApp::id);
        return it == apps.end() ? nullptr : &*it;
    }

    // ── What's pinned ───────────────────────────────────────────────────────
    static std::string setting(size_t i) { return i ? "shell.start." + std::to_string(i) : "shell.start"; }
    void load(size_t i = 0) {
        if (!g_shell_xbus) return;
        if (i == 0) { ++reading; coming.clear(); }
        char key[32]{};
        std::strncpy(key, setting(i).c_str(), sizeof(key) - 1);
        g_shell_xbus->Call("com.freebsdx.Configuration", 0x01, {reinterpret_cast<const uint8_t*>(key), sizeof(key)}, [this, i, now = reading](const XBusMessage& r) {
            if (now != reading) return;
            const char* v = reinterpret_cast<const char*>(r.payload_);
            const std::string piece(v, ::strnlen(v, sizeof(ConfigValue{}.value_) - 1));
            bar::addPiece(coming, piece);
            if (!piece.empty() && i < 19) { load(i + 1); return; }
            pinned = std::move(coming);
            if (pinned.empty()) for (const char* f : kFirst) pinned.push_back(std::string("com.freebsdx.") + f);
            std::erase_if(pinned, [this](const std::string& k) { return !appOf(k); });   // ("-": none, as was wanted)
            loaded = true;
            if (window->isVisible()) show();
        });
    }
    void save() {
        if (!g_shell_xbus || !loaded) return;
        auto pieces = bar::inPieces(pinned.empty() ? std::vector<std::string>{"-"} : pinned, sizeof(ConfigValue{}.value_) - 1);
        pieces.emplace_back();                       // (an empty one: no more)
        for (size_t i = 0; i < pieces.size() && i < 20; ++i) {
            ConfigValue kv{};
            std::strncpy(kv.key_, setting(i).c_str(), sizeof(kv.key_) - 1);
            std::strncpy(kv.value_, pieces[i].c_str(), sizeof(kv.value_) - 1);
            g_shell_xbus->Call("com.freebsdx.Configuration", 0x02, {reinterpret_cast<const uint8_t*>(&kv), sizeof(kv)}, nullptr);
        }
    }
    bool isPinned(const std::string& id) const { return std::ranges::find(pinned, id) != pinned.end(); }
    void pin(const std::string& id, bool on) {
        std::erase(pinned, id);
        if (on) pinned.push_back(id);
        save();
        show();
    }
    void moveTo(const std::string& id, size_t to) {
        const auto it = std::ranges::find(pinned, id);
        if (it == pinned.end() || to >= pinned.size()) return;
        pinned.erase(it);
        pinned.insert(pinned.begin() + static_cast<ptrdiff_t>(to), id);
    }

    // ── Showing it ──────────────────────────────────────────────────────────
    void opened() {
        if (!loaded) load();
        all = false;
        held = kNo;
        dragging = false;
        input->setText("");
        leaving(nullptr, nullptr);
        show();
        // Whether Switch user is there, and whether others would lose their work.
        if (g_shell_xbus)
            g_shell_xbus->Call("com.freebsdx.Session", static_cast<uint32_t>(DesktopSessionOpcode::Info), {}, [this](const XBusMessage& m) {
                DesktopSessionInfo i{};
                std::memcpy(&i, m.payload_, sizeof(i));
                can_switch = i.can_switch_ != 0;
                others = i.others_;
                if (!asking) leaving(nullptr, nullptr);
            });
    }
    void close() { window->setVisibility(false); XApplication::requestFrame(); }
    void open(const std::string& exec) { close(); launchApp(exec); }

    std::shared_ptr<Widget> head(const std::string& what, const std::string& other = "", std::function<void()> go = nullptr) {
        auto t = std::make_shared<TextWidget>(what, textSize(TextRole::Body));
        t->setColor(kWhite);
        t->setFontWeight(600);
        auto r = std::make_shared<FlexRow>(Widgets{t, std::make_shared<Spacer>(1, 1, true)});
        r->setCrossAxisAlignment(CrossAxisAlignment::Center);
        if (go) {
            auto b = std::make_shared<ButtonWidget>(other, std::move(go));
            b->setFontSize(textSize(TextRole::Body));
            b->setPadding(7);
            b->setBorderRadius(radius::control);
            b->setBackgroundColor(kButton);
            b->setColor(kWhite);
            r->addChild(b);
        }
        r->setFixedSize(0, 32);
        return r;
    }
    std::shared_ptr<Widget> picture(const SearchApp& a, float size) const {
        auto p = std::make_shared<ImageWidget>(a.icon);
        p->setFixedSize(size, size);
        return p;
    }

    void show() {
        rows.clear();
        row = kNo;
        column = 0;
        body->clearChildren();
        if (all) showAll();
        else showHome();
        scroll->scrollToTop();
        XApplication::requestFrame();
    }
    void showHome() {
        body->addChild(head(fbx::xkit::tr("Pinned"), fbx::xkit::tr("All apps") + "  " ICON_CHEVRON_RIGHT, [this] { all = true; show(); }));
        fillGrid();
        body->addChild(around);
        std::vector<std::pair<std::string, std::string>> files;
        for (const auto& f : g_recent_files)
            if (files.size() < kRecent && fbx::xshell::sandbox::exists(f.second)) files.push_back(f);
        body->addChild(std::make_shared<Spacer>(1, 10));
        body->addChild(head(fbx::xkit::tr("Used lately")));
        if (files.empty()) {
            auto t = std::make_shared<TextWidget>(fbx::xkit::tr("Files you open come here."), textSize(TextRole::Body));
            t->setColor(kDim);
            t->setMargin(2, 0, 0, 4);
            body->addChild(t);
        }
        std::shared_ptr<FlexRow> line;
        for (size_t i = 0; i < files.size(); ++i) {
            if (i % 2 == 0) {
                line = std::make_shared<FlexRow>();
                line->setGap(8);
                body->addChild(line);
                rows.emplace_back();
            }
            auto sign = std::make_shared<TextWidget>(ICON_FILE, textSize(TextRole::Title));
            sign->setColor(kDim);
            auto what = std::make_shared<TextWidget>(cutTo(files[i].first, 30), textSize(TextRole::Body));
            what->setColor(kWhite);
            auto where = std::make_shared<TextWidget>(cutTo(folderOf(files[i].second), 34), 11.0f);
            where->setColor(kDim);
            auto names = std::make_shared<FlexColumn>(Widgets{what, where});
            auto in = std::make_shared<FlexRow>(Widgets{sign, names, std::make_shared<Spacer>(1, 1, true)});
            in->setGap(10);
            in->setCrossAxisAlignment(CrossAxisAlignment::Center);
            add(line, in, 294, 46, files[i].first, [this, path = files[i].second] { close(); rememberFile(path); openPath(path); });
        }
    }
    static std::string folderOf(const std::string& path) {
        const std::string in = path.substr(0, path.rfind('/'));
        const char* home = std::getenv("HOME");
        if (!home || !*home || !in.starts_with(home)) return in.empty() ? "/" : in;
        const std::string rest = in.substr(std::strlen(home));
        return rest.empty() ? fbx::xkit::tr("Home") : rest[0] == '/' ? rest.substr(1) : in;
    }
    std::shared_ptr<ButtonWidget> add(const std::shared_ptr<FlexRow>& line, const std::shared_ptr<Widget>& in, float w, float h,
                                      const std::string& says, std::function<void()> open) {
        auto b = std::make_shared<ButtonWidget>(in, open);
        b->setFixedSize(w, h);
        b->setPadding(6);
        b->setBorderRadius(radius::control);
        b->setBackgroundColor(kNone);
        b->setAccessibilityLabel(says);
        if (line) line->addChild(b);
        rows.back().push_back({b, says, std::move(open)});
        return b;
    }
    void fillGrid() {
        grid->clearChildren();
        std::vector<std::vector<Cell>> made;
        std::swap(made, rows);
        std::shared_ptr<FlexRow> line;
        for (size_t i = 0; i < pinned.size(); ++i) {
            const SearchApp& a = *appOf(pinned[i]);
            if (i % kAcross == 0) {
                line = std::make_shared<FlexRow>();
                line->setGap(kGap);
                grid->addChild(line);
                rows.emplace_back();
            }
                        auto label = std::make_shared<TextWidget>(fitTo(a.name, kWide - 8, 12.0f), textSize(TextRole::Body));
            label->setColor(kWhite);
            auto in = std::make_shared<FlexColumn>(Widgets{picture(a, 40), std::make_shared<Spacer>(1, 7), label});
            in->setCrossAxisAlignment(CrossAxisAlignment::Center);
            // (Pressed with the keyboard, it's clicked in its middle: the grid sees that.)
            auto b = add(line, in, kWide, kHigh, a.name, [this, exec = a.exec] { open(exec); });
            if (i == held) b->setBackgroundColor(kLit);
        }
        if (pinned.empty()) {
            auto t = std::make_shared<TextWidget>(loaded ? fbx::xkit::tr("Nothing is pinned. In All apps, press an app with the right button.") : std::string(), textSize(TextRole::Body));
            t->setColor(kDim);
            grid->addChild(t);
        }
    }
    void showAll() {
        body->addChild(head(fbx::xkit::tr("All apps"), ICON_CHEVRON_LEFT "  " + fbx::xkit::tr("Back"), [this] { all = false; show(); }));
        std::string letter;
        for (const SearchApp& a : apps) {
            size_t n = 1;
            while (n < a.name.size() && (static_cast<unsigned char>(a.name[n]) & 0xC0) == 0x80) ++n;
            std::string first = a.name.substr(0, n);
            if (first.size() == 1) first[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(first[0])));
            if (first != letter) {
                letter = first;
                auto t = std::make_shared<TextWidget>(letter, textSize(TextRole::Body));
                t->setColor(kDim);
                t->setFontWeight(600);
                t->setMargin(8, 0, 2, 8);
                body->addChild(t);
            }
            auto label = std::make_shared<TextWidget>(a.name, textSize(TextRole::Subtitle));
            label->setColor(kWhite);
            auto in = std::make_shared<FlexRow>(Widgets{picture(a, 28), label, std::make_shared<Spacer>(1, 1, true)});
            in->setGap(12);
            in->setCrossAxisAlignment(CrossAxisAlignment::Center);
            rows.emplace_back();
            auto line = std::make_shared<FlexRow>();
            add(line, in, 596, 42, a.name, [this, exec = a.exec] { open(exec); });
            body->addChild(std::make_shared<IconGridWidget>(line, GridHandler{[this, id = a.id](float x, float y, bool) { menu(id, x, y); }, nullptr, nullptr}));
        }
    }

    void menu(const std::string& id, float x, float y) {
        const SearchApp* a = appOf(id);
        if (!a) return;
        std::vector<MenuItem> items;
        items.push_back({.label = fbx::xkit::tr("Open"), .on_tap = [this, exec = a->exec] { open(exec); }});
        items.push_back(MenuItem::sep());
        const bool on = isPinned(id);
        if (on && !all && pinned.front() != id) items.push_back({.label = fbx::xkit::tr("Move to the Front"), .on_tap = [this, id] { moveTo(id, 0); save(); show(); }});
        items.push_back({.label = fbx::xkit::tr(on ? "Unpin from Start" : "Pin to Start"), .on_tap = [this, id, on] { pin(id, !on); }});
        items.push_back({.label = fbx::xkit::tr(bar.pinned(id) ? "Unpin from Taskbar" : "Pin to Taskbar"), .on_tap = [this, id] { bar.pin(id); }});
        if (a->mine) {                                // (the system's apps can't be)
            items.push_back(MenuItem::sep());
            items.push_back({.label = fbx::xkit::tr("Uninstall…"), .on_tap = [this, id, name = a->name] { uninstall(id, name); }});
        }
        Menu::showAt(x, y, std::move(items));
        XApplication::requestFrame();
    }

    // Asked first; its data kept, or not. Then it's gone from here, pinned or not.
    void uninstall(const std::string& id, const std::string& name) {
        close();
        const auto go = [this, id](bool data) {
            AppUninstallRequest r{};
            std::strncpy(r.identifier_, id.c_str(), sizeof(r.identifier_) - 1);
            r.delete_data_ = data ? 1 : 0;
            if (g_shell_xbus)
                g_shell_xbus->Call("com.freebsdx.AppManager", static_cast<uint32_t>(AppManagerOpcode::Uninstall),
                                   {reinterpret_cast<const uint8_t*>(&r), sizeof(r)}, nullptr);
            std::erase_if(apps, [&](const SearchApp& a) { return a.id == id; });
            if (isPinned(id)) pin(id, false);
            if (bar.pinned(id)) bar.pin(id);
        };
        Dialog::show(fbx::xkit::trf("Uninstall {0}?", {name}),
                     fbx::xkit::tr("If you keep its data, it's there again if you install it again."),
                     {{fbx::xkit::tr("Uninstall, delete its data"), [go] { go(true); }, true},
                      {fbx::xkit::tr("Uninstall, keep its data"), [go] { go(false); }},
                      {fbx::xkit::tr("Cancel"), nullptr}});
    }

    // ── The pointer on the pinned ones ──────────────────────────────────────
    size_t under(float x, float y) const {
        const auto node = around->node.lock();
        if (!node) return kNo;
        const float in_x = x - node->getAbsoluteOffset().x_, in_y = y - node->getAbsoluteOffset().y_;
        if (in_x < 0 || in_y < 0) return kNo;
        const auto c = static_cast<size_t>(in_x / (kWide + kGap)), r = static_cast<size_t>(in_y / (kHigh + kGap));
        const size_t i = r * kAcross + c;
        return c >= kAcross || i >= pinned.size() ? kNo : i;
    }
    void press(float x, float y, bool right) {
        const size_t i = under(x, y);
        if (i == kNo) return;
        if (right) { menu(pinned[i], x, y); return; }
        held = i;
        held_x = x;
        held_y = y;
        dragging = false;
        light(i);
    }
    void moved(float x, float y) {
        if (held == kNo) return;
        if (std::abs(x - held_x) > 10 || std::abs(y - held_y) > 10) dragging = true;
        const size_t i = under(x, y);
        if (!dragging || i == kNo || i == held) return;
        moveTo(std::string(pinned[held]), i);
        held = i;
        show();
    }
    void release(float x, float y) {
        const size_t i = std::exchange(held, kNo);
        if (std::exchange(dragging, false)) { save(); show(); }
        else if (i != kNo && i == under(x, y)) open(appOf(pinned[i])->exec);
        else light(kNo);
    }
    void light(size_t i) {
        for (size_t r = 0, n = 0; r < rows.size(); ++r)
            for (const Cell& c : rows[r]) if (n < pinned.size()) c.shown->setBackgroundColor(n++ == i ? kLit : kNone);
        XApplication::requestFrame();
    }

    // ── The keyboard ────────────────────────────────────────────────────────
    // One thing's lit, by the arrows or by Tab, and Enter is that one's: the arrows take the
    // keyboard back to the field, and Tab (below) takes their mark away.
    void move(int dx, int dy) {
        if (rows.empty()) return;
        if (const auto on = XApplication::getFocusedElement(); !on || on->sourceWidget() != input) (void)XApplication::focusWidget(input);
        else XApplication::requestFocus(on);         // (Tab goes on from there, not from what was clicked)
        if (row == kNo) row = column = 0;
        else {
            rows[row][column].shown->setBackgroundColor(kNone);
            if (dy > 0 && row + 1 < rows.size()) ++row;
            if (dy < 0 && row > 0) --row;
            if (dx > 0 && column + 1 < rows[row].size()) ++column;
            else if (dx > 0 && row + 1 < rows.size()) { ++row; column = 0; }
            if (dx < 0 && column > 0) --column;
            else if (dx < 0 && row > 0) { --row; column = rows[row].size() - 1; }
            column = std::min(column, rows[row].size() - 1);
        }
        const Cell& c = rows[row][column];
        c.shown->setBackgroundColor(kLit);
        (void)XApplication::reveal(c.shown);
        XApplication::announce(c.says);
        XApplication::requestFrame();
    }
    void tabbed() {
        if (row < rows.size() && column < rows[row].size()) rows[row][column].shown->setBackgroundColor(kNone);
        row = kNo;
        column = 0;
        XApplication::requestFrame();
    }
    void enter() {
        if (row >= rows.size() || column >= rows[row].size()) return;
        const auto go = rows[row][column].open;      // (it goes away with the window)
        go();
    }

    // ── Leaving ─────────────────────────────────────────────────────────────
    static void tell(const char* service, uint32_t op) { if (g_shell_xbus) g_shell_xbus->Call(service, op, {}, nullptr); }
    // The bottom: who it is, and below it the ways out, each with its name;
    // or one of them asked about.
    void leaving(const char* ask, std::function<void()> yes) {
        asking = ask != nullptr;
        foot->clearChildren();
        auto line = std::make_shared<FlexRow>();
        line->setGap(8);
        line->setCrossAxisAlignment(CrossAxisAlignment::Center);
        auto ways = std::make_shared<FlexRow>();
        ways->setGap(6);
        ways->setCrossAxisAlignment(CrossAxisAlignment::Center);
        const auto button = [&](const std::string& what, const std::string& says, Color c, std::function<void()> go) {
            auto b = std::make_shared<ButtonWidget>(what, std::move(go));
            b->setPadding(9);
            b->setBorderRadius(radius::control);
            b->setBackgroundColor(c);
            b->setColor(kWhite);
            b->setFontSize(textSize(TextRole::Body));
            b->setAccessibilityLabel(says);
            line->addChild(b);
        };
        // A way out: its sign and its name, so it says what it does.
        const auto way = [&](const char* sign, const std::string& says, std::function<void()> go) {
            auto icon = std::make_shared<TextWidget>(sign, textSize(TextRole::Subtitle));
            icon->setColor(kWhite);
            auto word = std::make_shared<TextWidget>(says, textSize(TextRole::Body));
            word->setColor(kWhite);
            auto row = std::make_shared<FlexRow>(Widgets{icon, word});
            row->setGap(6);
            row->setCrossAxisAlignment(CrossAxisAlignment::Center);
            auto b = std::make_shared<ButtonWidget>(row, std::move(go));
            b->setPadding(8);
            b->setBorderRadius(radius::control);
            b->setBackgroundColor(kButton);
            b->setAccessibilityLabel(says);
            ways->addChild(b);
        };
        auto who = std::make_shared<TextWidget>(ask ? std::string(ask) : name, textSize(TextRole::Body));
        who->setColor(kWhite);
        if (!ask) line->addChild(fbx::xkit::signin::face(login, name, 28));   // (the picture chosen in Settings > Accounts)
        line->addChild(who);
        line->addChild(std::make_shared<Spacer>(1, 1, true));
        if (ask) {
            button(yes_, yes_, kDanger, [this, yes = std::move(yes)] { close(); yes(); });
            button(fbx::xkit::tr("Cancel"), fbx::xkit::tr("Cancel"), kButton, [this] { leaving(nullptr, nullptr); });
        } else {
            way(ICON_LOCK, fbx::xkit::tr("Lock"), [this] { close(); tell("com.freebsdx.Lock", static_cast<uint32_t>(LockOpcode::Lock)); });
            if (can_switch)
                way(ICON_SWAP, fbx::xkit::tr("Switch user"), [this] {
                    close();
                    tell("com.freebsdx.Session", static_cast<uint32_t>(DesktopSessionOpcode::SwitchUser));
                });
            way(ICON_PERSON, fbx::xkit::tr("Sign Out"), [this] {
                yes_ = fbx::xkit::tr("Sign Out");
                leaving((fbx::xkit::tr("Sign out?") + " " + fbx::xkit::tr("Save your work first: apps that are open close.")).c_str(), [] { leaveDesktop("Sign Out Anyway", [] { tell("com.freebsdx.Session", static_cast<uint32_t>(DesktopSessionOpcode::SignOut)); }); });
            });
            way(ICON_MOON, fbx::xkit::tr("Sleep"), [this] { close(); tell("com.freebsdx.Power", static_cast<uint32_t>(PowerOpcode::Suspend)); });
            way(ICON_RESET, fbx::xkit::tr("Restart"), [this] {
                yes_ = fbx::xkit::tr("Restart");
                ask_ = othersSay("Restart");
                if (ask_.empty()) ask_ = fbx::xkit::tr("Restart the computer? Save your work first.");
                leaving(ask_.c_str(), [] { restartOrShutDown(false); });
            });
            way(ICON_POWER, fbx::xkit::tr("Shut Down"), [this] {
                yes_ = fbx::xkit::tr("Shut Down");
                ask_ = othersSay("Shut down");
                if (ask_.empty()) ask_ = fbx::xkit::tr("Shut the computer down? Save your work first.");
                leaving(ask_.c_str(), [] { restartOrShutDown(true); });
            });
        }
        foot->addChild(line);
        if (!ask) {
            foot->addChild(std::make_shared<Spacer>(0, 8));
            foot->addChild(ways);
        }
        XApplication::requestFrame();
    }
    // Someone else signed in (switching user) would lose what they haven't saved.
    std::string othersSay(const char* what) const {
        if (others == 0) return "";
        const std::string who = others == 1 ? fbx::xkit::tr("Someone else is signed in")
                                            : fbx::xkit::trf("{0} others are signed in", {std::to_string(others)});
        return fbx::xkit::trf("{0}: unsaved work is lost. {1} anyway?", {who, fbx::xkit::tr(what)});
    }
    std::string yes_, ask_;
    bool can_switch = false, asking = false;
    uint32_t others = 0;
};

}  // namespace

StartWidgets buildStart(std::vector<SearchApp> apps, TaskbarWidgets bar, std::function<void(const std::string&)> search) {
    auto* s = new Start;                             // (as long as the desktop runs)
    s->have(std::move(apps));
    s->bar = std::move(bar);
    s->search = std::move(search);
    if (const passwd* pw = ::getpwuid(::geteuid())) {
        const std::string full = pw->pw_gecos ? pw->pw_gecos : "";
        s->login = pw->pw_name;
        s->name = full.substr(0, full.find(','));
        if (s->name.empty() || s->name.find('&') != std::string::npos) s->name = pw->pw_name;
    }
    s->input->setPlaceholder(ICON_SEARCH "  " + fbx::xkit::tr("Search apps, files, notes, people, settings…"));
    s->input->setFixedSize(0, 40);
    s->input->setFontSize(textSize(TextRole::Subtitle));
    s->input->setOnChanged([s](const std::string& t) { if (!t.empty()) { s->close(); s->search(t); } });
    s->input->setOnSubmit([s](const std::string&) { s->enter(); });
    s->grid->setGap(kGap);
    s->around = std::make_shared<IconGridWidget>(s->grid, GridHandler{
        [s](float x, float y, bool right) { s->press(x, y, right); }, [s](float x, float y) { s->moved(x, y); }, [s](float x, float y) { s->release(x, y); }});
    s->body->setGap(2);
    s->body->setCrossAxisAlignment(CrossAxisAlignment::Stretch);
    s->foot->setCrossAxisAlignment(CrossAxisAlignment::Stretch);
    s->scroll = std::make_shared<ScrollViewWidget>(s->body);
    s->scroll->setFlexGrow(1.0f);
    for (const auto& w : Widgets{s->input, s->scroll, std::make_shared<DividerWidget>(0.4f), s->foot}) s->window->addChild(w);
    s->window->setGap(12);
    s->window->setCrossAxisAlignment(CrossAxisAlignment::Stretch);
    s->window->setBackgroundColor(kCard);
    s->window->setBorderRadius(radius::card);
    s->window->setPadding(20);
    s->window->setFixedSize(640, 680);
    s->window->setStackAnchor(StackAnchor::BottomLeft);
    s->window->setMargin(0, 0, 76, 14);              // over the taskbar
    s->window->setVisibility(false);
    return {s->window, s->input, [s] { s->opened(); }, [s](int dx, int dy) { s->move(dx, dy); }, [s] { s->tabbed(); },
            [s](std::vector<SearchApp> now) { s->have(std::move(now)); s->held = kNo; s->show(); }};
}
