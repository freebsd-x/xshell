// Over the whole screen, from the compositor's keys (InputEventType::SecureMenu):
// Ctrl+Alt+Del's Lock, Switch user, Sign out and Task Manager, or, the first time
// Ctrl+Alt+Esc is pressed, whether to force quit the desktop. (A second press of
// it within 5 s quits without the shell, so a stuck shell can't keep anyone in.)
// And who the desktop still waits for before it ends (leaveDesktop).
#include "shared/aside.h"
#include "shell_panels.h"
#include "shared/icons.h"
#include "xkit/application.h"
#include "xkit/element.h"
#include "xkit/render_node.h"
#include "xkit/translator.h"

#include <chrono>
#include <cstring>
#include <thread>

namespace {

using Widgets = std::vector<std::shared_ptr<Widget>>;
using fbx::xkit::tr;
using fbx::xkit::trf;
const Color kWhite = shellTheme().text, kDim = shellTheme().textSecondary, kButton = shellTheme().hover,
            kDanger = shellTheme().dangerFill;

// The screen behind it, darkened; it takes the pointer, so nothing under it is clicked.
class DarkWidget : public Widget {
public:
    [[nodiscard]] std::shared_ptr<Element> createElement() noexcept override;
};
class RenderDark : public RenderNode {
public:
    RenderDark() { setKeepColors(true); setTakesPointer(true); }
    [[nodiscard]] Size performLayout(const Constraints& c) noexcept override { return c.clamp({c.max_width_, c.max_height_}); }
    void paintSelf(fbx::xrender::DisplayList& dl, Offset o) noexcept override {
        RectData r{};
        r.x_ = o.x_; r.y_ = o.y_; r.width_ = size_.width_; r.height_ = size_.height_;
        r.r_ = 0.03f; r.g_ = 0.04f; r.b_ = 0.08f; r.a_ = 0.82f;
        dl.addCommand(CommandType::DrawRect, {reinterpret_cast<const uint8_t*>(&r), sizeof(r)});
    }
};
class DarkElement : public Element {
public:
    explicit DarkElement(std::shared_ptr<DarkWidget> w) { renderNode_ = std::make_shared<RenderDark>(); widget_ = std::move(w); }
    void mount(std::shared_ptr<Element> p) noexcept override { parent_ = p; renderNode_->setOwnerElement(shared_from_this()); }
    void update(std::shared_ptr<Widget> w) noexcept override { widget_ = std::move(w); }
    void unmount() noexcept override { parent_.reset(); }
    [[nodiscard]] bool handleEvent(const InputMessage& e) noexcept override {
        return e.type_ == InputEventType::MouseButton || e.type_ == InputEventType::MouseMove || e.type_ == InputEventType::MouseWheel ||
               e.type_ == InputEventType::TouchDown || e.type_ == InputEventType::TouchMove || e.type_ == InputEventType::TouchUp;
    }
};
std::shared_ptr<Element> DarkWidget::createElement() noexcept { return std::make_shared<DarkElement>(std::static_pointer_cast<DarkWidget>(shared_from_this())); }

struct Secure {
    std::shared_ptr<FlexColumn> card = std::make_shared<FlexColumn>();
    std::shared_ptr<StackWidget> window;
    bool can_switch = false;
    uint32_t others = 0;

    static void tell(const char* service, uint32_t op) { if (g_shell_xbus) g_shell_xbus->Call(service, op, {}, nullptr); }
    void hide() { window->setVisibility(false); XApplication::requestFrame(); }

