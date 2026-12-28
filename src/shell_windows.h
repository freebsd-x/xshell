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
                        text(r.app_, sizeof(r.app_)), text(r.title_, sizeof(r.title_)), r.snap_group_, r.snap_layout_, r.snap_zone_});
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
};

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
        for (const Win& w : opened) if (keyOf(w) == k) g.windows.push_back(w);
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

// What Super and its number do: as a click, but with several windows it goes to the one used
// last, and pressed again through them, as they were opened. `windows`: as for groups().
struct ByKey { Does does; uint32_t id; };
inline ByKey byKey(const Group& g, const std::vector<Win>& windows) {
    const Does d = click(g);
    if (d == Does::Open) return {d, 0};
    if (d != Does::Choose) return {d, g.windows[0].id};
    const auto last = std::find_if(windows.begin(), windows.end(), [&](const Win& w) { return keyOf(w) == g.key; });
    if (last == windows.end()) return {Does::Raise, g.windows[0].id};
    if (!g.front) return {Does::Raise, last->id};
    const auto at = std::find_if(g.windows.begin(), g.windows.end(), [&](const Win& w) { return w.id == last->id; });
    return {Does::Raise, at == g.windows.end() || at + 1 == g.windows.end() ? g.windows[0].id : (at + 1)->id};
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
