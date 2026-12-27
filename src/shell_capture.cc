// Pictures and videos of the screen: the bar that asks of what, the area drawn over the
// screen, what's done with a picture once it's taken, and the mark of a recording. The
// compositor does the capturing (com.freebsdx.Screenshot); none of this is in it.
#include "shared/aside.h"
#include "shell_capture.h"
#include "shell_panels.h"
#include "shell_windows.h"
#include "xkit/application.h"
#include "xkit/dialog.h"
#include "xkit/element.h"
#include "xkit/media_file.h"
#include "xkit/render_node.h"
#include "xkit/theme.h"
#include "xserver/unique_fd.h"
#include "xshell/shell_sandbox.h"
#include "shared/icons.h"

#include <chrono>
#include <thread>

namespace {

using fbx::xshell::capture::AreaPick;
using Clock = std::chrono::steady_clock;
using Widgets = std::vector<std::shared_ptr<Widget>>;
using std::chrono::milliseconds;

constexpr const char* kName = "com.freebsdx.Screenshot";
const Color kWhite = shellTheme().text, kDim = shellTheme().textSecondary, kCard = withAlpha(shellTheme().background, 0.97f),
            kNone = kTransparent, kRed = shellTheme().dangerFill, kPlain = shellTheme().surfaceRaised;

template <class T>
void tell(ScreenshotOpcode op, const T& what) {
    if (g_shell_xbus) g_shell_xbus->Call(kName, static_cast<uint32_t>(op), {reinterpret_cast<const uint8_t*>(&what), sizeof(what)}, nullptr);
}

std::shared_ptr<TextWidget> text(const std::string& s, float size, Color c = kWhite) {
    auto t = std::make_shared<TextWidget>(s, size);
    t->setColor(c);
    return t;
}
std::shared_ptr<ButtonWidget> button(const std::string& label, Color c, std::function<void()> press) {
    auto b = std::make_shared<ButtonWidget>(fbx::xkit::tr(label), std::move(press));   // (the words: the desktop's language)
    b->setPadding(8);
    b->setBorderRadius(radius::control);
    b->setBackgroundColor(c);
    return b;
}

// ── The area ─────────────────────────────────────────────────────────────────

// Over the whole screen: dark, but for the part that's been drawn.
class AreaWidget : public Widget {
public:
    [[nodiscard]] std::shared_ptr<Element> createElement() noexcept override;
    AreaPick pick;
    std::function<void()> changed;
};
void rect(fbx::xrender::DisplayList& dl, float x, float y, float w, float h, Color c, float radius = 0) {
    if (w <= 0 || h <= 0) return;
    RectData r{};
    r.x_ = x; r.y_ = y; r.width_ = w; r.height_ = h;
    r.r_ = c.r; r.g_ = c.g; r.b_ = c.b; r.a_ = c.a;
    r.border_radius_ = radius;
    dl.addCommand(CommandType::DrawRect, {reinterpret_cast<const uint8_t*>(&r), sizeof(r)});
}
class RenderArea : public RenderNode {
public:
    explicit RenderArea(std::weak_ptr<AreaWidget> w) : area_(std::move(w)) { setKeepColors(true); setTakesPointer(true); setCursor(CursorShape::Crosshair); }
    [[nodiscard]] Size performLayout(const Constraints& c) noexcept override { return c.clamp({c.max_width_, c.max_height_}); }
    void paintSelf(fbx::xrender::DisplayList& dl, Offset o) noexcept override {
        const auto a = area_.lock();
        if (!a) return;
        const Color dark = withAlpha(shellTheme().background, 0.45f);
        const AreaPick& p = a->pick;
        if (p.w < 1 || p.h < 1) return rect(dl, o.x_, o.y_, size_.width_, size_.height_, dark);
        const float x = o.x_ + p.x, y = o.y_ + p.y;
        rect(dl, o.x_, o.y_, size_.width_, p.y, dark);
        rect(dl, o.x_, y + p.h, size_.width_, size_.height_ - p.y - p.h, dark);
        rect(dl, o.x_, y, p.x, p.h, dark);
        rect(dl, x + p.w, y, size_.width_ - p.x - p.w, p.h, dark);
        rect(dl, x - 2, y - 2, p.w + 4, 2, kWhite);
        rect(dl, x - 2, y + p.h, p.w + 4, 2, kWhite);
        rect(dl, x - 2, y, 2, p.h, kWhite);
        rect(dl, x + p.w, y, 2, p.h, kWhite);
        if (!p.any()) return;
        for (const float cx : {x, x + p.w})
            for (const float cy : {y, y + p.h}) rect(dl, cx - 5, cy - 5, 10, 10, kWhite, 5);
    }
private:
    std::weak_ptr<AreaWidget> area_;
};
class AreaElement : public Element {
public:
    explicit AreaElement(std::shared_ptr<AreaWidget> w) {
        renderNode_ = std::make_shared<RenderArea>(w);
        renderNode_->setAccessibilityLabel(fbx::xkit::tr("The screen. Drag over the part you want"));
        widget_ = std::move(w);
    }
    void mount(std::shared_ptr<Element> p) noexcept override { parent_ = p; renderNode_->setOwnerElement(shared_from_this()); }
    void update(std::shared_ptr<Widget> w) noexcept override { widget_ = std::move(w); }
    void unmount() noexcept override { parent_.reset(); }
    [[nodiscard]] bool handleEvent(const InputMessage& e) noexcept override {
        auto& a = static_cast<AreaWidget&>(*widget_);
        const Offset o = renderNode_->getAbsoluteOffset();
        const Size s = renderNode_->getSize();
        const float x = static_cast<float>(e.value_a_) - o.x_, y = static_cast<float>(e.value_b_) - o.y_;
        const auto told = [&] { if (a.changed) a.changed(); XApplication::requestFrame(); return true; };
        switch (e.type_) {
        case InputEventType::MouseButton:
            if (e.char_value_ == 0) { if (!a.pick.held()) return false; a.pick.release(); return told(); }
            if (XApplication::pointerButton(e) != XApplication::PointerButton::Left) return true;
            a.pick.press(x, y);
            XApplication::capturePointer(shared_from_this());
            return told();
        case InputEventType::TouchDown:
            if (e.modifiers_ != 0) return true;
            a.pick.press(x, y);
            return told();
        case InputEventType::MouseMove:
        case InputEventType::TouchMove:
            if (a.pick.held()) { a.pick.move(x, y, s.width_, s.height_); return told(); }
            if (e.type_ == InputEventType::MouseMove) renderNode_->setCursor(a.pick.partAt(x, y) == AreaPick::kWhole ? CursorShape::Grab : CursorShape::Crosshair);
            return true;
        case InputEventType::TouchUp: a.pick.release(); return told();
        default: return false;
        }
    }
};
std::shared_ptr<Element> AreaWidget::createElement() noexcept { return std::make_shared<AreaElement>(std::static_pointer_cast<AreaWidget>(shared_from_this())); }

// ── The bar, and what follows ────────────────────────────────────────────────

struct Capture {
    std::function<const std::vector<fbx::xshell::bar::Win>&()> windows;
    std::shared_ptr<AreaWidget> area = std::make_shared<AreaWidget>();
    std::shared_ptr<FlexColumn> bar = std::make_shared<FlexColumn>(), counting = std::make_shared<FlexColumn>(), preview = std::make_shared<FlexColumn>();
    std::shared_ptr<FlexRow> mark = std::make_shared<FlexRow>();