    std::shared_ptr<TextWidget> words(const std::string& s, float size, Color c, int weight = 400) {
        auto t = std::make_shared<TextWidget>(s, size);
        t->setColor(c);
        if (weight != 400) t->setFontWeight(weight);
        return t;
    }
    // A line of the menu: its sign and its name, the width of the card.
    void way(const char* sign, const std::string& says, std::function<void()> go) {
        auto row = std::make_shared<FlexRow>(Widgets{words(sign, 16, kWhite), words(says, 15, kWhite)});
        row->setGap(12);
        row->setCrossAxisAlignment(CrossAxisAlignment::Center);
        auto b = std::make_shared<ButtonWidget>(row, std::move(go));
        b->setPadding(12);
        b->setBorderRadius(radius::control);
        b->setBackgroundColor(kButton);
        b->setAccessibilityLabel(says);
        card->addChild(b);
    }
    std::shared_ptr<ButtonWidget> button(const std::string& what, Color c, std::function<void()> go) {
        auto b = std::make_shared<ButtonWidget>(what, std::move(go));
        b->setPadding(11);
        b->setBorderRadius(radius::control);
        b->setBackgroundColor(c);
        b->setColor(kWhite);
        b->setFontSize(textSize(TextRole::Subtitle));
        b->setFlexGrow(1.0f);
        b->setAccessibilityLabel(what);
        return b;
    }
    void question(const std::string& ask, const std::string& more, const std::string& yes, std::function<void()> go) {
        card->clearChildren();
        card->addChild(words(ask, 20, kWhite, 600));
        card->addChild(words(more, 13, kDim));
        card->addChild(std::make_shared<Spacer>(0, 10));
        auto row = std::make_shared<FlexRow>(Widgets{button(yes, kDanger, [this, go = std::move(go)] { hide(); go(); }),
                                                     button(tr("Cancel"), kButton, [this] { hide(); })});
        row->setGap(10);
        card->addChild(row);
        XApplication::announce(ask);
        XApplication::requestFrame();
    }
    void menu() {
        card->clearChildren();
        way(ICON_LOCK, tr("Lock"), [this] { hide(); tell("com.freebsdx.Lock", static_cast<uint32_t>(LockOpcode::Lock)); });
        if (can_switch)
            way(ICON_SWAP, tr("Switch user"), [this] { hide(); tell("com.freebsdx.Session", static_cast<uint32_t>(DesktopSessionOpcode::SwitchUser)); });
        way(ICON_PERSON, tr("Sign Out"), [this] {
            question(tr("Sign out?"), tr("Save your work first: apps that are open close."), tr("Sign Out"),
                     [] { leaveDesktop("Sign Out Anyway", [] { tell("com.freebsdx.Session", static_cast<uint32_t>(DesktopSessionOpcode::SignOut)); }); });
        });
        way(ICON_TREND, tr("Task Manager"), [this] { hide(); openIn("com.freebsdx.taskmanager", ""); });
        card->addChild(std::make_shared<Spacer>(0, 6));
        auto cancel = std::make_shared<FlexRow>(Widgets{button(tr("Cancel"), kButton, [this] { hide(); })});
        card->addChild(cancel);
        XApplication::announce(tr("Lock, switch user, sign out or Task Manager"));
        XApplication::requestFrame();
    }
    void forceQuit() {
        question(tr("Force quit your desktop?"),
                 tr("Every app you have open closes, and work that isn't saved is lost. Pressing Ctrl+Alt+Esc again does it too."),
                 tr("Force quit"), [] { tell("com.freebsdx.Session", static_cast<uint32_t>(DesktopSessionOpcode::Stop)); });
    }
    void show(int what) {
        if (what == 1) forceQuit();
        else {
            menu();
            // Whether Switch user is there (asked each time: someone may have signed in since).
            if (g_shell_xbus)
                g_shell_xbus->Call("com.freebsdx.Session", static_cast<uint32_t>(DesktopSessionOpcode::Info), {}, [this](const XBusMessage& m) {
                    DesktopSessionInfo i{};
                    std::memcpy(&i, m.payload_, sizeof(i));
                    const bool was = can_switch;
                    can_switch = i.can_switch_ != 0;
                    others = i.others_;
                    if (was != can_switch && window->isVisible()) menu();
                });
        }
        window->setVisibility(true);
        XApplication::requestFrame();
    }
};

// Shown while an app that was asked to close is still open: its own question is in its
// window, so this is off to the side and takes neither the keyboard nor the screen.
struct Leaving {
    std::shared_ptr<FlexColumn> window = std::make_shared<FlexColumn>();
    std::string anyway;
    std::function<void()> go;                        // null: not leaving
    uint32_t round = 0, raised = 0;                  // answers for an earlier round are dropped
    std::string shown;                               // what it says now

