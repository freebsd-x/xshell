// The month under the notifications, and what's on the day chosen in it.
#include "shared/icons.h"
#include "shared/personal_data.h"
#include "shell_panels.h"
#include "shell_windows.h"
#include "xkit/application.h"
#include "xkit/clock_text.h"
#include "xkit/translator.h"
#include "xkit/text_call.h"

#include <ctime>
#include <format>
#include <set>

using personal::dateOf;
using personal::dayOf;

namespace {

using Widgets = std::vector<std::shared_ptr<Widget>>;
const Color kNone = kTransparent, kWhite = shellTheme().text, kDim = shellTheme().textSecondary,
            kFar = withAlpha(shellTheme().textSecondary, 0.65f), kChosen = shellTheme().pressed;
constexpr const char* kMonths[] = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};
constexpr const char* kDays[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
constexpr const char* kKoDays[] = {"일", "월", "화", "수", "목", "금", "토"};
// "Tuesday, December 22", or "12월 22일 화요일".
std::string dayName(int weekday, int month, int day) {
    return korean() ? std::format("{}월 {}일 {}요일", month, day, kKoDays[weekday])
                    : std::format("{}, {} {}", kDays[weekday], kMonths[month - 1], day);
}
constexpr float kCell = 45;
constexpr size_t kMost = 8;                          // events shown of a day

int today() {
    const std::time_t now = std::time(nullptr);
    std::tm t{};
    ::localtime_r(&now, &t);
    return dayOf(t.tm_year + 1900, t.tm_mon + 1, t.tm_mday);
}

struct Month {
    struct OnDay { int day; personal::Event event; };
    int day = today();                               // the one chosen, in the month shown
    std::vector<OnDay> events;
    std::shared_ptr<FlexColumn> all = std::make_shared<FlexColumn>(), grid = std::make_shared<FlexColumn>(), list = std::make_shared<FlexColumn>();
    std::shared_ptr<TextWidget> title = text("", textSize(TextRole::Subtitle), kWhite), which = text("", textSize(TextRole::Body), kWhite);

    static std::shared_ptr<TextWidget> text(const std::string& s, float size, Color c) {
        auto t = std::make_shared<TextWidget>(s, size);
        t->setColor(c);
        return t;
    }

    void opened() { go(today()); }
    void go(int to) {
        const auto was = dateOf(day), now = dateOf(to);
        day = to;
        if (was.month != now.month || was.year != now.year) events.clear();
        show();
        ask();
    }
    void turn(int by) {
        const auto d = dateOf(day);
        const int m = d.year * 12 + d.month - 1 + by, year = m / 12, month = m % 12 + 1;
        go(dayOf(year, month, std::min(d.day, personal::daysIn(year, month))));
    }
    void ask() {
        const auto d = dateOf(day);
        const int first = dayOf(d.year, d.month, 1), last = first + personal::daysIn(d.year, d.month) - 1;
        callWithText<CalendarSaved>("com.freebsdx.Calendar", CalendarOpcode::EventsIn, CalendarDays{first, last, {}}, "", [this, first](const CalendarSaved&, const std::string& said) {
            const auto now = dateOf(day);
            if (dayOf(now.year, now.month, 1) != first) return;                      // (another month by now)
            events.clear();
            for (const auto& f : personal::readRecords(said)) {
                OnDay o{personal::kNoDay, personal::eventFrom(f)};
                for (const auto& [k, v] : f) if (k == "on") o.day = personal::dayFrom(v);
                if (o.day != personal::kNoDay) events.push_back(std::move(o));
            }
            show();
        });
    }

    void show() {
        const auto d = dateOf(day);
        const int first = dayOf(d.year, d.month, 1), count = personal::daysIn(d.year, d.month), before = personal::weekdayOf(first), now = today();
        std::set<int> busy;
        for (const auto& e : events) busy.insert(e.day);
                title->setText(korean() ? std::format("{}년 {}월", d.year, d.month) : std::format("{} {}", kMonths[d.month - 1], d.year));
        grid->clearChildren();
        auto row = std::make_shared<FlexRow>();
                for (int w = 0; w < 7; ++w) {
            auto t = text(korean() ? std::string(kKoDays[w]) : std::string(kDays[w], 2), textSize(TextRole::Caption), kDim);
            t->setAlignment(Alignment::Center);
            t->setFixedSize(kCell, 20);
            row->addChild(t);
        }
        grid->addChild(row);
        row = std::make_shared<FlexRow>();
        for (int i = 0; i < before; ++i) row->addChild(std::make_shared<ContainerWidget>(kCell, 34.0f));
        for (int i = 0; i < count; ++i) {
            const int one = first + i;
            auto number = text(std::to_string(i + 1), textSize(TextRole::Body), kWhite);
            if (one == now) number->setColor(ThemeRole::OnAccent);   // on the accent's fill
            number->setAlignment(Alignment::Center);
            auto mark = std::make_shared<ContainerWidget>(4.0f, 4.0f);       // something's on
            mark->setBorderRadius(radius::pill(4.0f));
            if (!busy.contains(one)) mark->setBackgroundColor(kNone);
            else if (one == now)     mark->setBackgroundColor(ThemeRole::OnAccent);
            else                     mark->setBackgroundColor(ThemeRole::Accent);
            auto c = std::make_shared<FlexColumn>(Widgets{number, mark});
            c->setGap(2);
            c->setCrossAxisAlignment(CrossAxisAlignment::Center);
            auto b = std::make_shared<ButtonWidget>(c, [this, one] { day = one; show(); });
            b->setFixedSize(kCell, 34);
            b->setPadding(3);
            b->setBorderRadius(radius::control);
            if (one == now)      b->setBackgroundColor(ThemeRole::AccentFill);
            else if (one == day) b->setBackgroundColor(kChosen);
            else                 b->setBackgroundColor(kNone);
                        b->setAccessibilityLabel(dayName(personal::weekdayOf(one), d.month, i + 1) + (busy.contains(one) ? tr(", something's on") : std::string()));
            row->addChild(b);
            if ((before + i) % 7 == 6) { grid->addChild(row); row = std::make_shared<FlexRow>(); }
        }
        if (!row->children().empty()) grid->addChild(row);

                which->setText(day == now ? tr("Today") : dayName(personal::weekdayOf(day), d.month, d.day));
        list->clearChildren();
        std::vector<const personal::Event*> on;
        for (const auto& e : events) if (e.day == day) on.push_back(&e.event);
        std::ranges::stable_sort(on, {}, [](const personal::Event* e) { return e->all_day ? -1 : e->start; });
        for (size_t i = 0; i < std::min(on.size(), kMost); ++i) {
            const auto& e = *on[i];
            auto when = text(e.all_day ? tr("All day") : fbx::xkit::clockText(e.start, XApplication::hour12()), textSize(TextRole::Body), kWhite);
            when->setColor(ThemeRole::AccentText);
            when->setFixedSize(XApplication::hour12() ? 76 : 54, 20);
            auto what = text(e.title.empty() ? tr("(no name)") : personal::cut(e.title, 38), textSize(TextRole::Body), kWhite);
            what->setFlexGrow(1.0f);
            auto r = std::make_shared<FlexRow>(Widgets{when, what});
            r->setGap(8);
            auto b = std::make_shared<ButtonWidget>(r, [] { if (g_close_notices) g_close_notices(); openIn("com.freebsdx.calendar", ""); });
            b->setPadding(5);
            b->setBorderRadius(radius::control);
            b->setBackgroundColor(kNone);
            b->setAccessibilityLabel(when->text() + " " + what->text());
            list->addChild(b);
        }
        if (on.size() > kMost) list->addChild(text(trf("and {0} more", {std::to_string(on.size() - kMost)}), 12, kDim));
        if (on.empty()) list->addChild(text(tr("Nothing on"), textSize(TextRole::Body), kFar));
        XApplication::requestFrame();
    }
};

}  // namespace