    int part = 0, delay = 0;                          // 0 all of it, 1 a window, 2 an area; now, 3 or 10 s
    bool video = false, sound = true, microphone = false;
    uint32_t window = 0;
    std::shared_ptr<ButtonWidget> go;
    std::shared_ptr<TextWidget> hint = text("", textSize(TextRole::Body), kDim);
    std::map<uint32_t, std::shared_ptr<ButtonWidget>> tiles;
    float tall = 0, wide = 0;

    // Counting down, then waiting until none of this is on the screen.
    Clock::time_point until{}, at{};
    std::shared_ptr<TextWidget> number = text("", textSize(TextRole::Display));

    // A picture just taken.
    std::string path;
    Clock::time_point preview_until{};
    uint32_t asked = 0;

    ScreenshotRecordingState::State state = ScreenshotRecordingState::None;
    Clock::time_point began{};
    std::shared_ptr<ButtonWidget> stop_button;
    bool asked_state = false;

    void build() {
        for (const auto& c : {bar, counting, preview}) {
            c->setBackgroundColor(kCard);
            c->setBorderRadius(radius::card);
            c->setPadding(14);
            c->setGap(12);
            c->setVisibility(false);
        }
        bar->setStackAnchor(StackAnchor::BottomLeft);
        preview->setStackAnchor(StackAnchor::BottomLeft);
        preview->setMargin(0, 0, 76, 14);
        counting->setStackAnchor(StackAnchor::TopRight);
        counting->setMargin(20, 20, 0, 0);
        counting->setCrossAxisAlignment(CrossAxisAlignment::Center);
        counting->addChild(number);
        counting->addChild(button("Cancel", kPlain, [this] { (void)cancel(); }));
        area->setVisibility(false);
        area->changed = [this] { ready(); };
        mark->setCrossAxisAlignment(CrossAxisAlignment::Center);
    }