    void start(const char* label, std::function<void()> then) {
        if (go) return;                              // (one at a time)
        anyway = tr(label);
        go = std::move(then);
        raised = 0;
        ask(true, ++round);
    }
    void stop() {
        go = nullptr;
        ++round;
        window->setVisibility(false);
        XApplication::requestFrame();
    }
    void leave() {
        const auto then = go;
        stop();
        if (then) then();
    }
    void ask(bool begin, uint32_t mine) {
        if (!g_shell_xbus) return leave();
        const DesktopCloseRequest req{begin ? 1u : 0u};
        g_shell_xbus->Call("com.freebsdx.Session", static_cast<uint32_t>(DesktopSessionOpcode::AskToClose), {reinterpret_cast<const uint8_t*>(&req), sizeof(req)},
                           [this, begin, mine](const XBusMessage& m) {
            if (mine != round || !go) return;
            DesktopCloseReply r{};
            std::memcpy(&r, m.payload_, sizeof(r));
            if (r.locked_) return stop();            // (nobody's there to answer)
            if (r.left_ == 0) return leave();
            if (!begin) show(r);                     // (most are gone by the second look)
            fbx::aside([this, mine] {
                std::this_thread::sleep_for(std::chrono::milliseconds(400));
                XApplication::post([this, mine] { if (mine == round && go) ask(false, mine); });
            });
        });
    }
    void show(const DesktopCloseReply& r) {
        std::string title(r.title_, ::strnlen(r.title_, sizeof(r.title_)));
        if (title.starts_with("* ")) title = title.substr(2);
        const bool window_left = r.what_ == DesktopCloseReply::Window;
        const std::string says = r.what_ == DesktopCloseReply::FilesJob ? tr("Files are still being copied or moved")
                               : r.what_ == DesktopCloseReply::FilesQuestion ? tr("Copying or moving files needs an answer")
                               : trf(window_left ? "{0} is still open" : "{0} is still running in Terminal", {title.empty() ? tr("An app") : title});
        if (says == shown && raised == r.window_ && window->isVisible()) return;
        shown = says;
        if (r.window_ && raised != r.window_) {
            raised = r.window_;                      // its question comes to the front, once
            g_shell_xbus->Call("com.freebsdx.Window", static_cast<uint32_t>(WindowOpcode::Raise), {reinterpret_cast<const uint8_t*>(&raised), sizeof(raised)}, nullptr);
        }
        raised = r.window_;
        window->clearChildren();
        const auto line = [&](const std::string& s, TextRole size, Color c, int weight) {
            auto t = std::make_shared<TextWidget>(s, textSize(size));
            t->setColor(c);
            t->setFontWeight(weight);
            t->setWrap(true);
            window->addChild(t);
        };
        line(says, TextRole::Subtitle, kWhite, 600);
        line(tr(window_left ? "Save your work there or close it, and this goes on by itself."
                : r.what_ == DesktopCloseReply::FilesQuestion ? "Say what to do with the name that's taken. Once it's finished, this goes on by itself."
                                                              : "Once it's finished, this goes on by itself."), TextRole::Body, kDim, 400);
        const auto button = [](const std::string& what, Color c, std::function<void()> press) {
            auto b = std::make_shared<ButtonWidget>(what, std::move(press));
            b->setPadding(9);
            b->setBorderRadius(radius::control);
            b->setBackgroundColor(c);
            b->setColor(kWhite);
            b->setFontSize(textSize(TextRole::Body));
            b->setAccessibilityLabel(what);
            return b;
        };
        auto row = std::make_shared<FlexRow>(Widgets{button(tr("Cancel"), kButton, [this] { stop(); }), button(anyway, kDanger, [this] { leave(); })});
        row->setGap(8);
        window->addChild(row);
        window->setVisibility(true);
        XApplication::announce(says);
        XApplication::requestFrame();
    }
};
Leaving* g_leaving = nullptr;

}  // namespace

std::shared_ptr<Widget> buildLeaving() {
    g_leaving = new Leaving;                         // (as long as the desktop runs)
    const auto& w = g_leaving->window;
    w->setGap(10);
    w->setPadding(18);
    w->setFixedSize(380, 0);
    w->setBackgroundColor(shellTheme().surface);
    w->setBorderRadius(radius::card);
    w->setStackAnchor(StackAnchor::BottomRight);
    w->setMargin(0, 14, 76, 0);                      // over the taskbar
    w->setVisibility(false);
    return w;
}
void leaveDesktop(const char* anyway, std::function<void()> go) {
    if (g_leaving) g_leaving->start(anyway, std::move(go));
    else go();
}

void restartOrShutDown(bool off) {
    if (off) leaveDesktop("Shut Down Anyway", [] { Secure::tell("com.freebsdx.System", static_cast<uint32_t>(SystemOpcode::Shutdown)); });
    else leaveDesktop("Restart Anyway", [] { Secure::tell("com.freebsdx.Power", static_cast<uint32_t>(PowerOpcode::Reboot)); });
}

SecureWidgets buildSecure() {
    auto* s = new Secure;                            // (as long as the desktop runs)
    s->card->setGap(8);
    s->card->setCrossAxisAlignment(CrossAxisAlignment::Stretch);
    s->card->setPadding(4);
    s->card->setFixedSize(420, 0);
    s->window = std::make_shared<StackWidget>(Widgets{std::make_shared<DarkWidget>(), s->card});
    s->window->setAlignment(Alignment::Center);
    s->window->setVisibility(false);
    return {s->window, [s](int what) { s->show(what); }};
}
