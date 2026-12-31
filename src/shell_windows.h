#pragma once
// The taskbar's and Alt+Tab's windows, without a widget: which icon a window goes under,
// in what order, and what a click does. Header-only, unit-tested.
#include "shared/protocol.h"
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

namespace fbx::xshell::bar {

struct Win {
    uint32_t window = 0;             // the same as long as it's open: its place goes by this
    uint32_t id = 0;                 // the surface it shows now: what's raised, closed, pictured
    bool minimized = false;
    float w = 1, h = 1;
    std::string app, title;
    uint32_t group = 0;              // snapped with others (#38): the taskbar shows them as one
    uint8_t layout = 0, zone = 0;
    uint8_t desk = 0;                // the workspace it's on
    uint8_t screen = 0;              // the screen it's on, 0 the main one
    uint16_t badge = 0;              // how many things wait in it, as its app said
    bool operator==(const Win&) const = default;
};

// The rows of a list as they come; the list, once it's all there.
class Rows {
public:
    std::optional<std::vector<Win>> take(const shared::WindowRow& r) {
        if (r.count_ == 0) { got_.clear(); list_ = r.list_; return std::vector<Win>{}; }
        if (r.index_ == 0) { got_.clear(); list_ = r.list_; }
        if (r.list_ != list_ || r.index_ != got_.size()) return std::nullopt;       // (the next list will do)
        const auto text = [](const char* s, size_t most) { return std::string(s, ::strnlen(s, most)); };
        got_.push_back({r.window_, r.surface_id_, r.minimized_ != 0, static_cast<float>(std::max<uint16_t>(1, r.w_)), static_cast<float>(std::max<uint16_t>(1, r.h_)),
                        text(r.app_, sizeof(r.app_)), text(r.title_, sizeof(r.title_)), r.snap_group_, r.snap_layout_, r.snap_zone_, r.desk_, r.screen_, r.badge_});
        if (got_.size() < r.count_) return std::nullopt;
        return std::move(got_);
    }
private:
    std::vector<Win> got_;
    uint32_t list_ = 0;
};

// Whose it is, by its title, where the desktop doesn't know ("News - Chromium").
inline std::string programIn(const std::string& title) {
    size_t at = std::string::npos, skip = 0;
    for (const std::string_view sign : {" - ", " — ", " – "})
        if (const size_t p = title.rfind(sign); p != std::string::npos && (at == std::string::npos || p > at)) { at = p; skip = sign.size(); }
    std::string s = at == std::string::npos ? title : title.substr(at + skip);
    return s.empty() ? "Window" : s;
}
inline std::string keyOf(const Win& w) { return w.app.empty() ? "~" + programIn(w.title) : w.app; }

struct Group {
    std::string key;
    bool pinned = false;
    std::vector<Win> windows;        // the one opened first, first
    bool front = false;              // one of them is the one in use
    unsigned badge = 0;              // how many things wait in them, together
};

// As the icon says it: nothing for none, "99+" beyond that.
inline std::string badgeText(unsigned n) { return n == 0 ? "" : n > 99 ? "99+" : std::to_string(n); }

// `order`: every icon there is, as the user has them; those that came are put at its end,
// those neither open nor pinned go. `windows`: the one used last first.
inline std::vector<Group> groups(std::vector<std::string>& order, const std::vector<std::string>& pinned, const std::vector<Win>& windows) {
    const auto has = [](const std::vector<std::string>& in, const std::string& k) { return std::find(in.begin(), in.end(), k) != in.end(); };
    std::vector<Win> opened = windows;
    std::sort(opened.begin(), opened.end(), [](const Win& a, const Win& b) { return a.window < b.window; });
    std::erase_if(order, [&](const std::string& k) { return !has(pinned, k) && std::none_of(windows.begin(), windows.end(), [&](const Win& w) { return keyOf(w) == k; }); });
    for (const auto& k : pinned) if (!has(order, k)) order.push_back(k);
    for (const Win& w : opened) if (const auto k = keyOf(w); !has(order, k)) order.push_back(k);
    std::vector<Group> out;
    for (const auto& k : order) {
        Group g{k, has(pinned, k), {}, false};
        for (const Win& w : opened) if (keyOf(w) == k) { g.windows.push_back(w); g.badge += w.badge; }
        g.front = !windows.empty() && !windows.front().minimized && keyOf(windows.front()) == k;
        out.push_back(std::move(g));
    }
    return out;
}

enum class Does { Open, Raise, Minimize, Choose };
// What a click on its icon does.
inline Does click(const Group& g) {
    if (g.windows.empty()) return Does::Open;
    if (g.windows.size() > 1) return Does::Choose;
    return g.front ? Does::Minimize : Does::Raise;
}

// The workspaces the taskbar has numbers for: those with windows, and the one in view (`now`).
// None while that's the first alone.
inline std::vector<uint8_t> desks(const std::vector<Win>& windows, uint8_t now) {
    std::vector<uint8_t> out{now};
    for (const Win& w : windows) if (std::find(out.begin(), out.end(), w.desk) == out.end()) out.push_back(w.desk);
    std::sort(out.begin(), out.end());
    if (out.size() == 1 && out[0] == 0) out.clear();
    return out;
}
// The windows on one of them.
inline std::vector<Win> onDesk(const std::vector<Win>& windows, uint8_t desk) {
    std::vector<Win> out;
    for (const Win& w : windows) if (w.desk == desk) out.push_back(w);
    return out;
}

// The second screen's taskbar: the windows on that screen, of the workspace in view, in
// the order they were opened (they don't move about as they're used). `front`: the one in
// use is among them, at that place.
struct OnScreen { std::vector<Win> windows; size_t front = SIZE_MAX; };
inline OnScreen onScreen(const std::vector<Win>& used_last_first, uint8_t screen, uint8_t desk) {
    OnScreen o;
    for (const Win& w : used_last_first) if (w.screen == screen && w.desk == desk) o.windows.push_back(w);
    std::ranges::sort(o.windows, {}, &Win::window);
    const auto in_use = std::ranges::find_if(used_last_first, [&](const Win& w) { return w.desk == desk; });
    if (in_use != used_last_first.end() && !in_use->minimized && in_use->screen == screen)
        for (size_t i = 0; i < o.windows.size(); ++i) if (o.windows[i].window == in_use->window) o.front = i;
    return o;
}

// The key at `from` dragged to where the one at `to` is.
inline void moveTo(std::vector<std::string>& order, size_t from, size_t to) {
    if (from >= order.size() || to >= order.size() || from == to) return;
    auto k = std::move(order[from]);
    order.erase(order.begin() + static_cast<std::ptrdiff_t>(from));
    order.insert(order.begin() + static_cast<std::ptrdiff_t>(to), std::move(k));
}

// The pinned ones, in pieces that each fit in one setting.
inline std::vector<std::string> inPieces(const std::vector<std::string>& ids, size_t most) {
    std::vector<std::string> out;
    for (const auto& id : ids) {
        if (id.empty() || id.size() > most || id.find(',') != std::string::npos) continue;
        if (out.empty() || out.back().size() + 1 + id.size() > most) out.push_back(id);
        else out.back() += "," + id;
    }
    return out;
}
inline void addPiece(std::vector<std::string>& ids, const std::string& piece) {
    for (size_t at = 0; at < piece.size();) {
        const size_t comma = std::min(piece.find(',', at), piece.size());
        std::string id = piece.substr(at, comma - at);
        if (!id.empty() && std::find(ids.begin(), ids.end(), id) == ids.end()) ids.push_back(std::move(id));
        at = comma + 1;
    }
}

struct Shape { float w, h; };
// A picture of a window this large, in a frame that large.
inline Shape pictureOf(const Win& w, float most_w, float most_h) {
    const float by = std::min({most_w / w.w, most_h / w.h, 1.0f});
    return {std::max(24.0f, w.w * by), std::max(24.0f, w.h * by)};
}

}  // namespace fbx::xshell::bar