    [[nodiscard]] bool recording() const { return state != ScreenshotRecordingState::None; }

    void show(uint32_t which, bool as_video) {
        if (at != Clock::time_point{} || until != Clock::time_point{}) return;     // (one is on its way)
        part = static_cast<int>(std::min(which, 2u));
        video = as_video && !recording();
        preview->setVisibility(false);
        bar->setVisibility(true);
        arrange();
        want_go = true;
        XApplication::announce(fbx::xkit::tr(video ? "Record the screen. Enter starts" : "Capture the screen. Enter takes the whole screen"));
    }
    void hide() {
        bar->setVisibility(false);
        area->setVisibility(false);
        bar->clearChildren();                         // (the windows' pictures go with it)
        tiles.clear();
        go = nullptr;
        area->pick.release();
        XApplication::requestFrame();
    }

    std::shared_ptr<Widget> choice(const std::string& label, std::vector<std::string> of, int chosen, float each, std::function<void(int)> then) {
        for (std::string& o : of) o = fbx::xkit::tr(o);
        auto s = std::make_shared<SegmentedControlWidget>(std::move(of), chosen, [this, then](int i) {
            then(i);
            // (Not while the control is still handling the press.)
            XApplication::post([this] { if (bar->isVisible()) { arrange(); want_go = true; } });
        }, each);
        s->setAccessibilityLabel(fbx::xkit::tr(label));
        return s;
    }
    std::shared_ptr<Widget> onOff(const std::string& label, bool* what) {
        auto s = std::make_shared<SwitchWidget>(*what, [what](bool on) { *what = on; });
        s->setAccessibilityLabel(fbx::xkit::tr(label));
        auto r = std::make_shared<FlexRow>(Widgets{s, text(fbx::xkit::tr(label), textSize(TextRole::Body))});
        r->setGap(8);
        r->setCrossAxisAlignment(CrossAxisAlignment::Center);
        return r;
    }