CalendarWidgets buildCalendar() {
    auto* m = new Month;                             // (as long as the desktop runs)
    const auto button = [](const char* icon, const char* says, std::function<void()> go) {
        auto b = std::make_shared<ButtonWidget>(icon, std::move(go));
        b->setPadding(6);
        b->setFontSize(textSize(TextRole::Subtitle));
        b->setBorderRadius(radius::control);
        b->setBackgroundColor(ThemeRole::Hover);
                b->setAccessibilityLabel(tr(says));
        return b;
    };
    auto head = std::make_shared<FlexRow>(Widgets{m->title, std::make_shared<Spacer>(1, 1, true), button(ICON_RING_DOT, "Today", [m] { m->go(today()); }),
                                                  button(ICON_CHEVRON_LEFT, "The month before", [m] { m->turn(-1); }), button(ICON_CHEVRON_RIGHT, "The month after", [m] { m->turn(1); })});
    head->setGap(6);
    head->setCrossAxisAlignment(CrossAxisAlignment::Center);
    m->grid->setGap(2);
    m->list->setGap(2);
    m->list->setCrossAxisAlignment(CrossAxisAlignment::Stretch);
    for (const auto& w : Widgets{head, m->grid, m->which, m->list}) m->all->addChild(w);
    m->all->setGap(8);
    m->all->setCrossAxisAlignment(CrossAxisAlignment::Stretch);
    return {m->all, [m] { m->opened(); }, [m] { m->ask(); }};
}
