// The taskbar following the theme, the Start button's place, and a panel's slide up
// as it opens (moved out of main.cc as they were; slideUp inline, not static, so its
// margins are one table for every file).
#pragma once
#include "shell_panels.h"
#include "xkit/application.h"
#include "xkit/translator.h"
#include <cmath>
#include <unordered_map>

namespace taskbar_theme {

// A widget's design (dark-theme) colours, and what this last set them to: a
// colour that no longer matches was changed by the shell itself (a battery
// label turning red), so it becomes the new design colour.
struct Design {
    Color text{}, text_set{}; bool has_text = false, text_applied = false;
    Color bg{},   bg_set{};   bool has_bg = false,   bg_applied = false;
};
inline bool same(const Color& a, const Color& b) {
    return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
}
using DesignMap = std::map<std::weak_ptr<Widget>, Design, std::owner_less<std::weak_ptr<Widget>>>;

inline bool neutral(const Color& c) {
    return std::abs(c.r - c.g) < 0.08f && std::abs(c.g - c.b) < 0.08f;
}
// Dark-theme design colour → the light theme's: neutrals mirror (white → near
// black, light grey → dark grey, near-black fill → near-white); others stay.
inline Color forTheme(const Color& c, bool dark) {
    if (dark || !neutral(c)) return c;
    auto m = [](float v) { return std::clamp(1.04f - v, 0.0f, 1.0f); };
    return {m(c.r), m(c.g), m(c.b), c.a};
}

inline void apply(const std::shared_ptr<Widget>& w, bool dark, DesignMap& design) {
    if (!w) return;
    auto it = design.find(w);
    if (it == design.end()) {
        Design d;
        if (auto t = std::dynamic_pointer_cast<TextWidget>(w)) {
            d.has_text = true;
            d.text = t->hasColor() ? t->color() : shellTheme().text;
        }
        if (w->hasBackground()) { d.has_bg = true; d.bg = w->backgroundColor(); }
        it = design.emplace(w, d).first;
    }
    Design& d = it->second;
    if (d.has_text) {
        auto t = std::static_pointer_cast<TextWidget>(w);
        if (d.text_applied && !same(t->color(), d.text_set)) d.text = t->color();
        d.text_set = forTheme(d.text, dark);
        d.text_applied = true;
        t->setColor(d.text_set);
    }
    if (!d.has_bg && w->hasBackground()) { d.has_bg = true; d.bg = w->backgroundColor(); }
    if (d.has_bg) {
        if (d.bg_applied && !same(w->backgroundColor(), d.bg_set)) d.bg = w->backgroundColor();
        d.bg_set = forTheme(d.bg, dark);
        d.bg_applied = true;
        w->setBackgroundColor(d.bg_set);
    }

    if (auto row = std::dynamic_pointer_cast<FlexRow>(w))
        for (const auto& c : row->children()) apply(c, dark, design);
    else if (auto col = std::dynamic_pointer_cast<FlexColumn>(w))
        for (const auto& c : col->children()) apply(c, dark, design);
    else if (auto btn = std::dynamic_pointer_cast<ButtonWidget>(w))
        apply(btn->child(), dark, design);
    else if (auto tip = std::dynamic_pointer_cast<TooltipWidget>(w))
        apply(tip->child(), dark, design);
}

// A taskbar button with its name shown on hovering it (after half a second);
// `from`, if given, works the words out then (the battery's charge, the date).
// `says` is the English: shown in the desktop's language.
inline std::shared_ptr<TooltipWidget> tip(std::shared_ptr<Widget> w, const std::string& says,
                                          std::function<std::string()> from = nullptr) {
    auto t = std::make_shared<TooltipWidget>(std::move(w), fbx::xkit::tr(says));
    if (from) t->setTextFrom(std::move(from));
    return t;
}

inline void prune(DesignMap& design) {   // rebuilt items leave expired entries
    if (design.size() < 512) return;
    for (auto it = design.begin(); it != design.end();)
        it = it->first.expired() ? design.erase(it) : std::next(it);
}

// The FreeBSD-X logo on the Apps button: the X alone (two round-capped strokes, the
// geometry of Branding/logo_x.svg), anti-aliased, in v (white on the dark bar, near
// black on the light one), like the bar's other icons. It used to sit on a solid
// blue square, which kept the old accent whatever the theme's. So that the bare X
// doesn't read as a close button, the button behind it lights like an app icon's
// under the pointer and takes the accent while the start menu is open
// (startLit).
inline std::shared_ptr<ImageWidget> logo(uint8_t v) {
    constexpr int N = 48;
    constexpr float a = N * 0.30f, b = N * 0.70f, half = N * 0.06f;   // the X
    std::vector<uint8_t> px(N * N * 4, 0);
    auto segDist = [](float x, float y, float x0, float y0, float x1, float y1) {
        float dx = x1 - x0, dy = y1 - y0;
        float t = std::clamp(((x - x0) * dx + (y - y0) * dy) / (dx * dx + dy * dy), 0.0f, 1.0f);
        float ex = x - (x0 + t * dx), ey = y - (y0 + t * dy);
        return std::sqrt(ex * ex + ey * ey);
    };
    for (int y = 0; y < N; ++y)
        for (int x = 0; x < N; ++x) {
            float fx = x + 0.5f, fy = y + 0.5f;
            float d = std::min(segDist(fx, fy, a, a, b, b), segDist(fx, fy, b, a, a, b));
            float x_cov = std::clamp(half + 0.5f - d, 0.0f, 1.0f);
            uint8_t* p = &px[(y * N + x) * 4];
            p[0] = p[1] = p[2] = v;
            p[3] = static_cast<uint8_t>(x_cov * 255.0f + 0.5f);
        }
    auto img = std::make_shared<ImageWidget>(std::move(px), N, N);
    img->setFixedSize(28, 28);
    return img;
}

// The start button's fill: the accent's tint while the menu is open, an app icon's
// hover wash under the pointer (shell_taskbar.cc's `lit`), else none.
enum class StartLit { None, Hover, Open };
inline StartLit startLit(bool menu_open, bool hovered) noexcept {
    return menu_open ? StartLit::Open : hovered ? StartLit::Hover : StartLit::None;
}

// Wraps a widget and keeps its render node, to ask where it is on screen.
class PlaceWidget : public Widget {
public:
    explicit PlaceWidget(std::shared_ptr<Widget> child) : child(std::move(child)) {}
    [[nodiscard]] std::shared_ptr<Element> createElement() noexcept override;
    // The pointer is over it.
    [[nodiscard]] bool under(float x, float y) const noexcept {
        const auto n = node->lock();
        if (!n) return false;
        const Offset o = n->getAbsoluteOffset();
        const ::fbx::xkit::Size s = n->getSize();
        return x >= o.x_ && y >= o.y_ && x < o.x_ + s.width_ && y < o.y_ + s.height_;
    }
    std::shared_ptr<Widget> child;
    std::shared_ptr<std::weak_ptr<RenderNode>> node = std::make_shared<std::weak_ptr<RenderNode>>();
};
class PlaceElement : public Element {
public:
    explicit PlaceElement(std::shared_ptr<PlaceWidget> w) { widget_ = std::move(w); renderNode_ = std::make_shared<RenderFlexRow>(); }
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
    [[nodiscard]] bool handleEvent(const InputMessage& e) noexcept override { return child_ && child_->handleEvent(e); }
private:
    PlaceWidget& me() const { return static_cast<PlaceWidget&>(*widget_); }
    std::shared_ptr<Element> child_;
};
inline std::shared_ptr<Element> PlaceWidget::createElement() noexcept {
    return std::make_shared<PlaceElement>(std::static_pointer_cast<PlaceWidget>(shared_from_this()));
}

// An icon with, over its top right corner, how many things wait in its app (as its windows
// said: unread messages, say). Nothing there for none.
struct Badged {
    std::shared_ptr<Widget> shown;
    std::shared_ptr<ContainerWidget> box;
    std::shared_ptr<TextWidget> text;
    void say(const std::string& count) const {
        if (count == text->getText() && box->isVisible() == !count.empty()) return;
        text->setText(count);
        box->setVisibility(!count.empty());
    }
};
inline Badged badged(std::shared_ptr<Widget> picture, float size) {
    Badged b;
    b.text = std::make_shared<TextWidget>("", textSize(TextRole::Caption));
    b.text->setColor(ThemeRole::OnDanger);
    b.text->setFontWeight(700);
    auto row = std::make_shared<FlexRow>(std::vector<std::shared_ptr<Widget>>{std::make_shared<Spacer>(3, 1), b.text, std::make_shared<Spacer>(3, 1)});
    row->setCrossAxisAlignment(CrossAxisAlignment::Center);
    b.box = std::make_shared<ContainerWidget>(row);
    b.box->setBackgroundColor(ThemeRole::DangerFill);
    b.box->setPadding(1);
    b.box->setBorderRadius(radius::pill(14.0f));
    b.box->setStackAnchor(StackAnchor::TopRight);
    b.box->setVisibility(false);
    picture->setStackAnchor(StackAnchor::Center);
    auto both = std::make_shared<StackWidget>(std::vector<std::shared_ptr<Widget>>{std::move(picture), b.box});
    both->setFixedSize(size + 12.0f, size);
    b.shown = both;
    return b;
}

}  // namespace taskbar_theme

// Opening, a panel comes up a little from below into its place (not with Reduce Motion).
inline void slideUp(const std::shared_ptr<Widget>& w) {
    static std::unordered_map<const Widget*, float> rest;   // the margin below it, still
    const float to = rest.try_emplace(w.get(), w->marginBottom()).first->second;
    if (fbx::xkit::reduceMotion()) return;
    w->setMargin(w->marginTop(), w->marginRight(), to - 14.0f, w->marginLeft());
    XApplication::addScroller([w, to] {
        const float next = w->marginBottom() + (to - w->marginBottom()) * 0.3f;
        const bool done = std::abs(to - next) < 0.4f || !w->isVisible();
        w->setMargin(w->marginTop(), w->marginRight(), done ? to : next, w->marginLeft());
        XApplication::requestFrame();
        return !done;
    });
}
