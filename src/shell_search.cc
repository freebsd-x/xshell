// The search window (Super+Space): apps, settings, sums, notes, people, events and files,
// the likeliest at the top, where Enter opens it. What's read for it stays in memory.
#include "shared/aside.h"
#include "shell_panels.h"
#include "shared/personal_data.h"
#include "shell_sum.h"
#include "xkit/text_call.h"
#include "xkit/clock_text.h"
#include <condition_variable>
#include <cstring>
#include <ctime>
#include <format>
#include <mutex>
#include <thread>
#include "shared/icons.h"

namespace personal = fbx::shared::personal;

namespace {

const Color kWhite = shellTheme().text, kDim = shellTheme().textSecondary, kNone = kTransparent;
using Widgets = std::vector<std::shared_ptr<Widget>>;

// One of what was found.
struct Hit {
    int score = 0;
    std::string icon, name, more;       // icon: a sign, or a picture's path
    std::function<void()> open;
    std::string pin;                    // an app's identifier
};

std::string cutTo(std::string s, size_t most) {
    for (char& c : s) if (c == '\n' || c == '\r' || c == '\t') c = ' ';
    return s.size() <= most ? s : personal::cut(s, most) + "…";
}

// The home folder's files, looked through on a thread of their own.
class Files {
public:
    using Found = std::vector<find::FileIndex::Found>;
    explicit Files(std::function<void(uint64_t, Found)> then) : then_(std::move(then)) {}

    // The search was opened: what's near the top of the home is read again, and all of it
    // if that was a while ago.
    void freshen() { ask([this] { freshen_ = true; }); }
    void find(std::string typed, uint64_t number) {
        ask([&] { typed_ = std::move(typed); number_ = number; find_ = true; });
    }

private:
    void ask(const std::function<void()>& what) {
        {
            std::lock_guard lk(m_);
            what();
            if (!started_) { started_ = true; fbx::aside([this] { run(); }); }
        }
        cv_.notify_one();
    }
    void run() {
        const char* home = std::getenv("HOME");
        if (!home) return;
        find::FileIndex near, all;
        auto read_at = std::chrono::steady_clock::time_point{};
        for (;;) {
            std::unique_lock lk(m_);
            cv_.wait(lk, [this] { return freshen_ || find_; });
            const bool fresh = std::exchange(freshen_, false);
            const bool looking = std::exchange(find_, false);
            const std::string typed = typed_;
            const uint64_t number = number_;
            lk.unlock();
            if (fresh) near.read(home, 2, 20000);
            if (looking) answer(near, all, typed, number);
            if (fresh && (!all.size() || std::chrono::steady_clock::now() - read_at > std::chrono::minutes(5))) {
                all.read(home, 40, 300000);
                read_at = std::chrono::steady_clock::now();
                if (looking) answer(near, all, typed, number);
                else again();
            }
        }
    }
    // What was typed while everything was being read is looked for in it.
    void again() { std::lock_guard lk(m_); if (number_) find_ = true; }
    void answer(const find::FileIndex& near, const find::FileIndex& all, const std::string& typed, uint64_t number) {
        Found f = near.find(typed, 8);
        for (auto& more : all.find(typed, 8))
            if (std::ranges::none_of(f, [&](const auto& x) { return x.path == more.path; })) f.push_back(std::move(more));
        // (The whole home may have been read a while ago.)
        std::erase_if(f, [](const auto& x) { return !fbx::xshell::sandbox::exists(x.path); });
        std::ranges::stable_sort(f, [](const auto& a, const auto& b) { return a.score > b.score; });
        if (f.size() > 8) f.resize(8);
        XApplication::post([this, f = std::move(f), number] { then_(number, f); });
    }

    std::function<void(uint64_t, Found)> then_;
    std::mutex m_;
    std::condition_variable cv_;
    bool started_ = false, freshen_ = false, find_ = false;
    std::string typed_;
    uint64_t number_ = 0;
};

struct Search {
    std::vector<SearchApp> apps;
    std::function<bool(const std::string&)> pinned;
    std::function<void(const SearchApp&)> pin;

