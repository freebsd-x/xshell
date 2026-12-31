// Notifications: a card in the corner for a moment, and the list they stay in until they're
// cleared. The compositor keeps the list (com.freebsdx.Notification); this shows it.
#include "shared/aside.h"
#include "shell_panels.h"
#include "shared/personal_data.h"
#include "xshell/shell_sandbox.h"
#include "xkit/text_call.h"
#include "xkit/translator.h"
#include "xkit/local_time.h"
#include "xkit/text_edit.h"
#include "xrender/font_manager.h"
#include <cstring>
#include <ctime>
#include <thread>
#include "shared/icons.h"

namespace personal = fbx::shared::personal;

namespace {

constexpr const char* kService = "com.freebsdx.Notification";
const Color kWhite = shellTheme().text, kText = shellTheme().text, kDim = shellTheme().textSecondary,
            kButton = shellTheme().surfaceRaised, kNone = kTransparent;

using Widgets = std::vector<std::shared_ptr<Widget>>;

struct Item {
    uint32_t id = 0;
    std::time_t when = 0;
    std::string title, message, app, opens, what;
};

template <typename T>
void call(NotificationOpcode op, const T& payload) {
    if (g_shell_xbus) g_shell_xbus->Call(kService, static_cast<uint32_t>(op), {reinterpret_cast<const uint8_t*>(&payload), sizeof(payload)}, nullptr);
}

std::shared_ptr<TextWidget> label(const std::string& s, float size, const Color& c, uint32_t weight = 400) {
    auto t = std::make_shared<TextWidget>(s, size);
    t->setColor(c);
    t->setFontWeight(weight);
    return t;
}

// All of the text, on as many lines as it needs; past `most` of them, cut short.
void lines(const std::shared_ptr<FlexColumn>& into, const std::string& text, float size, const Color& c, float width, size_t most, uint32_t weight = 400) {
    const auto wide = [&](const std::string& s) {
        return fbx::xrender::FontManager::measureText(s, size * textScale(), "", weight >= 600 ? fbx::xrender::FontWeight::Bold : fbx::xrender::FontWeight::Regular,
                                                      fbx::xrender::FontStyle::Normal);
    };
    const auto parts = wrapText(text, width, wide);
    for (size_t i = 0; i < parts.size() && i < most; ++i) {
        std::string s = text.substr(parts[i].start, parts[i].end - parts[i].start);
        while (!s.empty() && s.back() == ' ') s.pop_back();
        if (i + 1 == most && parts.size() > most) s += "…";
        into->addChild(label(s, size, c, weight));
    }
}

std::string clock(std::time_t t) {
    const std::time_t now = std::time(nullptr);
    std::tm then{}, today{};
    ::localtime_r(&t, &then);
    ::localtime_r(&now, &today);
    const bool h12 = XApplication::hour12(), now_day = then.tm_year == today.tm_year && then.tm_yday == today.tm_yday;
    std::string at = fbx::xkit::localTime(then, now_day ? (h12 ? "%l:%M %p" : "%H:%M") : h12 ? "%e %b, %l:%M %p" : "%e %b, %H:%M",
                                          fbx::xkit::kClock | (now_day ? 0u : fbx::xkit::kMonthDay), h12);
    std::string one;                                          // (%l and %e put a blank before one digit)
    for (const char c : at) if (c != ' ' || (!one.empty() && one.back() != ' ')) one += c;
    return one;
}

struct Notices {
    std::vector<Item> all;
    std::set<std::string> muted;
    uint32_t unseen = 0;
    bool looking = false;                  // the list is on the screen
    std::shared_ptr<FlexColumn> list = std::make_shared<FlexColumn>(), cards = std::make_shared<FlexColumn>();
    std::shared_ptr<TextWidget> none;
    std::function<void(uint32_t unseen, const std::vector<std::string>& apps, const std::set<std::string>& muted)> told;

    struct Card { uint32_t id; uint64_t number; std::shared_ptr<Widget> shown; };
    std::vector<Card> up;
    uint64_t next = 0;

    void load() {
        callWithText<NotificationCount>(kService, NotificationOpcode::ListAll, 0u, "", [this](const NotificationCount& c, const std::string& text) {
            all.clear();
            muted.clear();
            for (const auto& f : personal::readRecords(text)) {
                Item n;
                for (const auto& [k, v] : f) {
                    if (k == "muted") muted.insert(v);
                    else if (k == "id") n.id = static_cast<uint32_t>(personal::intOr(v, 0, UINT32_MAX, 0));
                    else if (k == "when") n.when = personal::intOr(v, 0, INT64_MAX, 0);
                    else if (k == "title") n.title = v;
                    else if (k == "message") n.message = v;
                    else if (k == "app") n.app = v;
                    else if (k == "opens") n.opens = v;
                    else if (k == "what") n.what = v;
                }
                if (n.id) all.push_back(std::move(n));
            }
            unseen = c.unseen_;
            if (looking && unseen) { call(NotificationOpcode::Seen, 0u); unseen = 0; }
            show();
            std::vector<std::string> apps;
            for (const Item& n : all) if (!n.app.empty() && std::ranges::find(apps, n.app) == apps.end()) apps.push_back(n.app);
            for (const auto& m : muted) if (std::ranges::find(apps, m) == apps.end()) apps.push_back(m);
            if (told) told(unseen, apps, muted);
            XApplication::requestFrame();
        });
    }