    void arrange() {
        bar->clearChildren();
        tiles.clear();
        area->setVisibility(part == 2);
        const auto row = [](Widgets w, float h) {
            auto r = std::make_shared<FlexRow>(std::move(w));
            r->setFixedSize(0, h);
            r->setGap(12);
            r->setCrossAxisAlignment(CrossAxisAlignment::Center);
            return r;
        };
        int sw = 0, sh = 0;
        XApplication::windowSize(sw, sh);
        tall = 28;
        wide = 0;
        const auto add = [&](const std::shared_ptr<Widget>& w, float h) {
            tall += h + (bar->children().empty() ? 0.0f : 12.0f);
            bar->addChild(w);
        };
        if (part == 1) addWindows(static_cast<float>(sw), add);
        add(row({choice("What to capture", {"Whole screen", "Window", "Area"}, part, 104, [this](int i) { part = i; }),
                 choice("Picture or video", {"Picture", "Video"}, video ? 1 : 0, 72, [this](int i) { video = i == 1 && !recording(); if (i == 1 && recording()) noteBusy(); }),
                 choice("When", {"Now", "3 s", "10 s"}, delay == 0 ? 0 : delay == 3 ? 1 : 2, 52, [this](int i) { delay = i == 0 ? 0 : i == 1 ? 3 : 10; })}, 32), 32);
        if (video) add(row({onOff("The computer's sound", &sound), onOff("Microphone", &microphone), text(fbx::xkit::tr("Chromium's sound can't be recorded"), textSize(TextRole::Body), kDim)}, 28), 28);
        go = button(video ? "Start Recording" : "Take Picture", kRed, [this] { start(); });
        if (!video) go->setBackgroundColor(ThemeRole::AccentFill);   // (its label picks a readable colour)
        go->setFixedSize(140, 34);
        hint->setFlexGrow(1);
        add(row({hint, button("Cancel", kPlain, [this] { hide(); }), go}, 34), 34);
        wide = std::max(wide, 664.0f);
        bar->setCrossAxisAlignment(CrossAxisAlignment::Stretch);
        bar->setFixedSize(wide, tall);
        bar->setMargin(0, 0, 84, std::max(8.0f, (static_cast<float>(sw) - wide) / 2));
        ready();
    }
    void noteBusy() { noticeHere(fbx::xkit::tr("Recording"), fbx::xkit::tr("A recording is being made"), fbx::xkit::tr("Stop it from the taskbar before starting another.")); }

    void addWindows(float sw, const std::function<void(const std::shared_ptr<Widget>&, float)>& add) {
        const auto& all = windows();
        constexpr float kW = 180, kH = 112;
        const auto across = std::clamp<size_t>(static_cast<size_t>((sw - 60) / (kW + 8)), 1, 5), most = std::min(all.size(), across * 2);
        if (std::ranges::none_of(all, [&](const auto& w) { return w.id == window; })) window = all.empty() ? 0 : all.front().id;
        for (size_t i = 0; i < most; i += across) {
            Widgets line;
            for (size_t k = i; k < std::min(most, i + across); ++k) {
                const auto& w = all[k];
                const float fit = std::min((kW - 16) / std::max(1.0f, w.w), (kH - 12) / std::max(1.0f, w.h));
                auto name = text(w.title.size() > 24 ? cut(w.title, 22) : w.title, textSize(TextRole::Body));
                auto room = std::make_shared<FlexColumn>(Widgets{windowPicture(w.id, w.w * fit, w.h * fit)});
                room->setFixedSize(kW - 12, kH - 8);
                room->setMainAxisAlignment(MainAxisAlignment::Center);
                room->setCrossAxisAlignment(CrossAxisAlignment::Center);
                auto c = std::make_shared<FlexColumn>(Widgets{room, name});
                c->setGap(4);
                c->setCrossAxisAlignment(CrossAxisAlignment::Center);
                auto b = std::make_shared<ButtonWidget>(c, [this, id = w.id] { window = id; ready(); want_go = true; });
                b->setFixedSize(kW, kH + 24);
                b->setPadding(6);
                b->setBorderRadius(radius::control);
                b->setAccessibilityLabel(w.title);
                tiles[w.id] = b;
                line.push_back(b);
            }
            const auto n = static_cast<float>(line.size());
            wide = std::max(wide, n * kW + (n - 1) * 8 + 28);
            auto r = std::make_shared<FlexRow>(std::move(line));
            r->setGap(8);
            r->setMainAxisAlignment(MainAxisAlignment::Center);
            add(r, kH + 24);
        }
    }
    static std::string cut(const std::string& s, size_t n) {
        while (n && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) --n;
        return s.substr(0, n) + "…";
    }

