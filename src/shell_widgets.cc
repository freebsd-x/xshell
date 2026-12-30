// The widgets board (#40): Super+W, or the weather at the left of the taskbar. Seven
// widgets, each the latest from an app the user already has; a click on one opens that app.
// Which there are, in what order and how big is the user's (Configuration: shell.widgets);
// taskbar.weather "0" hides the taskbar's button (Settings → Personalization → Taskbar).
// Nothing here goes to the network: the weather is the desktop's, as the Weather app shows it.
#include "shell_panels.h"
#include "widgets_board.h"
#include "xkit/application.h"
#include "xkit/clock_text.h"
#include "xkit/menu.h"
#include "xkit/render_node.h"
#include "xkit/text_call.h"
#include "xrender/image_decoder.h"
#include "xshell/shell_sandbox.h"
#include "shared/icons.h"
#include "shared/personal_data.h"
#include "../../../apps/Clock.xapp/src/korean_cities.h"
#include "../../../apps/Clock.xapp/src/zones.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <ctime>
#include <map>
#include <optional>
#include <sys/stat.h>
#include <unistd.h>

namespace {

using Widgets = std::vector<std::shared_ptr<Widget>>;
using Clock = std::chrono::steady_clock;
using board::Kind;
using board::Size;

const Color kNone = kTransparent, kWhite = shellTheme().text, kDim = shellTheme().textSecondary,
            kCard = withAlpha(shellTheme().surface, 0.96f), kTrack = shellTheme().border,
            kBoard = withAlpha(shellTheme().background, 0.97f), kSoft = shellTheme().hover;
constexpr float kWidth = 480, kPad = 16, kGap = 12, kUnit = 148, kCardPad = 14, kRest = 14;
constexpr float kFull = kWidth - 2 * kPad - 12, kHalf = (kFull - kGap) / 2;
constexpr size_t kNo = SIZE_MAX;
constexpr size_t kMostCities = 6;
constexpr off_t kMostPicture = 16 << 20;

std::shared_ptr<TextWidget> text(const std::string& s, float size, Color c, uint16_t weight = 0) {
    auto t = std::make_shared<TextWidget>(s, size);
    t->setColor(c);
    if (weight) t->setFontWeight(weight);
    return t;
}
std::shared_ptr<Spacer> grow() { return std::make_shared<Spacer>(1, 1, true); }

// At most `n` letters, "…" where it's cut.
std::string shorten(const std::string& s, size_t n) {
    size_t letters = 0;
    for (size_t i = 0; i < s.size(); ++i) {
        if ((static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) continue;
        if (letters++ == n) return s.substr(0, i) + "…";
    }
    return s;
}
std::string field(const char* s, size_t n) { return {s, ::strnlen(s, n)}; }

std::tm localNow() {
    const std::time_t now = std::time(nullptr);
    std::tm t{};
    ::localtime_r(&now, &t);
    return t;
}
// A day in the desktop's language: `english` as before, or Korean's parts.
std::string day(const char* english, unsigned korean_parts) {
    const std::tm t = localNow();
    std::string s = fbx::xkit::localTime(t, english, korean_parts, false);
    while (s.find("  ") != std::string::npos) s.erase(s.find("  "), 1);   // (%e's space)
    return s;
}
std::string stamp(const char* format) {
    const std::tm t = localNow();
    char b[64]{};
    std::strftime(b, sizeof(b), format, &t);
    std::string s = b;
    while (s.find("  ") != std::string::npos) s.erase(s.find("  "), 1);   // (%e's space)
    return s;
}
int today() { const std::tm t = localNow(); return personal::dayOf(t.tm_year + 1900, t.tm_mon + 1, t.tm_mday); }
// A forecast's day, "2026-12-31", as it's called today. (One heard yesterday begins with yesterday.)
std::string forecastDay(const std::string& date) {
    const int on = personal::dayFrom(date);
    if (on == personal::kNoDay) return shorten(date, 10);
    if (on == today()) return tr("Today");
    if (on == today() + 1) return tr("Tomorrow");
    std::tm t = localNow();
    t.tm_mday += on - today();
    t.tm_hour = 12, t.tm_min = t.tm_sec = 0, t.tm_isdst = -1;
    (void)std::mktime(&t);
    return fbx::xkit::localTime(t, "%A", fbx::xkit::kWeekday, false);
}
int minuteNow() { const std::tm t = localNow(); return t.tm_hour * 60 + t.tm_min; }
std::string hhmm(int minutes) { return fbx::xkit::clockText(minutes, XApplication::hour12()); }   // (12 or 24 hours, as chosen)
std::string there(int64_t utc, int offset) { return hhmm(static_cast<int>(((utc + offset) / 60 % 1440 + 1440) % 1440)); }

std::string readWhole(int fd, size_t most) {
    std::string out;
    if (fd < 0) return out;
    char b[8192];
    for (ssize_t n; (n = ::read(fd, b, sizeof(b))) > 0;) {
        out.append(b, static_cast<size_t>(n));
        if (out.size() > most) { out.clear(); break; }
    }
    ::close(fd);
    return out;
}

// ── A card's top row: a click opens, a drag moves it, the right button its menu ──

struct Grip {
    std::function<void(float x, float y, bool right)> press;
    std::function<void(float x, float y)> move, release;
};
class GripWidget : public Widget {
public:
    GripWidget(std::shared_ptr<Widget> child, Grip on) : child(std::move(child)), on(std::move(on)) {}
    [[nodiscard]] std::shared_ptr<Element> createElement() noexcept override;
    std::shared_ptr<Widget> child;
    Grip on;
    std::shared_ptr<std::weak_ptr<RenderNode>> node = std::make_shared<std::weak_ptr<RenderNode>>();
};
class GripElement : public Element {
public:
    explicit GripElement(std::shared_ptr<GripWidget> w) { widget_ = std::move(w); renderNode_ = std::make_shared<RenderFlexColumn>(); }
    void mount(std::shared_ptr<Element> p) noexcept override {
        parent_ = p;
        renderNode_->setOwnerElement(shared_from_this());
        *me().node = renderNode_;
        child_ = me().child->createElement();
        child_->mount(shared_from_this());
        renderNode_->addChild(child_->getRenderNode());
    }
    void update(std::shared_ptr<Widget> w) noexcept override { widget_ = std::move(w); *me().node = renderNode_; }
    void unmount() noexcept override { if (child_) child_->unmount(); renderNode_->clearChildren(); parent_.reset(); }
    void onThemeChanged(const Theme& t) noexcept override { if (child_) child_->onThemeChanged(t); }
    void syncState() noexcept override { if (child_) child_->syncState(); }
    [[nodiscard]] bool handleEvent(const InputMessage& e) noexcept override {
        if (e.type_ != InputEventType::MouseMove && e.type_ != InputEventType::MouseButton) return false;
        const auto x = static_cast<float>(e.value_a_), y = static_cast<float>(e.value_b_);
        const bool held = XApplication::getPointerCapture().get() == this;
        if (!held) {                                     // (events go to every element: is it here?)
            const Offset o = renderNode_->getAbsoluteOffset();
            const ::fbx::xkit::Size s = renderNode_->getSize();
            if (x < o.x_ || y < o.y_ || x > o.x_ + s.width_ || y > o.y_ + s.height_) return false;
        }
        if (e.type_ == InputEventType::MouseMove) {
            if (held && me().on.move) me().on.move(x, y);
            return held;
        }
        const auto button = XApplication::pointerButton(e);
        if (button == XApplication::PointerButton::Middle) return false;
        if (e.char_value_ != 0) {
            const bool right = button == XApplication::PointerButton::Right;
            me().on.press(x, y, right);
            if (!right) XApplication::capturePointer(shared_from_this());
        } else if (held && button != XApplication::PointerButton::Right) {
            me().on.release(x, y);
        }
        return true;
    }
private:
    GripWidget& me() const { return static_cast<GripWidget&>(*widget_); }
    std::shared_ptr<Element> child_;
};
std::shared_ptr<Element> GripWidget::createElement() noexcept {
    return std::make_shared<GripElement>(std::static_pointer_cast<GripWidget>(shared_from_this()));
}

const char* iconOf(Kind k) {
    switch (k) {
        case Kind::Weather:  return ICON_SUN;
        case Kind::Calendar: return ICON_CALENDAR;
        case Kind::Clock:    return ICON_CLOCK;
        case Kind::Notes:    return ICON_NOTE;
        case Kind::Photos:   return ICON_PICTURE;
        case Kind::Music:    return ICON_MUSIC;
        case Kind::System:   return ICON_MONITOR;
    }
    return "";
}
const char* whatOf(Kind k) {
    switch (k) {
        case Kind::Weather:  return "Now and the coming days, from Weather";
        case Kind::Calendar: return "Today's date and what's next";
        case Kind::Clock:    return "The time here and in the cities chosen in Clock";
        case Kind::Notes:    return "The latest notes, and a new one";
        case Kind::Photos:   return "A picture from your Pictures folder";
        case Kind::Music:    return "What's playing, to pause it or skip";
        case Kind::System:   return "Processor, memory, disk and battery";
    }
    return "";
}

// ── The board ────────────────────────────────────────────────────────────────

struct Board {
    std::map<std::string, std::string> exec;          // app id → its program
    std::map<std::string, std::string> names;         // app id → its name
    std::vector<board::Item> items = board::defaults();
    bool adding = false;

    std::shared_ptr<FlexColumn> window, cards_col = std::make_shared<FlexColumn>();
    std::shared_ptr<TextWidget> time_text = text("", textSize(TextRole::LargeTitle), kWhite, 600), date_text = text("", textSize(TextRole::Body), kDim);
    std::shared_ptr<ButtonWidget> add_button, button;
    std::shared_ptr<TextWidget> button_icon = text(ICON_APPS, textSize(TextRole::Subtitle), kWhite), button_temp = text("", textSize(TextRole::Body), kWhite);
    bool button_on = true;

    struct Card { Kind kind; std::shared_ptr<FlexColumn> box; std::shared_ptr<std::weak_ptr<RenderNode>> grip; float w = 0, h = 0; };
    std::vector<Card> cards;
    size_t current = kNo, held = kNo;
    float held_x = 0, held_y = 0;
    bool dragging = false;

    // What they show.
    std::optional<WeatherCondition> weather;
    std::vector<WeatherForecastDay> days;
    bool fahrenheit = false;
    std::vector<board::Event> events;
    bool events_known = false;
    struct City { std::string zone; zones::Zone z; };
    std::vector<City> cities;
    std::string cities_text = "\x01";                 // (not asked yet)
    std::vector<NoteEntry> notes;
    bool notes_known = false;
    MediaPlayerState music{};
    SystemLoad readings{};
    int cpu = -1, mem = -1, disk = -1, battery = -1;
    struct Photo { std::string path; std::vector<uint8_t> px; uint32_t w = 0, h = 0; };
    Photo photo;
    size_t photo_at = 0;
    bool photo_none = false;

    // What changes without the board being built again.
    struct Live {
        std::vector<std::pair<std::shared_ptr<TextWidget>, int>> clocks;   // and the zone's index (-1: here)
        std::shared_ptr<TextWidget> cpu, mem, disk, bat;
        std::shared_ptr<Widget> cpu_bar, mem_bar, disk_bar, bat_bar;
        float bar_w = 0;
    } live;

    Clock::time_point next_weather{}, next_system{}, next_photo{};
    int shown_minute = -1, shown_day = 0;

    // ── Asking ──────────────────────────────────────────────────────────────

    static std::string cityShown(const std::string& zone) {
        const std::string_view ko = fbx::xkit::korean() ? zones::koreanName(zone) : std::string_view{};
        return ko.empty() ? board::cityOf(zone) : std::string(ko);
    }
    static void config(const std::string& key, std::function<void(const std::string&)> then) {
        if (!g_shell_xbus) return;
        char k[32]{};
        std::strncpy(k, key.c_str(), sizeof(k) - 1);
        g_shell_xbus->Call("com.freebsdx.Configuration", 0x01, {reinterpret_cast<const uint8_t*>(k), sizeof(k)},
                           [then = std::move(then)](const XBusMessage& r) {
                               then(field(reinterpret_cast<const char*>(r.payload_), sizeof(ConfigValue{}.value_) - 1));
                           });
    }
    static void setConfig(const std::string& key, const std::string& value) {
        if (!g_shell_xbus) return;
        ConfigValue kv{};
        std::strncpy(kv.key_, key.c_str(), sizeof(kv.key_) - 1);
        std::strncpy(kv.value_, value.c_str(), sizeof(kv.value_) - 1);
        g_shell_xbus->Call("com.freebsdx.Configuration", 0x02, {reinterpret_cast<const uint8_t*>(&kv), sizeof(kv)}, nullptr);
    }
    // One of the few app settings the shell may read (kShownToShell).
    static void shown(const std::string& name, std::function<void(std::optional<std::string>)> then) {
        if (!g_shell_xbus) return;
        AppSetting a{};
        std::strncpy(a.name_, name.c_str(), sizeof(a.name_) - 1);
        g_shell_xbus->Call("com.freebsdx.AppSettings", static_cast<uint32_t>(AppSettingsOpcode::Shown),
                           {reinterpret_cast<const uint8_t*>(&a), sizeof(a)}, [then = std::move(then)](const XBusMessage& r) {
                               AppSetting got{};
                               std::memcpy(&got, r.payload_, sizeof(got));
                               then(got.found_ ? std::optional(field(got.value_, sizeof(got.value_))) : std::nullopt);
                           });
    }

    void load() {
        config("shell.widgets", [this](const std::string& v) { items = board::parse(v); show(); });
        config("taskbar.weather", [this](const std::string& v) { button_on = v != "0"; button->setVisibility(button_on); XApplication::requestFrame(); });
    }
    void keep() const { setConfig("shell.widgets", board::text(items)); }

    // The sky in the desktop's language: the site only says it in English, so by its icon.
    static std::string sky(const std::string& english, const std::string& icon) {
        if (!fbx::xkit::korean()) return english;
        static const std::pair<const char*, const char*> kKo[] = {
            {ICON_SUN, "맑음"}, {ICON_PARTLY_CLOUDY, "구름 조금"}, {ICON_CLOUD, "흐림"}, {ICON_SHOWERS, "이슬비"}, {ICON_RAIN, "비"},
            {ICON_STORM, "뇌우"}, {ICON_SNOWFLAKE, "눈"}, {ICON_SNOW, "진눈깨비"}, {ICON_FOG, "안개"}};
        for (const auto& [i, ko] : kKo) if (icon == i) return ko;
        return english;
    }

    void askWeather() {
        if (!g_shell_xbus) return;
        g_shell_xbus->Call("com.freebsdx.Weather", static_cast<uint32_t>(WeatherOpcode::GetCurrent), {}, [this](const XBusMessage& m) { heardWeather(m); });
        shown("com.freebsdx.weather/unit", [this](std::optional<std::string> v) {
            const bool f = v && *v == "f";
            if (f != fahrenheit) { fahrenheit = f; showButton(); redraw(); }
        });
        days.clear();
        askDay(0);
    }
    void askDay(uint32_t n) {
        g_shell_xbus->Call("com.freebsdx.Weather", static_cast<uint32_t>(WeatherOpcode::GetForecast), {reinterpret_cast<const uint8_t*>(&n), sizeof(n)},
                           [this, n](const XBusMessage& m) {
                               WeatherForecastPage p{};
                               std::memcpy(&p, m.payload_, sizeof(p));
                               if (p.count_ == 1 && days.size() == n) days.push_back(p.day_);
                               if (p.has_more_ && n < 4) askDay(n + 1); else redraw();
                           });
    }
    void heardWeather(const XBusMessage& m) {
        WeatherCondition c{};
        std::memcpy(&c, m.payload_, sizeof(c));
        if (c.condition_[0] != '\0' || c.city_[0] != '\0') weather = c;
        else if (weather) weather.reset();                           // (another place, not heard of yet)
        else return;                                                 // (not fetched yet)
        showButton();
        redraw();
    }

    void askEvents() {
        const int t = today();
        callWithText<CalendarSaved>("com.freebsdx.Calendar", CalendarOpcode::EventsIn, CalendarDays{t, t + 7, {}}, "",
                                    [this](const CalendarSaved&, const std::string& said) {
            events.clear();
            for (const auto& f : personal::readRecords(said)) {
                const personal::Event e = personal::eventFrom(f);
                int on = personal::kNoDay;
                for (const auto& [k, v] : f) if (k == "on") on = personal::dayFrom(v);
                if (on != personal::kNoDay) events.push_back({on, e.start, e.end, e.all_day, e.title});
            }
            events_known = true;
            redraw();
        });
    }

    void askCities() {
        shown("com.freebsdx.clock/cities", [this](std::optional<std::string> v) {
            const std::string s = v.value_or("");
            if (s == cities_text) return;
            cities_text = s;
            cities.clear();
            for (size_t i = 0; i < s.size() && cities.size() < kMostCities;) {
                const size_t end = std::min(s.find('|', i), s.size());
                const std::string zone = s.substr(i, end - i);
                i = end + 1;
                if (zone.empty() || zone.size() > 80 || zone[0] == '/' || zone.find("..") != std::string::npos) continue;
                const int fd = fbx::xshell::sandbox::openFile("/usr/share/zoneinfo/" + zone);
                if (auto z = zones::Zone::read(readWhole(fd, 1 << 20))) cities.push_back({zone, *z});
            }
            redraw();
        });
    }

    void askNotes() {
        auto got = std::make_shared<std::function<void(const std::vector<NoteEntry>&)>>([this](const std::vector<NoteEntry>& some) {
            notes = some;
            notes_known = true;
            redraw();
        });
        loadNotesMini(got);
    }

    void askSystem() {
        if (!g_shell_xbus) return;
        g_shell_xbus->Call("com.freebsdx.Process", static_cast<uint32_t>(ProcessOpcode::GetLoad), {}, [this](const XBusMessage& m) {
            SystemLoad l{};
            std::memcpy(&l, m.payload_, sizeof(l));
            if (readings.at_ms_ != 0) cpu = board::percent(readings.cpu_busy_, readings.cpu_all_, l.cpu_busy_, l.cpu_all_);
            readings = l;
            mem = board::share(l.mem_used_, l.mem_all_);
            showSystem();
        });
        g_shell_xbus->Call("com.freebsdx.Power", static_cast<uint32_t>(PowerOpcode::GetPowerState), {}, [this](const XBusMessage& m) {
            PowerState p{};
            std::memcpy(&p, m.payload_, sizeof(p));
            battery = p.battery_state_ == 3 ? -1 : static_cast<int>(std::min<uint32_t>(p.battery_life_, 100));
            showSystem();
        });
        // The disk the home folder is on: how full.
        const char* home = std::getenv("HOME");
        disk = fbx::xshell::sandbox::roomAt(home && *home ? home : "/").used;
    }

    // A picture from ~/Pictures: the next one each time, made as small as the card.
    void askPhoto(bool next) {
        const char* home = std::getenv("HOME");
        const std::string dir = std::string(home && *home ? home : "/") + "/Pictures";
        std::vector<fbx::xshell::sandbox::Entry> all;
        std::vector<std::string> pictures;
        if (fbx::xshell::sandbox::list(dir, all))
            for (const auto& e : all) {
                std::string low = e.name;
                for (char& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                if (e.is_file && !e.name.starts_with(".") && (low.ends_with(".png") || low.ends_with(".jpg") || low.ends_with(".jpeg")))
                    pictures.push_back(e.name);
            }
        std::ranges::sort(pictures);
        if (pictures.empty()) { photo = {}; photo_none = true; redraw(); return; }
        photo_none = false;
        if (next) ++photo_at;
        for (size_t tries = 0; tries < std::min<size_t>(pictures.size(), 4); ++tries, ++photo_at) {
            const std::string path = dir + "/" + pictures[photo_at % pictures.size()];
            if (path == photo.path && !photo.px.empty() && !next) return;
            const int fd = fbx::xshell::sandbox::openFile(path);
            struct stat st{};
            if (fd < 0) continue;
            if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size > kMostPicture) { ::close(fd); continue; }
            const auto img = fbx::xrender::ImageDecoder::decodeBytes(readWhole(fd, kMostPicture));
            if (!img || img->width_ == 0 || img->height_ == 0 || img->pixels_.size() < size_t{img->width_} * img->height_ * 4) continue;
            photo = {path, {}, 0, 0};
            shrink(*img, kFull - 2 * kCardPad, 2 * kUnit + kGap - 2 * kCardPad - 44);
            redraw();
            return;
        }
    }
    // Each pixel the average of those it stands for.
    template <typename Image>
    void shrink(const Image& img, float most_w, float most_h) {
        const double by = std::max({1.0, img.width_ / static_cast<double>(most_w), img.height_ / static_cast<double>(most_h)});
        const auto w = static_cast<uint32_t>(std::max(1.0, img.width_ / by)), h = static_cast<uint32_t>(std::max(1.0, img.height_ / by));
        photo.px.assign(size_t{w} * h * 4, 0);
        for (uint32_t y = 0; y < h; ++y)
            for (uint32_t x = 0; x < w; ++x) {
                const auto x0 = std::min(img.width_ - 1, static_cast<uint32_t>(x * by));
                const auto x1 = std::max(x0 + 1, std::min(img.width_, static_cast<uint32_t>((x + 1) * by)));
                const auto y0 = std::min(img.height_ - 1, static_cast<uint32_t>(y * by));
                const auto y1 = std::max(y0 + 1, std::min(img.height_, static_cast<uint32_t>((y + 1) * by)));
                uint64_t sum[4]{};
                for (uint32_t sy = y0; sy < y1; ++sy)
                    for (uint32_t sx = x0; sx < x1; ++sx)
                        for (int c = 0; c < 4; ++c) sum[c] += img.pixels_[(size_t{sy} * img.width_ + sx) * 4 + c];
                const uint64_t n = uint64_t{x1 - x0} * (y1 - y0);
                for (int c = 0; c < 4; ++c) photo.px[(size_t{y} * w + x) * 4 + c] = static_cast<uint8_t>(sum[c] / n);
            }
        photo.w = w;
        photo.h = h;
    }

    // ── Heard ───────────────────────────────────────────────────────────────

    void heard(const XBusMessage& m) {
        const auto from = [&](const char* s) { return std::strcmp(m.service_name_, s) == 0; };
        if (from("com.freebsdx.Configuration") && m.opcode_ == 0x03) {
            ConfigValue kv{};
            std::memcpy(&kv, m.payload_, sizeof(kv));
            const std::string key = field(kv.key_, sizeof(kv.key_)), value = field(kv.value_, sizeof(kv.value_));
            if (key == "shell.widgets" && board::parse(value) != items) { items = board::parse(value); current = kNo; show(); }
            if (key == "taskbar.weather") { button_on = value != "0"; button->setVisibility(button_on); XApplication::requestFrame(); }
        } else if (from("com.freebsdx.Weather") && m.opcode_ == static_cast<uint32_t>(WeatherOpcode::WeatherChanged)) {
            heardWeather(m);
            if (window->isVisible()) { days.clear(); askDay(0); }   // (the days came with it)
        } else if (from("com.freebsdx.MediaPlayer") && m.opcode_ == static_cast<uint32_t>(MediaPlayerOpcode::StateChanged)) {
            // (A player says where it is each second. The cards aren't made anew for that: a
            // click just then, or what Tab was on, would be lost.)
            MediaPlayerState now{};
            std::memcpy(&now, m.payload_, sizeof(now));
            const bool same = field(now.title_, sizeof(now.title_)) == field(music.title_, sizeof(music.title_)) &&
                              field(now.artist_, sizeof(now.artist_)) == field(music.artist_, sizeof(music.artist_)) &&
                              (now.is_playing_ != 0) == (music.is_playing_ != 0);
            music = now;
            if (!same) redraw();
        } else if (from("com.freebsdx.Notes") && m.opcode_ == static_cast<uint32_t>(NotesOpcode::NoteChanged)) {
            if (window->isVisible()) askNotes(); else notes_known = false;
        } else if (from("com.freebsdx.Calendar") && m.opcode_ == static_cast<uint32_t>(CalendarOpcode::Changed)) {
            if (window->isVisible()) askEvents(); else events_known = false;
        }
    }

    // ── Shown ───────────────────────────────────────────────────────────────

    void showButton() {
        if (weather) {
            button_icon->setText(field(weather->icon_, sizeof(weather->icon_)));
            button_temp->setText(board::degrees(weather->temp_c_, weather->temp_f_, fahrenheit));
            button->setAccessibilityLabel(tr("Widgets") + ". " + weatherSays());
        } else {
            button_icon->setText(ICON_APPS);
            button_temp->setText("");
            button->setAccessibilityLabel(tr("Widgets"));
        }
        XApplication::requestFrame();
    }

    void redraw() { if (window->isVisible()) show(); }

    void show() {
        shown_day = today();
        time_text->setText(hhmm(minuteNow()));
        date_text->setText(day("%A, %e %B", fbx::xkit::kMonthDay | fbx::xkit::kWeekday));
        add_button->setText(adding ? tr("Done") : ICON_PLUS "  " + tr("Add widgets"));
        add_button->setAccessibilityLabel(tr(adding ? "Done adding widgets" : "Add widgets"));
        cards_col->clearChildren();
        cards.clear();
        live = {};
        if (adding) { showAdding(); XApplication::requestFrame(); return; }
        if (items.empty()) {
            auto none = text(tr("No widgets. Choose Add widgets to put some here."), textSize(TextRole::Body), kDim);
            none->setMargin(20, 0, 0, 0);
            cards_col->addChild(none);
        }
        const auto spots = board::layout(items);
        std::shared_ptr<FlexRow> row;
        int row_at = -1;
        for (size_t i = 0; i < items.size(); ++i) {
            if (!row || spots[i].row != row_at) {
                row = std::make_shared<FlexRow>(Widgets{});
                row->setGap(kGap);
                cards_col->addChild(row);
                row_at = spots[i].row;
            }
            row->addChild(card(i));
        }
        XApplication::requestFrame();
    }

    void showAdding() {
        auto heading = text(tr("Choose the widgets on the board"), textSize(TextRole::Subtitle), kWhite, 600);
        cards_col->addChild(heading);
        for (Kind k : board::kAll) {
            const bool on = board::has(items, k);
            auto words = std::make_shared<FlexColumn>(Widgets{text(tr(board::nameOf(k)), 14, kWhite), text(tr(whatOf(k)), 11, kDim)});
            words->setGap(3);
            words->setFlexGrow(1);
            auto act = std::make_shared<ButtonWidget>(tr(on ? "Remove" : "Add"), [this, k, on] {
                if (on) board::remove(items, k); else board::add(items, k);
                keep();
                XApplication::announce(fbx::xkit::trf(on ? "{0} removed" : "{0} added", {tr(board::nameOf(k))}));
                show();
            });
            act->setAccessibilityLabel(fbx::xkit::trf(on ? "Remove {0}" : "Add {0}", {tr(board::nameOf(k))}));
            if (on) act->setBackgroundColor(kSoft);
            else    act->setBackgroundColor(ThemeRole::AccentFill);   // (its label picks a readable colour)
            act->setFixedSize(84, 32);
            auto line = std::make_shared<FlexRow>(Widgets{text(iconOf(k), textSize(TextRole::Title), kWhite), words, act});
            line->setGap(12);
            line->setPadding(12);
            line->setCrossAxisAlignment(CrossAxisAlignment::Center);
            line->setBackgroundColor(kCard);
            line->setBorderRadius(radius::card);
            line->setFixedSize(kFull, 0);
            cards_col->addChild(line);
        }
    }

    // ── One widget ──────────────────────────────────────────────────────────

    std::shared_ptr<Widget> card(size_t i) {
        const board::Item it = items[i];
        const float w = it.size == Size::Small ? kHalf : kFull, h = it.size == Size::Large ? 2 * kUnit + kGap : kUnit;
        const float inner = w - 2 * kCardPad;
        auto name = text(tr(board::nameOf(it.kind)), 12, kDim);
        auto top_words = std::make_shared<FlexRow>(Widgets{text(iconOf(it.kind), textSize(TextRole::Body), kDim), name, grow()});
        top_words->setGap(7);
        top_words->setCrossAxisAlignment(CrossAxisAlignment::Center);
        auto grip = std::make_shared<GripWidget>(top_words, Grip{
            [this, i](float x, float y, bool right) {
                if (right) { pick(i); menu(i); return; }
                held = i; held_x = x; held_y = y; dragging = false;
            },
            [this](float x, float y) {
                if (held == kNo || dragging || std::hypot(x - held_x, y - held_y) < 8) return;
                dragging = true;
                if (held < cards.size()) cards[held].box->setBackgroundColor(ThemeRole::AccentSubtle);
                XApplication::requestFrame();
            },
            [this](float x, float y) { released(x, y); }});
        grip->setFlexGrow(1);
        auto more = std::make_shared<ButtonWidget>(ICON_MORE, [this, i] { pick(i); menu(i); });
        more->setBackgroundColor(kNone);
        more->setPadding(2);
        more->setAccessibilityLabel(fbx::xkit::trf("More options for {0}", {tr(board::nameOf(it.kind))}));
        auto top = std::make_shared<FlexRow>(Widgets{grip, more});
        top->setCrossAxisAlignment(CrossAxisAlignment::Center);

        std::shared_ptr<Widget> body = bodyOf(i, it, inner, h - 2 * kCardPad - 30);
        auto box = std::make_shared<FlexColumn>(Widgets{top, body});
        box->setGap(6);
        box->setPadding(kCardPad);
        box->setFixedSize(w, h);
        if (i == current) box->setBackgroundColor(ThemeRole::AccentSubtle);
        else              box->setBackgroundColor(kCard);
        box->setBorderRadius(radius::card);
        box->setAccessibilityLabel(says(i));
        cards.push_back({it.kind, box, grip->node, w, h});
        return box;
    }

    // What's in it: a click on most of it opens the app.
    std::shared_ptr<Widget> bodyOf(size_t i, const board::Item& it, float inner, float room) {
        const auto opens = [this, i](std::shared_ptr<Widget> what) {
            auto b = std::make_shared<ButtonWidget>(std::move(what), [this, i] { open(i); });
            b->setBackgroundColor(kNone);
            b->setPadding(0);
            b->setFlexGrow(1);
            b->setAccessibilityLabel(says(i));
            return b;
        };
        const bool small = it.size == Size::Small, large = it.size == Size::Large;
        auto col = std::make_shared<FlexColumn>(Widgets{});
        col->setGap(5);
        switch (it.kind) {
        case Kind::Weather: {
            if (!weather) {
                col->addChild(text(tr("The weather isn't known yet."), textSize(TextRole::Body), kWhite));
                col->addChild(text(tr(small ? "Open Weather" : "Open Weather to choose your place"), textSize(TextRole::Caption), kDim));
                return opens(col);
            }
            const WeatherCondition& c = *weather;
            const std::string cond = sky(field(c.condition_, sizeof(c.condition_)), field(c.icon_, sizeof(c.icon_))), city = field(c.city_, sizeof(c.city_));
            auto now = std::make_shared<FlexRow>(Widgets{text(field(c.icon_, sizeof(c.icon_)), small ? 28 : 36, kWhite),
                                                         text(board::degrees(c.temp_c_, c.temp_f_, fahrenheit), small ? 26 : 34, kWhite, 600)});
            now->setGap(8);
            now->setCrossAxisAlignment(CrossAxisAlignment::Center);
            if (!small) {
                const int feels_f = c.feels_c_ * 9 / 5 + 32;
                auto side = std::make_shared<FlexColumn>(Widgets{text(shorten(cond, 26), textSize(TextRole::Body), kWhite),
                    text(fbx::xkit::trf("Feels like {0}", {board::degrees(c.feels_c_, feels_f, fahrenheit)}), 11, kDim)});
                side->setGap(2);
                side->setMargin(0, 0, 0, 10);
                now->addChild(side);
            }
            col->addChild(now);
            col->addChild(text(shorten(small ? cond : city, small ? 16 : 40), textSize(TextRole::Caption), kDim));
            if (small) return opens(col);
            const size_t show_days = std::min<size_t>(days.size(), large ? 3 : 3);
            if (show_days && (large || room > 90)) {
                auto row = std::make_shared<FlexRow>(Widgets{});
                row->setGap(8);
                for (size_t d = 0; d < show_days; ++d) {
                    const WeatherForecastDay& day = days[d];
                    const std::string label = forecastDay(field(day.date_, sizeof(day.date_)));
                    auto one = std::make_shared<FlexColumn>(Widgets{text(label, textSize(TextRole::Caption), kDim), text(field(day.icon_, sizeof(day.icon_)), 18, kWhite),
                        text(board::degrees(day.max_c_, day.max_f_, fahrenheit) + " " + board::degrees(day.min_c_, day.min_f_, fahrenheit), textSize(TextRole::Caption), kWhite)});
                    one->setGap(2);
                    one->setFixedSize((inner - 16) / 3, 0);
                    row->addChild(one);
                }
                if (large) col->addChild(text(fbx::xkit::trf("Humidity {0}%  ·  Wind {1} km/h {2}  ·  UV {3}", {std::to_string(c.humidity_), std::to_string(c.wind_kph_),
                                              field(c.wind_dir_, sizeof(c.wind_dir_)), std::to_string(c.uv_index_)}), 11, kDim));
                col->addChild(row);
            }
            return opens(col);
        }
        case Kind::Calendar: {
            col->addChild(text(small ? day("%a %e %b", fbx::xkit::kMonthDay | fbx::xkit::kShortDay) : day("%A, %e %B", fbx::xkit::kMonthDay | fbx::xkit::kWeekday), small ? 14 : 16, kWhite, 600));
            const size_t most = small ? 2 : large ? 8 : 3;
            const auto next = board::upcoming(events, today(), minuteNow(), most);
            if (!events_known) col->addChild(text("…", textSize(TextRole::Body), kDim));
            else if (next.empty()) col->addChild(text(tr(small ? "Nothing else" : "Nothing else this week"), textSize(TextRole::Body), kDim));
            for (const auto& e : next) {
                std::string when = e.all_day ? tr("All day") : hhmm(e.start);
                if (e.day != today()) when = tr(e.day == today() + 1 ? "Tomorrow" : "Later") + (small ? "" : " " + when);
                auto line = std::make_shared<FlexRow>(Widgets{[&] { auto t = text(when, textSize(TextRole::Caption), kWhite); t->setColor(ThemeRole::AccentText); return t; }(), text(shorten(e.title, small ? 12 : 34), textSize(TextRole::Body), kWhite)});
                line->setGap(8);
                col->addChild(line);
            }
            return opens(col);
        }
        case Kind::Clock: {
            auto here = text(hhmm(minuteNow()), small ? 26 : 30, kWhite, 600);
            live.clocks.emplace_back(here, -1);
            col->addChild(here);
            if (cities.empty()) { col->addChild(text(tr(small ? "Add cities in Clock" : "Choose cities in Clock to see them here"), textSize(TextRole::Caption), kDim)); return opens(col); }
            const size_t most = small ? 1 : large ? kMostCities : 3;
            const int64_t now = std::time(nullptr);
            const int here_offset = static_cast<int>(localNow().tm_gmtoff);
            for (size_t c = 0; c < std::min(most, cities.size()); ++c) {
                const int off = cities[c].z.offset(now);
                auto t = text(there(now, off), textSize(TextRole::Body), kWhite, 600);
                live.clocks.emplace_back(t, static_cast<int>(c));
                auto line = std::make_shared<FlexRow>(Widgets{text(shorten(cityShown(cities[c].zone), small ? 9 : 18), 12, kDim), grow(), t});
                if (!small) line->addChild(text("  " + board::dayThere(now, off, here_offset), textSize(TextRole::Caption), kDim));
                line->setFixedSize(inner, 0);
                col->addChild(line);
            }
            return opens(col);
        }
        case Kind::Notes: {
            if (!notes_known) col->addChild(text("…", textSize(TextRole::Body), kDim));
            else if (notes.empty()) col->addChild(text(tr("No notes yet"), textSize(TextRole::Body), kDim));
            const size_t most = small ? 1 : large ? 4 : 2;
            for (size_t n = 0; n < std::min(most, notes.size()); ++n) {
                const NoteEntry& e = notes[n];
                std::string title = field(e.title_, sizeof(e.title_));
                const std::string body = field(e.body_, sizeof(e.body_));
                if (title.empty()) title = body.empty() ? tr("Untitled") : body;
                auto words = std::make_shared<FlexColumn>(Widgets{text(shorten(title, small ? 14 : 36), textSize(TextRole::Body), kWhite)});
                if (!small && !body.empty() && body != title) words->addChild(text(shorten(body, 44), textSize(TextRole::Caption), kDim));
                words->setGap(2);
                auto b = std::make_shared<ButtonWidget>(words, [this, id = e.id_] { launch("com.freebsdx.notes", "note:" + std::to_string(id)); });
                b->setBackgroundColor(kSoft);
                b->setPadding(6);
                b->setFixedSize(inner, 0);
                b->setAccessibilityLabel(fbx::xkit::trf("Note: {0}", {title}));
                col->addChild(b);
            }
            auto fresh = std::make_shared<ButtonWidget>(ICON_PLUS "  " + tr("New note"), [this] { launch("com.freebsdx.notes", "new"); });
            fresh->setBackgroundColor(kNone);
            fresh->setColor(ThemeRole::AccentText);
            fresh->setPadding(2);
            col->addChild(fresh);
            return col;
        }
        case Kind::Photos: {
            if (photo.px.empty()) {
                col->addChild(text(photo_none ? tr("No pictures yet") : "…", textSize(TextRole::Body), kWhite));
                if (photo_none) col->addChild(text(tr(small ? "Put some in Pictures" : "Pictures in your Pictures folder are shown here"), textSize(TextRole::Caption), kDim));
                return opens(col);
            }
            const float most_w = inner, most_h = std::max(20.0f, room - (small ? 0 : 18));
            const float by = std::max({1.0f, photo.w / most_w, photo.h / most_h});
            auto img = std::make_shared<ImageWidget>(photo.px, photo.w, photo.h);
            img->setFixedSize(photo.w / by, photo.h / by);
            col->addChild(img);
            col->setCrossAxisAlignment(CrossAxisAlignment::Center);
            if (!small) col->addChild(text(shorten(photo.path.substr(photo.path.rfind('/') + 1), 40), 11, kDim));
            return opens(col);
        }
        case Kind::Music: {
            const std::string title = field(music.title_, sizeof(music.title_)), artist = field(music.artist_, sizeof(music.artist_));
            auto words = std::make_shared<FlexColumn>(Widgets{text(title.empty() ? tr("Nothing playing") : shorten(title, small ? 14 : 34), textSize(TextRole::Subtitle), kWhite, 600)});
            if (!artist.empty()) words->addChild(text(shorten(artist, small ? 16 : 40), textSize(TextRole::Caption), kDim));
            words->setGap(2);
            col->addChild(opens(words));
            auto play = std::make_shared<ButtonWidget>(music.is_playing_ ? ICON_PAUSE : ICON_PLAY, [this] {
                tellMusic(music.is_playing_ ? MediaPlayerOpcode::Pause : MediaPlayerOpcode::Play);
            });
            play->setAccessibilityLabel(tr(music.is_playing_ ? "Pause" : "Play"));
            auto next = std::make_shared<ButtonWidget>(ICON_SKIP_NEXT, [this] { tellMusic(MediaPlayerOpcode::Next); });
            next->setAccessibilityLabel(tr("Next"));
            for (const auto& b : {play, next}) { b->setBackgroundColor(kSoft); b->setFixedSize(44, 32); }
            auto controls = std::make_shared<FlexRow>(Widgets{play, next});
            controls->setGap(8);
            col->addChild(controls);
            return col;
        }
        case Kind::System: {
            live.bar_w = small ? inner - 4 : inner - 150;
            const auto line = [&](const std::string& what, std::shared_ptr<TextWidget>& value, std::shared_ptr<Widget>& bar) {
                value = text("", textSize(TextRole::Body), kWhite);
                auto fill = std::make_shared<FlexRow>(Widgets{});
                fill->setBackgroundColor(ThemeRole::Accent);
                fill->setBorderRadius(radius::pill(6.0f));
                fill->setFixedSize(0, 6);
                bar = fill;
                auto track = std::make_shared<FlexRow>(Widgets{fill});
                track->setBackgroundColor(kTrack);
                track->setBorderRadius(radius::pill(6.0f));
                track->setFixedSize(live.bar_w, 6);
                if (small) {
                    auto two = std::make_shared<FlexRow>(Widgets{text(what, textSize(TextRole::Caption), kDim), grow(), value});
                    two->setFixedSize(inner, 0);
                    auto both = std::make_shared<FlexColumn>(Widgets{two, track});
                    both->setGap(3);
                    col->addChild(both);
                } else {
                    auto label = text(what, textSize(TextRole::Body), kDim);
                    label->setFixedSize(90, 0);
                    value->setFixedSize(50, 0);
                    auto one = std::make_shared<FlexRow>(Widgets{label, track, value});
                    one->setGap(6);
                    one->setCrossAxisAlignment(CrossAxisAlignment::Center);
                    col->addChild(one);
                }
            };
            line(tr("Processor"), live.cpu, live.cpu_bar);
            line(tr("Memory"), live.mem, live.mem_bar);
            if (!small || it.size == Size::Large) line(tr("Disk"), live.disk, live.disk_bar);
            if (battery >= 0 && (!small || large)) line(tr("Battery"), live.bat, live.bat_bar);
            showSystem(false);
            return opens(col);
        }
        }
        return col;
    }

    void showSystem(bool frame = true) {
        const auto set = [this](const std::shared_ptr<TextWidget>& t, const std::shared_ptr<Widget>& bar, int v) {
            if (!t) return;
            t->setText(v < 0 ? "—" : std::to_string(v) + "%");
            if (bar) bar->setFixedSize(v < 0 ? 0.0f : live.bar_w * static_cast<float>(v) / 100.0f, 6);
        };
        set(live.cpu, live.cpu_bar, cpu);
        set(live.mem, live.mem_bar, mem);
        set(live.disk, live.disk_bar, disk);
        set(live.bat, live.bat_bar, battery);
        for (const auto& c : cards)
            if (c.kind == Kind::System) c.box->setAccessibilityLabel(systemSays());
        if (frame) XApplication::requestFrame();
    }

    void tellMusic(MediaPlayerOpcode op) const {
        if (g_shell_xbus) g_shell_xbus->Call("com.freebsdx.MediaPlayer", static_cast<uint32_t>(op), {}, nullptr);
    }

    // (What's on the screen is in the desktop's language; so is what is read out.)
    std::string weatherSays() const {
        const std::string degrees = std::to_string(fahrenheit ? weather->temp_f_ : weather->temp_c_), cond = field(weather->condition_, sizeof(weather->condition_));
        if (!fbx::xkit::korean()) return board::weatherSays(weather->temp_c_, weather->temp_f_, fahrenheit, cond);
        return cond.empty() ? fbx::xkit::trf("Weather, {0} degrees", {degrees})
                            : fbx::xkit::trf("Weather, {0} degrees, {1}", {degrees, sky(cond, field(weather->icon_, sizeof(weather->icon_)))});
    }
    std::string systemSays() const {
        const int c = std::max(cpu, 0), m = std::max(mem, 0), d = std::max(disk, 0);
        if (!fbx::xkit::korean()) return board::systemSays(c, m, d, battery);
        const std::string s = fbx::xkit::trf("System, processor {0} percent, memory {1} percent, disk {2} percent", {std::to_string(c), std::to_string(m), std::to_string(d)});
        return battery < 0 ? s : s + ", " + fbx::xkit::trf("battery {0} percent", {std::to_string(battery)});
    }
    std::string says(size_t i) const {
        if (i >= items.size()) return "";
        switch (items[i].kind) {
            case Kind::Weather:
                return weather ? weatherSays()
                               : tr("Weather, not known yet");
            case Kind::Calendar: {
                const size_t n = board::upcoming(events, today(), minuteNow(), 99).size();
                const std::string coming = n ? fbx::xkit::trf(n == 1 ? "{0} event coming" : "{0} events coming", {std::to_string(n)}) : tr("nothing coming");
                return fbx::xkit::trf("Calendar, {0}, {1}", {day("%A, %e %B", fbx::xkit::kMonthDay | fbx::xkit::kWeekday), coming});
            }
            case Kind::Clock: return tr("Clock") + ", " + hhmm(minuteNow());
            case Kind::Notes: return fbx::xkit::trf(notes.size() == 1 ? "Notes, {0} note" : "Notes, {0} notes", {std::to_string(notes.size())});
            case Kind::Photos: return photo.path.empty() ? tr("Photos, no pictures") : tr("Photos") + ", " + photo.path.substr(photo.path.rfind('/') + 1);
            case Kind::Music: {
                const std::string t = field(music.title_, sizeof(music.title_)), a = field(music.artist_, sizeof(music.artist_));
                return t.empty() ? tr("Now playing, nothing") : a.empty() ? fbx::xkit::trf("Now playing, {0}", {t}) : fbx::xkit::trf("Now playing, {0} by {1}", {t, a});
            }
            case Kind::System: return systemSays();
        }
        return "";
    }

    // ── Doing ───────────────────────────────────────────────────────────────

    void launch(const std::string& id, const std::string& file = "") {
        const auto it = exec.find(id);
        if (it == exec.end()) { XApplication::announce(tr("That app isn't installed")); return; }
        window->setVisibility(false);
        // (The one that's running shows it; a file is another window's.)
        if (file.starts_with('/')) launchApp(it->second, file);
        else openIn(id, file);
    }
    void open(size_t i) {
        if (i >= items.size()) return;
        const Kind k = items[i].kind;
        if (k == Kind::Photos && !photo.path.empty()) launch(board::appOf(k), photo.path);
        else launch(board::appOf(k));
    }

    void pick(size_t i) {
        if (i >= cards.size()) return;
        if (current < cards.size()) cards[current].box->setBackgroundColor(kCard);
        current = i;
        cards[i].box->setBackgroundColor(ThemeRole::AccentSubtle);
        XApplication::announce(says(i));
        XApplication::requestFrame();
    }

    void unpick() {
        if (current < cards.size()) cards[current].box->setBackgroundColor(kCard);
        current = kNo;
        XApplication::requestFrame();
    }

    void menu(size_t i) {
        if (i >= items.size() || i >= cards.size()) return;
        const Kind k = items[i].kind;
        std::vector<MenuItem> m;
        m.push_back({.label = fbx::xkit::trf("Open {0}", {tr(appName(board::appOf(k)))}), .on_tap = [this, i] { open(i); }});
        m.push_back(MenuItem::sep());
        for (Size s : {Size::Small, Size::Medium, Size::Large}) {
            const std::string word = board::sizeName(s), shown = tr(std::string(1, static_cast<char>(std::toupper(word[0]))) + word.substr(1));
            m.push_back({.label = (items[i].size == s ? ICON_CHECK " " : "    ") + shown,
                         .on_tap = [this, k, s, shown] { board::resize(items, k, s); keep(); show(); XApplication::announce(fbx::xkit::trf("{0} is {1} now", {tr(board::nameOf(k)), shown})); }});
        }
        m.push_back(MenuItem::sep());
        if (i > 0) m.push_back({.label = tr("Move up"), .on_tap = [this, i] { moveTo(i, i - 1); }});
        if (i + 1 < items.size()) m.push_back({.label = tr("Move down"), .on_tap = [this, i] { moveTo(i, i + 1); }});
        m.push_back({.label = tr("Remove widget"), .on_tap = [this, k] {
            board::remove(items, k);
            current = kNo;
            keep();
            show();
            XApplication::announce(fbx::xkit::trf("{0} removed", {tr(board::nameOf(k))}));
        }});
        const auto node = cards[i].grip->lock();
        if (node) {
            const Offset o = node->getAbsoluteOffset();
            Menu::showBelow({o.x_ + cards[i].w - kCardPad - 60, o.y_, 40, 22}, std::move(m));
        }
        XApplication::requestFrame();
    }
    std::string appName(const std::string& id) const {
        const auto it = names.find(id);
        return it == names.end() ? id : it->second;
    }
    void moveTo(size_t from, size_t to) {
        const Kind k = items[from].kind;
        board::move(items, from, to);
        current = to;
        keep();
        show();
        XApplication::announce(fbx::xkit::trf("{0} moved to place {1} of {2}", {tr(board::nameOf(k)), std::to_string(to + 1), std::to_string(items.size())}));
    }

    void released(float x, float y) {
        if (held == kNo) return;
        const size_t from = std::exchange(held, kNo);
        if (!std::exchange(dragging, false)) { open(from); return; }
        size_t to = kNo;
        for (size_t j = 0; j < cards.size(); ++j) {
            const auto node = cards[j].grip->lock();
            if (!node) continue;
            const Offset o = node->getAbsoluteOffset();
            const float cx = o.x_ - kCardPad, cy = o.y_ - kCardPad;
            if (x >= cx && x <= cx + cards[j].w && y >= cy && y <= cy + cards[j].h) { to = j; break; }
        }
        if (to == kNo || to == from || from >= items.size()) { show(); return; }
        moveTo(from, to);
    }

    // ── Keys ────────────────────────────────────────────────────────────────

    bool move(int dx, int dy) {
        if (adding || cards.empty()) return false;
        XApplication::requestFocus(nullptr);     // (one thing's lit: what Tab was on isn't Enter's any more)
        pick(board::step(board::layout(items), current, dx, dy));
        return true;
    }

    // ── Each frame ──────────────────────────────────────────────────────────

    void opened() {
        adding = false;
        current = kNo;
        held = kNo;
        askWeather();
        askCities();
        askEvents();
        askNotes();
        askSystem();
        next_system = Clock::now() + std::chrono::seconds(2);
        if (photo.px.empty() || Clock::now() >= next_photo) { askPhoto(!photo.px.empty()); next_photo = Clock::now() + std::chrono::minutes(5); }
        show();
        // In from the left (frame() moves it on).
        if (!fbx::xkit::reduceMotion()) {
            window->setMargin(window->marginTop(), window->marginRight(), window->marginBottom(), kRest - 24);
            XApplication::requestFrame();
        }
    }

    void frame() {
        const auto now = Clock::now();
        if (window->isVisible() && window->marginLeft() != kRest) {
            const float next = window->marginLeft() + (kRest - window->marginLeft()) * 0.3f;
            window->setMargin(window->marginTop(), window->marginRight(), window->marginBottom(), std::abs(kRest - next) < 0.4f ? kRest : next);
            XApplication::requestFrame();
        } else if (!window->isVisible() && window->marginLeft() != kRest) {
            window->setMargin(window->marginTop(), window->marginRight(), window->marginBottom(), kRest);
        }
        if (now >= next_weather) { next_weather = now + std::chrono::minutes(10); askWeather(); }
        if (!window->isVisible()) {
            if (held != kNo) { held = kNo; dragging = false; }
            return;
        }
        if (now >= next_system) { next_system = now + std::chrono::seconds(2); askSystem(); }
        if (now >= next_photo) { next_photo = now + std::chrono::minutes(5); askPhoto(true); }
        const int minute = minuteNow();
        if (minute != shown_minute) {
            shown_minute = minute;
            time_text->setText(hhmm(minuteNow()));
            if (shown_day != today()) {                 // (left open past midnight: another day's date, and what's on then)
                show();
                askEvents();
            }
            const int64_t t = std::time(nullptr);
            for (const auto& [shown, c] : live.clocks)
                shown->setText(c < 0 ? hhmm(minuteNow()) : there(t, cities[static_cast<size_t>(c)].z.offset(t)));
            XApplication::requestFrame();
        }
    }

    // ── Built once ──────────────────────────────────────────────────────────

    void build() {
        add_button = std::make_shared<ButtonWidget>("", [this] { adding = !adding; current = kNo; show(); });
        add_button->setBackgroundColor(kSoft);
        add_button->setPadding(8);
        auto when = std::make_shared<FlexColumn>(Widgets{time_text, date_text});
        when->setGap(2);
        auto head = std::make_shared<FlexRow>(Widgets{when, grow(), add_button});
        head->setCrossAxisAlignment(CrossAxisAlignment::Center);
        cards_col->setGap(kGap);
        auto scroll = std::make_shared<ScrollViewWidget>(cards_col);
        scroll->setFlexGrow(1);
        window = std::make_shared<FlexColumn>(Widgets{head, scroll});
        window->setGap(14);
        window->setPadding(kPad);
        window->setBackgroundColor(kBoard);
        window->setBorderRadius(radius::card);
        window->setFixedSize(kWidth, 900);
        window->setStackAnchor(StackAnchor::BottomLeft);
        window->setMargin(0, 0, 76, kRest);             // over the taskbar
        window->setAccessibilityLabel(tr("Widgets"));
        window->setVisibility(false);

        auto inside = std::make_shared<FlexRow>(Widgets{button_icon, button_temp});
        inside->setGap(6);
        inside->setCrossAxisAlignment(CrossAxisAlignment::Center);
        button = std::make_shared<ButtonWidget>(inside, [this] { window->setVisibility(!window->isVisible()); XApplication::requestFrame(); });
        button->setPadding(6);
        button->setFixedSize(72, 40);                   // (the icons beside it don't move when the weather comes)
        button->setBackgroundColor(kNone);
        button->setAccessibilityLabel(tr("Widgets"));
        show();
    }
};

}  // namespace

BoardWidgets buildBoard(std::vector<SearchApp> apps) {
    auto b = std::make_shared<Board>();
    const auto have = [b](const std::vector<SearchApp>& now) {
        b->exec.clear();
        b->names.clear();
        for (const auto& a : now) {
            b->exec[a.id] = a.exec;
            b->names[a.id] = a.name;
        }
    };
    have(apps);
    b->build();
    BoardWidgets out;
    out.window = b->window;
    out.button = b->button;
    out.opened = [b] { b->opened(); };
    out.frame = [b] {
        static bool loaded = false;
        if (!loaded && g_shell_xbus) { loaded = true; b->load(); }
        b->frame();
    };
    out.heard = [b](const XBusMessage& m) { b->heard(m); };
    out.apps = have;
    out.move = [b](int dx, int dy) { return b->window->isVisible() && b->move(dx, dy); };
    out.enter = [b] {
        if (!b->window->isVisible() || b->adding || b->current >= b->items.size()) return false;
        b->open(b->current);
        return true;
    };
    out.tabbed = [b] { b->unpick(); };
    out.menu = [b] {
        if (!b->window->isVisible() || b->adding || b->current >= b->items.size()) return false;
        b->menu(b->current);
        return true;
    };
    return out;
}
