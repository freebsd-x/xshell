#pragma once

// The widgets board (#40): which widgets, in which order and size, and how they're laid
// out in its two columns; the words a screen reader says for them; the small sums they
// show. No window in here, so it can be tested by itself (shell_widgets.cc shows it).

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace board {

enum class Kind : uint8_t { Weather, Calendar, Clock, Notes, Photos, Music, System };
inline constexpr Kind kAll[] = {Kind::Weather, Kind::Calendar, Kind::Clock, Kind::Notes, Kind::Photos, Kind::Music, Kind::System};

inline const char* nameOf(Kind k) {
    switch (k) {
        case Kind::Weather:  return "Weather";
        case Kind::Calendar: return "Calendar";
        case Kind::Clock:    return "Clock";
        case Kind::Notes:    return "Notes";
        case Kind::Photos:   return "Photos";
        case Kind::Music:    return "Now playing";
        case Kind::System:   return "System";
    }
    return "";
}
inline const char* keyOf(Kind k) {
    switch (k) {
        case Kind::Weather:  return "weather";
        case Kind::Calendar: return "calendar";
        case Kind::Clock:    return "clock";
        case Kind::Notes:    return "notes";
        case Kind::Photos:   return "photos";
        case Kind::Music:    return "music";
        case Kind::System:   return "system";
    }
    return "";
}
// The app a click on it opens.
inline const char* appOf(Kind k) {
    switch (k) {
        case Kind::Weather:  return "com.freebsdx.weather";
        case Kind::Calendar: return "com.freebsdx.calendar";
        case Kind::Clock:    return "com.freebsdx.clock";
        case Kind::Notes:    return "com.freebsdx.notes";
        case Kind::Photos:   return "com.freebsdx.imageviewer";
        case Kind::Music:    return "com.freebsdx.musicplayer";
        case Kind::System:   return "com.freebsdx.taskmanager";
    }
    return "";
}

// Small: half the board's width; medium: all of it; large: all of it, twice as tall.
enum class Size : uint8_t { Small, Medium, Large };
inline const char* sizeName(Size s) { return s == Size::Small ? "small" : s == Size::Large ? "large" : "medium"; }

struct Item {
    Kind kind;
    Size size = Size::Medium;
    bool operator==(const Item&) const = default;
};

inline std::vector<Item> defaults() {
    return {{Kind::Weather, Size::Medium}, {Kind::Calendar, Size::Medium}, {Kind::Clock, Size::Small},
            {Kind::System, Size::Small}, {Kind::Photos, Size::Large}, {Kind::Notes, Size::Medium}, {Kind::Music, Size::Medium}};
}

// As kept ("weather:m,clock:s"): "" is the first time (the defaults); "-" is none at all.
// What isn't one, or comes twice, is left out.
inline std::vector<Item> parse(const std::string& text) {
    if (text.empty()) return defaults();
    std::vector<Item> out;
    for (size_t at = 0; at < text.size();) {
        const size_t end = std::min(text.find(',', at), text.size());
        const std::string part = text.substr(at, end - at);
        at = end + 1;
        const size_t colon = part.find(':');
        const std::string key = part.substr(0, colon), size = colon == std::string::npos ? "m" : part.substr(colon + 1);
        for (Kind k : kAll) {
            if (key != keyOf(k)) continue;
            if (std::any_of(out.begin(), out.end(), [k](const Item& i) { return i.kind == k; })) break;
            out.push_back({k, size == "s" ? Size::Small : size == "l" ? Size::Large : Size::Medium});
            break;
        }
    }
    return out;
}
inline std::string text(const std::vector<Item>& items) {
    if (items.empty()) return "-";
    std::string out;
    for (const Item& i : items)
        out += std::string(out.empty() ? "" : ",") + keyOf(i.kind) + ":" + (i.size == Size::Small ? "s" : i.size == Size::Large ? "l" : "m");
    return out;
}

inline bool has(const std::vector<Item>& items, Kind k) {
    return std::any_of(items.begin(), items.end(), [k](const Item& i) { return i.kind == k; });
}
inline void add(std::vector<Item>& items, Kind k) { if (!has(items, k)) items.push_back({k, Size::Medium}); }
inline void remove(std::vector<Item>& items, Kind k) { std::erase_if(items, [k](const Item& i) { return i.kind == k; }); }
inline void resize(std::vector<Item>& items, Kind k, Size s) { for (Item& i : items) if (i.kind == k) i.size = s; }
// The one at `from` goes to `to` (the others move up or down one).
inline void move(std::vector<Item>& items, size_t from, size_t to) {
    if (from >= items.size() || to >= items.size() || from == to) return;
    const Item it = items[from];
    items.erase(items.begin() + static_cast<long>(from));
    items.insert(items.begin() + static_cast<long>(to), it);
}

// Where each goes, in rows of the board's two columns: a small one beside the next small
// one if that follows; the rest across. Rows are units (a large one takes two).
struct Spot { int col = 0, row = 0, cols = 2, rows = 1; bool operator==(const Spot&) const = default; };
inline std::vector<Spot> layout(const std::vector<Item>& items) {
    std::vector<Spot> out;
    int row = 0;
    bool half = false;                              // a small one is in the left column of `row`
    for (const Item& i : items) {
        if (i.size == Size::Small) {
            if (half) { out.push_back({1, row, 1, 1}); half = false; ++row; }
            else { out.push_back({0, row, 1, 1}); half = true; }
            continue;
        }
        if (half) { half = false; ++row; }
        const int rows = i.size == Size::Large ? 2 : 1;
        out.push_back({0, row, 2, rows});
        row += rows;
    }
    return out;
}

// With the arrow keys: from the one at `from`, the nearest the way (dx, dy) points; `from`
// itself if there's none that way.
inline size_t step(const std::vector<Spot>& spots, size_t from, int dx, int dy) {
    if (from >= spots.size()) return spots.empty() ? from : 0;
    const auto cx = [](const Spot& s) { return s.col + s.cols / 2.0; };
    const auto cy = [](const Spot& s) { return s.row + s.rows / 2.0; };
    const Spot& a = spots[from];
    size_t best = from;
    double best_score = 0;
    for (size_t j = 0; j < spots.size(); ++j) {
        if (j == from) continue;
        const Spot& b = spots[j];
        const double along = dx ? (cx(b) - cx(a)) * dx : (cy(b) - cy(a)) * dy;
        if (along <= 0.01) continue;
        const double across = dx ? std::abs(cy(b) - cy(a)) : std::abs(cx(b) - cx(a));
        const double score = across * 1000 + along;
        if (best == from || score < best_score) { best = j; best_score = score; }
    }
    return best;
}

// ── What they show ──────────────────────────────────────────────────────────

inline std::string degrees(int c, int f, bool fahrenheit) { return std::to_string(fahrenheit ? f : c) + "°"; }

// "Weather, 12 degrees, cloudy"
inline std::string weatherSays(int c, int f, bool fahrenheit, const std::string& condition) {
    std::string s = "Weather, " + std::to_string(fahrenheit ? f : c) + " degrees";
    if (!condition.empty()) {
        std::string lower = condition;
        for (char& ch : lower) ch = static_cast<char>(ch >= 'A' && ch <= 'Z' ? ch + 32 : ch);
        s += ", " + lower;
    }
    return s;
}

// Of two readings, how much of the time was busy, in percent (0 to 100).
inline int percent(uint64_t busy0, uint64_t all0, uint64_t busy1, uint64_t all1) {
    if (all1 <= all0 || busy1 < busy0) return 0;
    const double p = 100.0 * static_cast<double>(busy1 - busy0) / static_cast<double>(all1 - all0);
    return static_cast<int>(std::clamp(p + 0.5, 0.0, 100.0));
}
inline int share(uint64_t used, uint64_t all) {
    if (all == 0) return 0;
    return static_cast<int>(std::min<uint64_t>(100, (used * 100 + all / 2) / all));
}
// "System, processor 12 percent, memory 40 percent, disk 71 percent, battery 80 percent"
inline std::string systemSays(int cpu, int mem, int disk, int battery) {
    std::string s = "System, processor " + std::to_string(cpu) + " percent, memory " + std::to_string(mem) +
                    " percent, disk " + std::to_string(disk) + " percent";
    if (battery >= 0) s += ", battery " + std::to_string(battery) + " percent";
    return s;
}

// "Asia/Seoul" → "Seoul"; "America/Argentina/Buenos_Aires" → "Buenos Aires".
inline std::string cityOf(const std::string& zone) {
    std::string s = zone.substr(zone.rfind('/') == std::string::npos ? 0 : zone.rfind('/') + 1);
    std::replace(s.begin(), s.end(), '_', ' ');
    return s;
}
// The time there, "21:05" (or "9:05 PM"), at `utc` seconds with the zone `offset` seconds ahead.
inline std::string clockAt(int64_t utc, int offset, bool hour12) {
    int64_t m = (utc + offset) / 60 % 1440;
    if (m < 0) m += 1440;
    const int h = static_cast<int>(m / 60), min = static_cast<int>(m % 60);
    char b[16];
    if (hour12) std::snprintf(b, sizeof(b), "%d:%02d %s", h % 12 == 0 ? 12 : h % 12, min, h < 12 ? "AM" : "PM");
    else std::snprintf(b, sizeof(b), "%02d:%02d", h, min);
    return b;
}
// "Today", "Tomorrow", "Yesterday", or as many days ahead or behind as it is there.
inline std::string dayThere(int64_t utc, int offset, int here) {
    const auto day = [](int64_t s) { return s >= 0 ? s / 86400 : (s - 86399) / 86400; };
    const int64_t d = day(utc + offset) - day(utc + here);
    return d == 0 ? "Today" : d == 1 ? "Tomorrow" : d == -1 ? "Yesterday" : (d > 0 ? "+" : "") + std::to_string(d) + " days";
}

// The next of the day's events: those not over yet (all day ones too), by when they start.
struct Event {
    int day = 0, start = 0, end = 0;               // days since 1970; minutes into the day
    bool all_day = false;
    std::string title;
};
inline std::vector<Event> upcoming(std::vector<Event> events, int today, int minute_now, size_t most) {
    std::erase_if(events, [&](const Event& e) {
        if (e.day < today) return true;
        if (e.day > today || e.all_day) return false;
        const int end = e.end > e.start ? e.end : 1440;          // (one going past midnight)
        return end <= minute_now;
    });
    std::stable_sort(events.begin(), events.end(), [](const Event& a, const Event& b) {
        if (a.day != b.day) return a.day < b.day;
        if (a.all_day != b.all_day) return a.all_day;
        return a.start < b.start;
    });
    if (events.size() > most) events.resize(most);
    return events;
}

}  // namespace board