    // What's chosen, and whether there's enough of it to begin.
    void ready() {
        if (!go) return;
        const AreaPick& p = area->pick;
        const bool can = part == 0 || (part == 1 ? window != 0 : p.any());
        go->setDisabled(!can);
        for (const auto& [id, b] : tiles) {
            if (id == window) b->setBackgroundColor(ThemeRole::AccentSubtle);
            else              b->setBackgroundColor(kNone);
        }
        hint->setText(part == 0 ? (video ? "" : fbx::xkit::tr("Enter takes it. Esc leaves."))
                      : part == 1 ? fbx::xkit::tr(window ? "Choose a window" : "No window is open")
                      : p.any() ? std::format("{:.0f} × {:.0f}", p.w, p.h) : fbx::xkit::tr("Drag over the part you want"));
        // (Not in the way of what's being drawn.)
        if (part == 2 && bar->isVisible() == p.held()) {
            bar->setVisibility(!p.held());
            if (!p.held()) want_go = true;
        }
        XApplication::requestFrame();
    }

    void start() {
        if (!bar->isVisible() || (part == 1 && !window) || (part == 2 && !area->pick.any())) return;
        hide();
        const auto now = Clock::now();
        if (delay == 0) { begin(now); return; }
        until = now + std::chrono::seconds(delay);
        number->setText(std::to_string(delay));
        counting->setVisibility(true);
    }
    void begin(Clock::time_point now) {
        until = {};
        counting->setVisibility(false);
        if (part == 1 && g_shell_xbus) {                // on top, or what covers it would be in it
            g_shell_xbus->Call("com.freebsdx.Window", static_cast<uint32_t>(WindowOpcode::Raise), {reinterpret_cast<const uint8_t*>(&window), sizeof(window)}, nullptr);
            at = now + milliseconds(600);
        } else at = now + milliseconds(250);
        XApplication::requestFrame();
    }
    [[nodiscard]] CaptureWhat what() const {
        CaptureWhat w{};
        w.part_ = static_cast<uint32_t>(part);
        w.surface_id_ = window;
        w.x_ = area->pick.x; w.y_ = area->pick.y; w.w_ = area->pick.w; w.h_ = area->pick.h;
        w.sound_ = sound;
        w.microphone_ = microphone;
        return w;
    }

    bool cancel() {
        if (until != Clock::time_point{}) { until = {}; counting->setVisibility(false); XApplication::requestFrame(); return true; }
        if (!bar->isVisible() && !area->isVisible()) return false;
        hide();
        return true;
    }

