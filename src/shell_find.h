#pragma once
// What the search window finds, and what comes first. No windows in here, so it's tested
// by itself (tests/find_test.cc).

#include "xshell/shell_sandbox.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace find {

// Small letters (A–Z; Korean and the rest have none, or stay as they are).
inline std::string folded(std::string_view s) {
    std::string out(s);
    for (char& c : out) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return out;
}
inline bool inWord(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || static_cast<unsigned char>(c) >= 0x80; }

// How well `name` is what was typed: 0 (not at all) to 100 (it's the very name). Both folded.
inline int match(std::string_view typed, std::string_view name) {
    while (!typed.empty() && typed.front() == ' ') typed.remove_prefix(1);
    while (!typed.empty() && typed.back() == ' ') typed.remove_suffix(1);
    if (typed.empty() || name.empty()) return 0;
    if (typed == name) return 100;
    if (name.starts_with(typed)) return 90;
    // Where its words begin ("red" in "holiday_red.png").
    const auto begins = [name](size_t i) { return inWord(name[i]) && (i == 0 || !inWord(name[i - 1])); };
    for (size_t at = name.find(typed); at != name.npos; at = name.find(typed, at + 1)) if (begins(at)) return 75;
    // Its first letters: "te" for "text editor".
    if (typed.size() > 1 && typed.find(' ') == typed.npos) {
        std::string first;
        for (size_t i = 0; i < name.size(); ++i) if (begins(i)) first += name[i];
        if (first.starts_with(typed)) return 65;
    }
    if (name.find(typed) != name.npos) return 50;
    // All the words typed, in any order.
    if (typed.find(' ') == typed.npos) return 0;
    while (!typed.empty()) {
        const size_t sp = std::min(typed.find(' '), typed.size());
        if (sp && name.find(typed.substr(0, sp)) == name.npos) return 0;
        typed.remove_prefix(std::min(sp + 1, typed.size()));
    }
    return 40;
}

// What's opened often goes before what isn't, if both fit about as well.
inline int oftenOpened(uint32_t times) { return std::min(14, static_cast<int>(4 * std::log2(1.0 + times))); }

// ── The settings ────────────────────────────────────────────────────────────
// `app`, and the section of it (what it's opened with).
struct Setting { const char* words; const char* label; const char* app; const char* section; };
inline constexpr Setting kSettings[] = {
    {"dark light theme appearance accent color colour", "Appearance", "com.freebsdx.settings", "appearance"},
    {"accessibility contrast magnifier zoom cursor text size sticky slow bounce keys motion screen reader", "Accessibility", "com.freebsdx.settings", "accessibility"},
    {"wallpaper background picture", "Wallpaper", "com.freebsdx.settings", "wallpaper"},
    {"display screen brightness backlight scale resolution hidpi hdr vrr night shift", "Display", "com.freebsdx.settings", "display"},
    {"sound volume audio mute speaker output microphone", "Sound", "com.freebsdx.settings", "sound"},
    {"network wifi wi-fi wireless ethernet internet", "Network", "com.freebsdx.settings", "network"},
    {"vpn", "VPN", "com.freebsdx.settings", "vpn"},
    {"bluetooth", "Bluetooth", "com.freebsdx.settings", "bluetooth"},
    {"power battery sleep lid button", "Power", "com.freebsdx.settings", "power"},
    {"power profile performance saver cpu speed", "Power Profiles", "com.freebsdx.settings", "profiles"},
    {"seat", "Seats", "com.freebsdx.settings", "seats"},
    {"lock screen timeout password", "Lock Screen", "com.freebsdx.settings", "lock"},
    {"remote desktop vnc", "Remote Desktop", "com.freebsdx.settings", "remote"},
    {"system update folders reset about version", "System", "com.freebsdx.settings", "system"},
    {"developer access screenshot capture", "Developer Access", "com.freebsdx.settings", "developer"},
    {"fonts typeface", "Fonts", "com.freebsdx.fontmanager", ""},
    {"storage disk zfs snapshots space usb drive", "Disks & Storage", "com.freebsdx.diskmanager", ""},
    {"install remove apps packages software updates", "Installed Apps", "com.freebsdx.appmanager", ""},
};
// The label counts more than the other words it's found by.
inline int match(std::string_view typed, const Setting& s) {
    const int by_label = match(typed, folded(s.label)), by_word = typed.size() > 1 ? match(typed, std::string_view(s.words)) : 0;
    return std::max(by_label, by_word >= 75 ? 70 : by_word == 40 ? 40 : 0);
}

