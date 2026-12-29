#pragma once
// What the search window finds, and what comes first. No windows in here, so it's tested
// by itself (tests/find_test.cc).

#include "shared/settings_index.h"
#include "xshell/shell_sandbox.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace find {

// What's opened often goes before what isn't, if both fit about as well.
inline int oftenOpened(uint32_t times) { return std::min(14, static_cast<int>(4 * std::log2(1.0 + times))); }

// ── The files of the home folder ────────────────────────────────────────────
// Their names, read once and kept (in memory alone). The nearest come first, so what's
// left out of a very full home is what lies deepest.
class FileIndex {
public:
    struct Found { std::string path; bool folder = false; int score = 0; };

    void read(const std::string& root, int deepest, size_t most) {
        root_ = root;
        names_.clear();
        low_.clear();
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
                const std::string low = folded(e.name);        // (never longer than the name)
                all_.push_back({dir, static_cast<uint32_t>(names_.size()), static_cast<uint32_t>(low_.size()),
                                static_cast<uint8_t>(e.name.size()), static_cast<uint8_t>(low.size()), depth, e.is_dir});
                names_ += e.name;
                low_ += low;
            }
        }
    }
    [[nodiscard]] size_t size() const noexcept { return all_.size(); }

    [[nodiscard]] std::vector<Found> find(std::string_view typed, size_t most) const {
        struct Hit { int score; uint32_t at; };
        std::vector<Hit> hits;
        const std::string want = folded(typed);
        for (uint32_t i = 0; i < all_.size(); ++i) {
            const E& e = all_[i];
            const int m = match(want, std::string_view(low_).substr(e.low_at, e.low_size));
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
    struct E { uint32_t dir, at, low_at; uint8_t size, low_size, depth; bool folder; };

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