    // ── Once it's taken ──
    void taken(const ScreenshotResponse& r) {
        if (!r.success_) return noticeHere(fbx::xkit::tr("Screenshot"), fbx::xkit::tr("The picture couldn't be taken"), fbx::xkit::tr("It couldn't be saved, or the window has closed."));
        path.assign(r.path_, ::strnlen(r.path_, sizeof(r.path_)));
        const int fd = fbx::xshell::sandbox::openFile(path);
        const uint32_t mine = ++asked;
        if (fd < 0) return seen(nullptr);
        fbx::aside([this, fd, mine, name = path] {
            const fbx::xserver::UniqueFd file(fd);
            struct Small { std::vector<uint8_t> rgba; uint32_t w = 0, h = 0; };
            auto s = std::make_shared<Small>();
            std::string error;
            const bool ok = decodeImageFd(fd, name, s->rgba, s->w, s->h, error, 520);
            XApplication::post([this, ok, mine, s] {
                if (mine != asked) return;
                std::shared_ptr<Widget> p;
                if (ok && s->w && s->h) {
                    const float fit = std::min({260.0f / static_cast<float>(s->w), 170.0f / static_cast<float>(s->h)});
                    p = std::make_shared<ImageWidget>(std::move(s->rgba), s->w, s->h);
                    p->setFixedSize(static_cast<float>(s->w) * fit, static_cast<float>(s->h) * fit);
                }
                seen(p);
            });
        });
    }
    void seen(const std::shared_ptr<Widget>& picture) {
        preview->clearChildren();
        auto head = std::make_shared<FlexColumn>(Widgets{text(fbx::xkit::tr("Picture taken"), textSize(TextRole::Subtitle)), text(fbx::xkit::tr("Saved in Pictures › Screenshots, and copied"), textSize(TextRole::Caption), kDim)});
        head->setGap(2);
        preview->addChild(head);
        float h = 28 + 34;
        if (picture) {
            auto room = std::make_shared<FlexColumn>(Widgets{picture});
            room->setFixedSize(272, picture->fixedHeight());
            room->setCrossAxisAlignment(CrossAxisAlignment::Center);
            preview->addChild(room);
            h += picture->fixedHeight() + 12;
        }
        const auto act = [this](std::function<void()> f) { return [this, f = std::move(f)] { preview->setVisibility(false); f(); XApplication::requestFrame(); }; };
        auto row = std::make_shared<FlexRow>(Widgets{
            button("Open", kPlain, act([this] { openPath(path); })),
            [&] { auto b = button("Mark Up", kPlain, act([this] { launchApp("com.freebsdx.imageviewer", "markup:" + path); }));
                  b->setBackgroundColor(ThemeRole::AccentFill); return b; }(),
            button("Delete", kPlain, act([this] { remove(); })), std::make_shared<Spacer>(1, 1, true),
            button(ICON_CLOSE, kPlain, act([] {}))});
        row->children().back()->setAccessibilityLabel(fbx::xkit::tr("Close"));
        row->setGap(8);
        row->setFixedSize(0, 32);
        preview->addChild(row);
        h += 32 + 12;
        preview->setCrossAxisAlignment(CrossAxisAlignment::Stretch);
        preview->setFixedSize(300, h);
        preview->setVisibility(true);
        preview_until = Clock::now() + std::chrono::seconds(8);
        XApplication::announce(fbx::xkit::tr("Picture taken, saved and copied"));
        XApplication::requestFrame();
    }
    void remove() {
        Dialog::confirm("Delete this picture?", "It's deleted for good. This can't be undone.", "Delete", [this, name = path.substr(path.rfind('/') + 1)] { removeNow(name); });
    }
    void removeNow(const std::string& name) {
        CaptureDeleteRequest d{};
        std::strncpy(d.filename_, name.c_str(), sizeof(d.filename_) - 1);
        if (g_shell_xbus) g_shell_xbus->Call("com.freebsdx.Captures", static_cast<uint32_t>(CaptureOpcode::DeleteCapture), {reinterpret_cast<const uint8_t*>(&d), sizeof(d)}, nullptr);
    }