    void clear(uint32_t id) {
        drop(id);
        call(NotificationOpcode::Dismiss, id);
    }
    // What it's about; it's been dealt with then.
    void open(const Item& n) {
        if (!n.opens.empty()) openIn(n.opens, n.what);
        if (g_close_notices) g_close_notices();
        clear(n.id);
    }
    void openById(uint32_t id) {
        for (const Item& n : all) if (n.id == id) { const Item copy = n; return open(copy); }
        clear(id);
    }

    static std::shared_ptr<ButtonWidget> small(const std::string& text, const std::string& says, std::function<void()> act) {
        auto b = std::make_shared<ButtonWidget>(text, std::move(act));
        b->setFontSize(textSize(TextRole::Caption));
        b->setPadding(5);
        b->setBorderRadius(radius::control);
        b->setBackgroundColor(kButton);
        b->setAccessibilityLabel(says);
        return b;
    }

    // The list: by app, the app heard from last at the top, and in it the newest first.
    void show() {
        list->clearChildren();
        list->setGap(8);
        list->setCrossAxisAlignment(CrossAxisAlignment::Stretch);
        none->setVisibility(all.empty());
        std::vector<std::string> apps;
        for (auto it = all.rbegin(); it != all.rend(); ++it) if (std::ranges::find(apps, it->app) == apps.end()) apps.push_back(it->app);
        for (const std::string& app : apps) {
            auto group = std::make_shared<FlexColumn>();
            group->setCrossAxisAlignment(CrossAxisAlignment::Stretch);
            group->setGap(6);
            auto head = std::make_shared<FlexRow>(Widgets{label(app.empty() ? tr("Other programs") : tr(app), textSize(TextRole::Body), kDim, 600), std::make_shared<Spacer>(1, 1, true)});
            head->setCrossAxisAlignment(CrossAxisAlignment::Center);
            head->setGap(6);
            if (!app.empty()) head->addChild(small(tr("Mute"), trf("Mute {0}", {tr(app)}), [app] {
                NotifAppMuteRequest r{};
                personal::put(r.app_name_, app);
                call(NotificationOpcode::MuteApp, r);
            }));
            head->addChild(small(tr("Clear"), trf("Clear those from {0}", {app.empty() ? tr("other programs") : tr(app)}), [this, app] { clearApp(app); }));
            group->addChild(head);
            for (auto it = all.rbegin(); it != all.rend(); ++it) if (it->app == app) group->addChild(entry(*it));
            list->addChild(group);
        }
    }
    void clearApp(const std::string& app) {
        // (Those of no app have no name to go by.)
        if (app.empty()) { for (const Item& n : std::vector<Item>(all)) if (n.app.empty()) clear(n.id); return; }
        NotificationClear c{};
        personal::put(c.app_, app);
        call(NotificationOpcode::Clear, c);
    }

    std::shared_ptr<Widget> entry(const Item& n) {
        auto text = std::make_shared<FlexColumn>();
        text->setGap(3);
        lines(text, n.title, 13.0f, kWhite, 218, 4, 600);
        if (!n.message.empty()) lines(text, n.message, 12.0f, kText, 218, 12);
        auto body = std::make_shared<ButtonWidget>(text, [this, id = n.id] { openById(id); });
        body->setBackgroundColor(kNone);
        body->setPadding(0);
        body->setFlexGrow(1.0f);
        body->setAccessibilityLabel(n.title + ". " + n.message);

        auto top = std::make_shared<FlexRow>(Widgets{body, small(ICON_CLOSE, trf("Clear: {0}", {n.title}), [this, id = n.id] { clear(id); })});
        top->setGap(6);
        // One choice per notice: clear it (or click it to open what it's about).
        auto card = std::make_shared<FlexColumn>(Widgets{top, label(clock(n.when), textSize(TextRole::Caption), kDim)});
        card->setCrossAxisAlignment(CrossAxisAlignment::Stretch);
        card->setGap(8);
        card->setPadding(10);
        card->setBorderRadius(radius::card);
        card->setBackgroundColor(ThemeRole::Surface, 0.97f);
        return card;
    }