    std::shared_ptr<TextInputWidget> input = std::make_shared<TextInputWidget>("");
    std::shared_ptr<FlexColumn> results = std::make_shared<FlexColumn>(), window;

    std::vector<personal::Note> notes;
    std::vector<personal::Contact> people;
    std::vector<std::pair<int, personal::Event>> events;      // the day, and what

    std::string typed;
    uint64_t number = 0;                                      // of what was typed: an answer for something older isn't shown
    Files::Found files;
    Files reader{[this](uint64_t n, Files::Found f) {
        if (n != number || !window->isVisible()) return;
        files = std::move(f);
        show();
    }};

    struct Row { std::shared_ptr<ButtonWidget> shown; std::function<void()> open; std::string says; };
    std::vector<Row> rows;
    size_t chosen = 0;
    bool moved = false;                                       // the user chose: what comes in later doesn't change it

    // ── Opening ─────────────────────────────────────────────────────────────
    void opened() {
        input->setText("");
        typed.clear();
        files.clear();
        reader.freshen();
        fbx::shared::NotesSearchRequest q{};
        callWithText<NotesStatusResponse>("com.freebsdx.Notes", NotesOpcode::ListAll, q, "", [this](const NotesStatusResponse& r, const std::string& text) {
            if (!r.success_) return;
            notes.clear();
            for (const auto& f : personal::readRecords(text)) notes.push_back(personal::noteFrom(f));
            if (window->isVisible()) show();
        });
        callWithText<ContactsStatusResponse>("com.freebsdx.Contacts", ContactsOpcode::ListAll, 0u, "", [this](const ContactsStatusResponse&, const std::string& text) {
            people.clear();
            for (const auto& f : personal::readRecords(text)) people.push_back(personal::contactFrom(f));
            if (window->isVisible()) show();
        });
        const int now = today();
        callWithText<CalendarSaved>("com.freebsdx.Calendar", CalendarOpcode::EventsIn, CalendarDays{now - 30, now + 365, {}}, "", [this](const CalendarSaved&, const std::string& text) {
            events.clear();
            for (const auto& f : personal::readRecords(text)) {
                int day = personal::kNoDay;
                for (const auto& [k, v] : f) if (k == "on") day = personal::dayFrom(v);
                if (day != personal::kNoDay) events.emplace_back(day, personal::eventFrom(f));
            }
            if (window->isVisible()) show();
        });
        chosen = 0;
        moved = false;
        show();
    }
    static int today() {
        const std::time_t t = std::time(nullptr);
        std::tm tm{};
        ::localtime_r(&t, &tm);
        return personal::dayOf(tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday);
    }

    void changed(const std::string& now) {
        typed = now;
        ++number;
        chosen = 0;
        moved = false;
        files.clear();
        if (find::folded(sum::trimmed(typed)).size() >= 2) reader.find(typed, number);
        show();
    }

    void choose(size_t i) {
        if (i >= rows.size()) return;
        // (It's kept: those found open something, and that's what was looked for.)
        if (!typed.empty()) pushRecentQuery(typed);
        const auto open = rows[i].open;
        if (open) open();
    }
    void close() {
        window->setVisibility(false);
        // Nobody's notes lie about in the desktop's memory once they aren't looked through.
        notes.clear();
        people.clear();
        events.clear();
        rows.clear();
        results->clearChildren();
        XApplication::requestFrame();
    }
    void move(bool down) {
        if (rows.empty()) return;
        moved = true;
        rows[chosen].shown->setBackgroundColor(kNone);
        chosen = down ? (chosen + 1) % rows.size() : (chosen + rows.size() - 1) % rows.size();
        rows[chosen].shown->setBackgroundColor(ThemeRole::AccentSubtle);
        (void)XApplication::reveal(rows[chosen].shown);
        XApplication::announce(rows[chosen].says);
        XApplication::requestFrame();
    }

    // ── What's found ────────────────────────────────────────────────────────
    template <typename T, typename F>
    static void best(std::vector<Hit>& hits, size_t most, const T& from, F&& hit) {
        for (const auto& x : from) if (Hit h = hit(x); h.score > 0) hits.push_back(std::move(h));
        std::ranges::stable_sort(hits, [](const Hit& a, const Hit& b) { return a.score > b.score; });
        if (hits.size() > most) hits.resize(most);
    }