// ── The files of the home folder ────────────────────────────────────────────
// Their names, read once and kept (in memory alone). The nearest come first, so what's
// left out of a very full home is what lies deepest.
class FileIndex {
public:
    struct Found { std::string path; bool folder = false; int score = 0; };

    void read(const std::string& root, int deepest, size_t most) {
        root_ = root;
        names_.clear();
        all_.clear();
        std::vector<fbx::xshell::sandbox::Entry> in;
        // (kTop: the root itself; then, one after the other, each folder found.)
        for (size_t i = 0; i <= all_.size() && all_.size() < most; ++i) {
            const uint32_t dir = i == 0 ? kTop : static_cast<uint32_t>(i - 1);
            if (dir != kTop && (!all_[dir].folder || all_[dir].depth >= deepest)) continue;
            in.clear();
            if (!fbx::xshell::sandbox::list(dir == kTop ? root_ : pathOf(dir), in)) continue;
            for (const auto& e : in) {
                // Not what's hidden, and not through links (they may go round).
                if (e.name.empty() || e.name[0] == '.' || e.name.size() > 255 || (e.is_link && e.is_dir) || all_.size() >= most) continue;
                const uint8_t depth = dir == kTop ? 1 : static_cast<uint8_t>(all_[dir].depth + 1);
                all_.push_back({dir, static_cast<uint32_t>(names_.size()), static_cast<uint8_t>(e.name.size()), depth, e.is_dir});
                names_ += e.name;
            }
        }
        low_ = folded(names_);
    }
    [[nodiscard]] size_t size() const noexcept { return all_.size(); }

    [[nodiscard]] std::vector<Found> find(std::string_view typed, size_t most) const {
        struct Hit { int score; uint32_t at; };
        std::vector<Hit> hits;
        const std::string want = folded(typed);
        for (uint32_t i = 0; i < all_.size(); ++i) {
            const E& e = all_[i];
            const int m = match(want, std::string_view(low_).substr(e.at, e.size));
            // Nearer is likelier; a folder a little less so than a file.
            if (m) hits.push_back({m * 4 - std::min<int>(e.depth, 12) * 3 - e.folder, i});
        }
        most = std::min(most, hits.size());
        std::partial_sort(hits.begin(), hits.begin() + static_cast<std::ptrdiff_t>(most), hits.end(),
                          [](const Hit& a, const Hit& b) { return a.score != b.score ? a.score > b.score : a.at < b.at; });
        std::vector<Found> out;
        for (size_t i = 0; i < most; ++i) out.push_back({pathOf(hits[i].at), all_[hits[i].at].folder, hits[i].score});
        return out;
    }

private:
    static constexpr uint32_t kTop = 0xFFFFFFFFu;
    struct E { uint32_t dir, at; uint8_t size, depth; bool folder; };

    [[nodiscard]] std::string pathOf(uint32_t i) const {
        std::vector<uint32_t> up;
        for (; i != kTop; i = all_[i].dir) up.push_back(i);
        std::string p = root_;
        for (auto it = up.rbegin(); it != up.rend(); ++it) {
            p += '/';
            p.append(names_, all_[*it].at, all_[*it].size);
        }
        return p;
    }

    std::string root_, names_, low_;
    std::vector<E> all_;
};

}  // namespace find