    // ── In the corner ───────────────────────────────────────────────────────
    using Buttons = std::vector<std::pair<std::string, std::function<void()>>>;
    void card(uint32_t id, const std::string& app, const std::string& title, const std::string& message, uint32_t ms, Buttons buttons = {}) {
        if (id) drop(id);
        const uint64_t number = ++next;
        auto text = std::make_shared<FlexColumn>();
        text->setGap(3);
        if (!app.empty()) text->addChild(label(tr(app), textSize(TextRole::Caption), kDim));   // (kept by its English name, shown in the desktop's language)
        lines(text, title, 13.0f, kWhite, 284, 2, 600);
        if (!message.empty()) lines(text, message, 12.0f, kText, 284, 3);
        auto body = std::make_shared<ButtonWidget>(text, [this, id, number, first = buttons.empty() ? std::function<void()>{} : buttons.front().second] {
            const auto act = first;                  // (taking the card away may take this with it)
            const uint32_t which = id;
            Notices& here = *this;
            here.take(number);
            if (act) act();
            else if (which) here.openById(which);
        });
        body->setBackgroundColor(kNone);
        body->setPadding(0);
        body->setFlexGrow(1.0f);
        body->setAccessibilityLabel(title + ". " + message);
        // Away from the corner, not from the list.
        auto row = std::make_shared<FlexRow>(Widgets{body, small(ICON_CLOSE, tr("Hide"), [this, number] { take(number); })});
        row->setGap(8);
        auto all = std::make_shared<FlexColumn>(Widgets{row});
        all->setCrossAxisAlignment(CrossAxisAlignment::Stretch);
        all->setGap(10);
        if (!buttons.empty()) {
            auto under = std::make_shared<FlexRow>(Widgets{});
            under->setGap(8);
            for (size_t i = 0; i < buttons.size(); ++i) {
                auto b = std::make_shared<ButtonWidget>(buttons[i].first, [this, number, does = buttons[i].second] { const auto act = does; take(number); act(); });
                b->setFontSize(textSize(TextRole::Body));
                b->setPadding(8);
                b->setBorderRadius(radius::control);
                if (i == 0) b->setBackgroundColor(ThemeRole::AccentFill);   // (its label picks a readable colour)
                else        b->setBackgroundColor(kButton);
                b->setAccessibilityLabel(buttons[i].first + ": " + title);
                under->addChild(b);
            }
            all->addChild(under);
        }
        all->setPadding(14);
        all->setBorderRadius(radius::card);
        all->setBackgroundColor(ThemeRole::Background, 0.98f);
        all->setFixedSize(356, 0);
        up.push_back({id, number, all});
        if (up.size() > 3) up.erase(up.begin());
        arrange();
        XApplication::announce(title + ". " + message);
        fbx::aside([this, number, ms = std::clamp<uint32_t>(ms ? ms : 6000, 2000, 30000)] {
            std::this_thread::sleep_for(std::chrono::milliseconds(ms));
            XApplication::post([this, number] { take(number); });
        });
    }
    void take(uint64_t number) { if (std::erase_if(up, [number](const Card& c) { return c.number == number; })) arrange(); }
    void drop(uint32_t id) { if (std::erase_if(up, [id](const Card& c) { return c.id == id; })) arrange(); }
    void arrange() {
        cards->clearChildren();
        for (const Card& c : up) cards->addChild(c.shown);
        cards->setVisibility(!up.empty());
        XApplication::requestFrame();
    }
};

Notices& notices() { static auto* n = new Notices; return *n; }

}  // namespace

std::function<void()> g_close_notices;

void openPath(const std::string& path) {
    if (!g_shell_xbus || path.empty()) return;
    std::error_code ec;
    if (fbx::xshell::sandbox::isDir(path)) return openIn("com.freebsdx.files", path);
    MimeQueryRequest q{};
    if (path.size() >= sizeof(q.path_)) {                       // (only its kind matters here)
        const auto dot = path.rfind('.');
        personal::put(q.path_, dot == path.npos ? "/file" : "/file" + path.substr(dot));
    } else personal::put(q.path_, path);
    q.is_path_ = 1;
    g_shell_xbus->Call("com.freebsdx.MIME", static_cast<uint32_t>(MimeOpcode::QueryHandler), {reinterpret_cast<const uint8_t*>(&q), sizeof(q)},
                       [path](const XBusMessage& m) {
        MimeHandlerList found{};
        std::memcpy(&found, m.payload_, sizeof(found));
        MimeHandlerInfo& info = found.handler_;
        info.app_id_[sizeof(info.app_id_) - 1] = '\0';
        if (info.app_id_[0]) launchApp(info.app_id_, path);
        else noticeHere("Files", tr("Nothing here opens that"), path.substr(path.rfind('/') + 1));
    });
}

