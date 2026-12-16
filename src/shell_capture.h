#pragma once
// The part of the screen being chosen to capture, and what's said of a recording.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <format>
#include <string>

namespace fbx::xshell::capture {

// A rectangle drawn with the pointer: anew, moved, or by its sides and corners.
class AreaPick {
public:
    enum : int { kNone = 0, kNew = 1, kLeft = 2, kRight = 4, kTop = 8, kBottom = 16, kWhole = 32 };
    static constexpr float kNear = 10, kLeast = 8;

    float x = 0, y = 0, w = 0, h = 0;

    [[nodiscard]] bool any() const noexcept { return w >= kLeast && h >= kLeast; }
    [[nodiscard]] bool held() const noexcept { return held_ != kNone; }
    void clear() noexcept { x = y = w = h = 0; held_ = kNone; }

    // What's there of it; kNew outside of it.
    [[nodiscard]] int partAt(float px, float py) const noexcept {
        if (!any() || px < x - kNear || px > x + w + kNear || py < y - kNear || py > y + h + kNear) return kNew;
        int part = 0;
        if (std::abs(px - x) <= kNear) part |= kLeft; else if (std::abs(px - x - w) <= kNear) part |= kRight;
        if (std::abs(py - y) <= kNear) part |= kTop; else if (std::abs(py - y - h) <= kNear) part |= kBottom;
        return part ? part : kWhole;
    }
    void press(float px, float py) noexcept {
        held_ = partAt(px, py);
        from_x_ = px; from_y_ = py;
        was_x_ = x; was_y_ = y; was_w_ = w; was_h_ = h;
        if (held_ == kNew) { x = px; y = py; w = h = 0; }
    }
    // On a screen `sw` × `sh`.
    void move(float px, float py, float sw, float sh) noexcept {
        if (held_ == kNone) return;
        px = std::clamp(px, 0.0f, sw);
        py = std::clamp(py, 0.0f, sh);
        if (held_ == kWhole) {
            x = std::clamp(was_x_ + px - from_x_, 0.0f, std::max(0.0f, sw - w));
            y = std::clamp(was_y_ + py - from_y_, 0.0f, std::max(0.0f, sh - h));
            return;
        }
        float l = was_x_, r = was_x_ + was_w_, t = was_y_, b = was_y_ + was_h_;
        if (held_ == kNew) { l = from_x_; r = px; t = from_y_; b = py; }
        else {
            if (held_ & kLeft) l = std::clamp(l + px - from_x_, 0.0f, sw);
            if (held_ & kRight) r = std::clamp(r + px - from_x_, 0.0f, sw);
            if (held_ & kTop) t = std::clamp(t + py - from_y_, 0.0f, sh);
            if (held_ & kBottom) b = std::clamp(b + py - from_y_, 0.0f, sh);
        }
        x = std::min(l, r); w = std::abs(r - l);                // (a side pulled past the other turns it over)
        y = std::min(t, b); h = std::abs(b - t);
    }
    // A press without a drag isn't an area: the one before stays.
    void release() noexcept {
        if (held_ != kNone && !any()) { x = was_x_; y = was_y_; w = was_w_; h = was_h_; }
        held_ = kNone;
    }

private:
    int held_ = kNone;
    float from_x_ = 0, from_y_ = 0, was_x_ = 0, was_y_ = 0, was_w_ = 0, was_h_ = 0;
};

inline std::string lasted(uint32_t s) {
    return s >= 3600 ? std::format("{}:{:02}:{:02}", s / 3600, s / 60 % 60, s % 60) : std::format("{}:{:02}", s / 60, s % 60);
}

}  // namespace fbx::xshell::capture