    // ── Recording ──
    void record(const ScreenshotRecordingState& s) {
        const auto was = state;
        state = static_cast<ScreenshotRecordingState::State>(std::min(s.state_, 2u));
        if (state == ScreenshotRecordingState::Recording) began = Clock::now() - std::chrono::seconds(s.seconds_);
        mark->clearChildren();
        stop_button = nullptr;
        if (recording()) {
            stop_button = button("", kRed, [this] { if (state == ScreenshotRecordingState::Recording) tell(ScreenshotOpcode::StopRecording, uint32_t{0}); });
            stop_button->setFixedSize(0, 32);
            stop_button->setAccessibilityLabel(fbx::xkit::tr("The screen is being recorded. Stop"));
            mark->addChild(stop_button);
            mark->addChild(std::make_shared<Spacer>(10, 1));
            clock(Clock::now());
        }
        XApplication::requestFrame();
        if (state != ScreenshotRecordingState::None) return;
        const std::string why(s.why_, ::strnlen(s.why_, sizeof(s.why_))), file(s.path_, ::strnlen(s.path_, sizeof(s.path_)));
        if (!file.empty()) postNotice(fbx::xkit::tr("Recording"), fbx::xkit::tr(why.empty() ? "The video is saved" : "The recording has stopped"), (why.empty() ? "" : fbx::xkit::tr(why) + ". ") + fbx::xkit::trf("It's in Videos › Captures: {0}", {file.substr(file.rfind('/') + 1)}), "file", file);
        else if (!why.empty() || was != ScreenshotRecordingState::None) postNotice(fbx::xkit::tr("Recording"), fbx::xkit::tr("No video was made"), fbx::xkit::tr(why.empty() ? "It was stopped before there was any." : why));
    }
    void clock(Clock::time_point now) {
        if (!stop_button) return;
        const auto s = static_cast<uint32_t>(std::max<long long>(0, std::chrono::duration_cast<std::chrono::seconds>(now - began).count()));
        stop_button->setText(state == ScreenshotRecordingState::Finishing ? fbx::xkit::tr("Saving the video…") : ICON_DOT "  " + fbx::xshell::capture::lasted(s) + "   " + fbx::xkit::tr("Stop"));
        XApplication::wakeIn(1000.0 - static_cast<double>(std::chrono::duration_cast<milliseconds>(now - began).count() % 1000) + 5);
    }

    // The focus for the button that starts it, once it's on the screen: it's made anew each time.
    bool want_go = false;
    void frame() {
        if (want_go) {
            if (!bar->isVisible() || !go || XApplication::focusWidget(go)) want_go = false;
            else XApplication::requestFrame();
        }
        const auto now = Clock::now();
        if (!asked_state && g_shell_xbus) {             // (the shell may have started again meanwhile)
            asked_state = true;
            g_shell_xbus->Call(kName, static_cast<uint32_t>(ScreenshotOpcode::GetStatus), {}, [this](const XBusMessage& m) {
                ScreenshotRecordingState s{};
                std::memcpy(&s, m.payload_, sizeof(s));
                if (s.state_ != ScreenshotRecordingState::None) record(s);
            });
        }
        const auto wake = [&](Clock::time_point t) { XApplication::wakeIn(std::max(1.0, std::chrono::duration<double, std::milli>(t - now).count())); };
        if (until != Clock::time_point{}) {
            if (now >= until) begin(now);
            else {
                const auto left = std::chrono::duration_cast<milliseconds>(until - now).count();
                number->setText(std::to_string((left + 999) / 1000));
                XApplication::wakeIn(static_cast<double>(left % 1000) + 2);
            }
        }
        if (at != Clock::time_point{}) {
            if (now >= at) {
                at = {};
                tell(video ? ScreenshotOpcode::Record : ScreenshotOpcode::Take, what());
            } else wake(at);
        }
        if (preview->isVisible()) {
            float x = 0, y = 0;
            int sw = 0, sh = 0;
            XApplication::cursorPosition(x, y);
            XApplication::windowSize(sw, sh);
            const float bottom = static_cast<float>(sh) - 76, h = preview->fixedHeight();
            if (x >= 14 && x < 314 && y >= bottom - h && y < bottom) preview_until = std::max(preview_until, now + std::chrono::seconds(3));
            if (now >= preview_until) { preview->setVisibility(false); XApplication::requestFrame(); }
            else wake(preview_until);
        }
        if (stop_button) clock(now);
    }
};

}  // namespace

std::function<void(uint32_t, bool)> g_capture;

CaptureWidgets buildCapture(std::function<const std::vector<fbx::xshell::bar::Win>&()> windows) {
    auto* c = new Capture;                              // (as long as the desktop runs)
    c->windows = std::move(windows);
    c->build();
    g_capture = [c](uint32_t part, bool video) { c->show(part, video); };
    return {c->area, c->bar, c->counting, c->preview, c->mark, [c] { c->frame(); }, [c] { return c->cancel(); },
            [c](const ScreenshotResponse& r) { c->taken(r); }, [c](const ScreenshotRecordingState& s) { c->record(s); }};
}