    void show() {
        const size_t was = chosen;
        rows.clear();
        results->clearChildren();
        const std::string want = find::folded(sum::trimmed(typed));
        if (want.empty()) showRecent();
        else showFound(want);
        chosen = moved && was < rows.size() ? was : 0;
        if (!rows.empty()) rows[chosen].shown->setBackgroundColor(ThemeRole::AccentSubtle);
        XApplication::requestFrame();
    }

    void showRecent() {
        if (!g_recent_files.empty()) head("RECENT FILES");
        for (const auto& [name, path] : g_recent_files) add({1, ICON_FILE, cutTo(name, 60), "", [path] { openPath(path); }, {}});
        if (g_recent_queries.empty()) return;
        head("RECENT SEARCHES");
        for (const std::string& q : g_recent_queries)
            add({1, ICON_SEARCH, cutTo(q, 60), "", [this, q] { input->setText(q); changed(q); XApplication::focusWidget(input); }, {}}, false);
    }

    void showFound(const std::string& want) {
        std::vector<Hit> app, setting, note, person, event, file;
        best(app, 5, apps, [&](const SearchApp& a) {
            const int m = std::max(find::match(want, find::folded(a.name)), a.english.empty() || a.english == a.name ? 0 : find::match(want, find::folded(a.english)));
            return Hit{m ? m + find::oftenOpened(timesOpened(a.exec)) : 0, a.icon, a.name, "", [exec = a.exec] { launchApp(exec); }, a.id};
        });
        best(setting, 4, find::kSettings, [&](const find::Setting& s) {
            // (An app and a setting alike: the app.)
            // (By its name in the desktop's language too: 소리 finds Sound.)
            const std::string shown = fbx::xkit::tr(s.label);
            const int m = std::max(find::match(want, s), shown != s.label ? find::match(want, find::folded(shown)) : 0);
            return Hit{m - 3, ICON_SETTINGS, shown, fbx::xkit::tr("Settings"), [&s] { openIn(s.app, s.section); }, {}};
        });
        best(note, 4, notes, [&](const personal::Note& n) {
            const int in_title = find::match(want, find::folded(n.title)), in_body = in_title ? 0 : find::match(want, find::folded(n.body));
            return Hit{in_title ? in_title - 5 : in_body ? 35 : 0, ICON_NOTE, cutTo(n.title.empty() ? n.body : n.title, 50), n.title.empty() ? fbx::xkit::tr("Note") : cutTo(n.body, 40),
                       [id = n.id] { openIn("com.freebsdx.notes", "note:" + std::to_string(id)); }, {}};
        });
        best(person, 4, people, [&](const personal::Contact& c) {
            int m = find::match(want, find::folded(c.name()));
            if (!m && find::match(want, find::folded(c.organization)) >= 75) m = 45;
            std::string digits;
            for (const char ch : want) if (ch >= '0' && ch <= '9') digits += ch;
            for (const auto& [_, e] : c.emails) if (!m && want.size() > 2 && find::folded(e).find(want) != std::string::npos) m = 45;
            for (const auto& [_, p] : c.phones) {
                std::string only;
                for (const char ch : p) if (ch >= '0' && ch <= '9') only += ch;
                if (!m && digits.size() > 2 && only.find(digits) != std::string::npos) m = 45;
            }
            return Hit{m ? m - 2 : 0, ICON_PERSON, cutTo(c.name(), 50), cutTo(!c.phones.empty() ? c.phones[0].second : !c.emails.empty() ? c.emails[0].second : "", 40),
                       [id = c.id] { openIn("com.freebsdx.contacts", "contact:" + std::to_string(id)); }, {}};
        });
        // One that repeats: the next time, or else the last.
        std::vector<std::pair<int, const personal::Event*>> days;
        const int now = today();
        for (const auto& [day, e] : events) {
            const auto same = std::ranges::find_if(days, [&](const auto& d) { return d.second->id == e.id; });
            if (same == days.end()) days.emplace_back(day, &e);
            else if (same->first < now && day > same->first) *same = {day, &e};
        }
        best(event, 4, days, [&](const auto& d) {
            const personal::Event& e = *d.second;
            const int m = std::max(find::match(want, find::folded(e.title)), find::match(want, find::folded(e.place)) ? 40 : 0);
            return Hit{m ? m - 5 - (d.first < now ? 10 : 0) : 0, ICON_CALENDAR, cutTo(e.title.empty() ? fbx::xkit::tr("Event") : e.title, 50), dayName(d.first, now) + (e.all_day ? "" : " " + fbx::xkit::clockText(e.start, XApplication::hour12())),
                       [id = e.id, day = d.first] { openIn("com.freebsdx.calendar", "event:" + std::to_string(id) + "@" + personal::dayText(day)); }, {}};
        });
        const char* home = std::getenv("HOME");
        const std::string root = home ? home : "";
        for (const auto& f : files) {
            const size_t slash = f.path.rfind('/');
            std::string in = f.path.substr(0, slash);
            if (!root.empty() && in.starts_with(root)) in = in.size() == root.size() ? fbx::xkit::tr("Home") : in.substr(root.size() + 1);
            file.push_back({1, f.folder ? ICON_FOLDER : ICON_FILE, cutTo(f.path.substr(slash + 1), 50), cutTo(in, 40), [path = f.path, folder = f.folder] { if (!folder) rememberFile(path); openPath(path); }, {}});
        }

        if (const auto s = sum::of(typed)) {
            head("CALCULATOR");
            add({100, ICON_CALCULATOR, cutTo(s->shown, 70), fbx::xkit::tr("Enter copies it"), [v = s->value] {
                struct { char text[252]; uint8_t pad[4]; } r{};
                personal::put(r.text, v);
                if (g_shell_xbus) g_shell_xbus->Call("com.freebsdx.Clipboard", 0x01, {reinterpret_cast<const uint8_t*>(&r), sizeof(r)}, nullptr);
            }, {}});
        }
        // The likeliest of all by itself. (Files come in later: one isn't put over what's
        // there already, or Enter would open something else than what was just read.)
        std::vector<Hit>* from = nullptr;
        for (auto* v : {&app, &setting, &person, &note, &event}) if (!v->empty() && (!from || v->front().score > from->front().score)) from = v;
        if (from) {
            head("BEST MATCH");
            add(from->front());
            from->erase(from->begin());
        }
        const auto section = [this](const char* name, const std::vector<Hit>& hits) {
            if (!hits.empty()) head(name);
            for (const Hit& h : hits) add(h);
        };
        section("APPS", app);
        section("SETTINGS", setting);
        section("CONTACTS", person);
        section("NOTES", note);
        section("EVENTS", event);
        section("FILES", file);
        head("WEB");
        add({1, ICON_GLOBE, fbx::xkit::trf("Search DuckDuckGo for “{0}”", {cutTo(std::string(sum::trimmed(typed)), 40)}), "", [q = typed] {
            std::string url = "https://duckduckgo.com/?q=";
            for (const char c : q) {
                if (std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' || c == '.' || c == '~') url += c;
                else url += std::format("%{:02X}", static_cast<unsigned char>(c));
            }
            launchApp("com.freebsdx.browser", url);
        }, {}});
    }
    static std::string dayName(int day, int now) {
        static constexpr const char* kMonths[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
        if (day == now) return fbx::xkit::tr("Today");
        if (day == now + 1) return fbx::xkit::tr("Tomorrow");
        const auto d = personal::dateOf(day);
        if (fbx::xkit::korean()) return std::format("{}월 {}일", d.month, d.day);
        return std::format("{} {}", d.day, kMonths[d.month - 1]);
    }

    // ── The rows ────────────────────────────────────────────────────────────
    void head(const std::string& name) {
        auto t = std::make_shared<TextWidget>(fbx::xkit::tr(name), textSize(TextRole::Caption));
        t->setColor(ThemeRole::AccentText);
        t->setFontWeight(600);
        t->setMargin(results->children().empty() ? 0.0f : 10.0f, 0, 2, 8);
        results->addChild(t);
    }
    void add(const Hit& h, bool closes = true) {
        std::shared_ptr<Widget> icon;
        if (h.icon.find('/') != std::string::npos) {   // (a picture: installed, /…; from a build folder, ./apps/…)
            auto picture = std::make_shared<ImageWidget>(h.icon);
            picture->setFixedSize(22, 22);
            icon = picture;
        } else {
            auto sign = std::make_shared<TextWidget>(h.icon, textSize(TextRole::Subtitle));
            sign->setFixedSize(22, 0);
            icon = sign;
        }
        auto name = std::make_shared<TextWidget>(h.name, textSize(TextRole::Subtitle));
        name->setColor(kWhite);
        auto inside = std::make_shared<FlexRow>(Widgets{icon, name, std::make_shared<Spacer>(1, 1, true)});
        inside->setGap(10);
        inside->setCrossAxisAlignment(CrossAxisAlignment::Center);
        if (!h.more.empty()) {
            auto more = std::make_shared<TextWidget>(h.more, textSize(TextRole::Caption));
            more->setColor(kDim);
            inside->addChild(more);
        }
        const size_t at = rows.size();
        const auto open = [this, open = h.open, closes] { if (closes) close(); open(); };
        auto b = std::make_shared<ButtonWidget>(inside, [this, at] { choose(at); });
        b->setBackgroundColor(kNone);
        b->setPadding(7);
        b->setBorderRadius(radius::control);
        b->setAccessibilityLabel(h.more.empty() ? h.name : h.name + ", " + h.more);
        rows.push_back({b, open, h.more.empty() ? h.name : h.name + ", " + h.more});
        if (h.pin.empty()) { results->addChild(b); return; }
        b->setFlexGrow(1.0f);
        const bool on = pinned(h.pin);
        auto p = std::make_shared<ButtonWidget>(on ? ICON_PIN : ICON_RING, [this, id = h.pin] {
            for (const SearchApp& a : apps) if (a.id == id) pin(a);
            show();
        });
        p->setBackgroundColor(kNone);
        p->setPadding(7);
        p->setAccessibilityLabel(fbx::xkit::trf(on ? "Take off the taskbar: {0}" : "Keep on the taskbar: {0}", {h.name}));
        auto row = std::make_shared<FlexRow>(Widgets{b, p});
        row->setCrossAxisAlignment(CrossAxisAlignment::Center);
        results->addChild(row);
    }
};

}  // namespace

SearchWidgets buildSearch(std::vector<SearchApp> apps, std::function<bool(const std::string&)> pinned, std::function<void(const SearchApp&)> pin) {
    auto* s = new Search;                       // (as long as the desktop runs)
    s->apps = std::move(apps);
    s->pinned = std::move(pinned);
    s->pin = std::move(pin);
    s->input->setPlaceholder(ICON_SEARCH "  " + fbx::xkit::tr("Search apps, files, notes, people, settings…"));
    s->input->setFixedSize(0, 40);
    s->input->setFontSize(textSize(TextRole::Subtitle));
    s->input->setOnChanged([s](const std::string& t) { s->changed(t); });
    s->input->setOnSubmit([s](const std::string&) { s->choose(s->chosen); });
    s->results->setCrossAxisAlignment(CrossAxisAlignment::Stretch);
    s->results->setGap(1);
    auto scroll = std::make_shared<ScrollViewWidget>(s->results);
    scroll->setFlexGrow(1.0f);
    s->window = std::make_shared<FlexColumn>(Widgets{s->input, std::make_shared<Spacer>(1, 12), scroll});
    s->window->setCrossAxisAlignment(CrossAxisAlignment::Stretch);
    s->window->setBackgroundColor(ThemeRole::Background, 0.96f);
    s->window->setBorderRadius(radius::card);
    s->window->setPadding(20);
    s->window->setFixedSize(660, 560);
    s->window->setVisibility(false);
    return {s->window, s->input, [s] { s->opened(); }, [s] { s->close(); }, [s](bool down) { s->move(down); }, [s](std::vector<SearchApp> now) { s->apps = std::move(now); }};
}