void openIn(const std::string& app, const std::string& what) {
    if (app == "file") return openPath(what);
    OpenHere o{};
    if (!g_shell_xbus || app.size() >= sizeof(o.app_) || what.size() >= sizeof(o.what_)) return launchApp(app, what);
    personal::put(o.app_, app);
    personal::put(o.what_, what);
    g_shell_xbus->Call("com.freebsdx.Shell", static_cast<uint32_t>(ShellOpcode::OpenHere), {reinterpret_cast<const uint8_t*>(&o), sizeof(o)},
                       [app, what](const XBusMessage& m) {
        uint32_t there = 0;
        std::memcpy(&there, m.payload_, sizeof(there));
        if (!there) launchApp(app, what);
    });
}

void noticeHere(const std::string& app, const std::string& title, const std::string& message) { notices().card(0, app, title, message, 0); }

void noticeAsks(const std::string& app, const std::string& title, const std::string& message, std::vector<std::pair<std::string, std::function<void()>>> buttons) {
    for (auto& b : buttons) b.first = tr(b.first);   // (the buttons' words in the desktop's language)
    notices().card(0, app, title, message, 15000, std::move(buttons));
}

// The buttons of those the shell posts itself, till their cards come (they come by way of the
// desktop, which numbers them): by what they say.
static std::map<std::string, std::vector<std::pair<std::string, std::function<void()>>>> g_buttons;
static std::string saysOf(const NotificationPayload& p) {
    const auto s = [](const auto& field) { return std::string(field, ::strnlen(field, sizeof(field))); };
    return s(p.app_name_) + "\n" + s(p.title_) + "\n" + s(p.message_);
}

void noticeCame(const NotificationPayload& p) {
    const auto s = [](const auto& field) { return std::string(field, ::strnlen(field, sizeof(field))); };
    auto own = g_buttons.extract(saysOf(p));
    if (p.timeout_ms_ == kNotificationNoCard || notices().looking) return;       // (it's in the list)
    std::vector<std::pair<std::string, std::function<void()>>> buttons;
    if (own) for (auto& [text, does] : own.mapped()) buttons.emplace_back(tr(text), [id = p.id_, does = std::move(does)] { does(); notices().clear(id); });
    notices().card(p.id_, s(p.app_name_), s(p.title_), s(p.message_), p.timeout_ms_, std::move(buttons));
}

void postNotice(const std::string& app, const std::string& title, const std::string& message, const std::string& opens, const std::string& what,
                std::vector<std::pair<std::string, std::function<void()>>> buttons) {
    if (!g_shell_xbus) return;
    NotificationPayload p{};
    if (!buttons.empty()) p.timeout_ms_ = 15000;             // (time to press one)
    personal::put(p.app_name_, app);
    personal::put(p.title_, title);
    personal::put(p.message_, message);
    if (!buttons.empty()) g_buttons[saysOf(p)] = std::move(buttons);
    g_shell_xbus->Call(kService, static_cast<uint32_t>(NotificationOpcode::Post), {reinterpret_cast<const uint8_t*>(&p), sizeof(p)}, [opens, what](const XBusMessage& m) {
        NotificationOpens o{};
        std::memcpy(&o.id_, m.payload_, sizeof(o.id_));
        if (!o.id_ || opens.empty() || opens.size() >= sizeof(o.app_) || what.size() >= sizeof(o.what_)) return;
        personal::put(o.app_, opens);
        personal::put(o.what_, what);
        call(NotificationOpcode::SetOpens, o);
    });
}

void clearNoticesOf(const std::string& app) {
    if (!g_shell_xbus) return;
    NotificationClear c{};
    personal::put(c.app_, app);
    call(NotificationOpcode::Clear, c);
}

void noticeGone(uint32_t id) { notices().drop(id); }
void loadNotices() { notices().load(); }

void noticesLookedAt(bool open) {
    Notices& n = notices();
    if (n.looking == open) return;
    n.looking = open;
    if (!open) return;
    n.up.clear();
    n.arrange();
    n.load();
}

void onNotices(std::function<void(uint32_t, const std::vector<std::string>&, const std::set<std::string>&)> told) { notices().told = std::move(told); }

NoticeWidgets buildNotices() {
    Notices& n = notices();
    n.none = label(tr("No notifications"), textSize(TextRole::Subtitle), kDim);
    n.cards->setGap(10);
    n.cards->setStackAnchor(StackAnchor::BottomRight);
    n.cards->setMargin(0, 14, 76, 0);                  // (over the taskbar)
    n.cards->setVisibility(false);
    auto clear = std::make_shared<ButtonWidget>(tr("Clear All"), [] { call(NotificationOpcode::Clear, NotificationClear{}); });
    auto header = std::make_shared<FlexRow>(Widgets{label(tr("Notifications"), textSize(TextRole::Title), kWhite), std::make_shared<Spacer>(1, 1, true), clear});
    return {header, n.none, n.list, n.cards};          // (the panel they're in scrolls)
}
