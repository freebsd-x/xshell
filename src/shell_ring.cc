// What's over everything while an alarm or a timer rings (com.freebsdx.Clock). The desktop
// makes the sound; here it's put off, or ended.
#include "shell_panels.h"
#include "xkit/application.h"
#include "xkit/clock_text.h"

std::function<void()> g_see_ringing;

namespace {

struct RingWindow {
    uint32_t id = 0;
    bool     shown = false;
    std::shared_ptr<TextWidget> time = std::make_shared<TextWidget>("", textSize(TextRole::Hero)), what = std::make_shared<TextWidget>("", textSize(TextRole::Title)), more = std::make_shared<TextWidget>("", textSize(TextRole::Body));
    std::shared_ptr<ButtonWidget> snooze, stop;
    std::shared_ptr<ContainerWidget> card;

    void act(ClockAction a) {
        const ClockAct q{id, a};
        g_shell_xbus->Call("com.freebsdx.Clock", static_cast<uint32_t>(ClockOpcode::Act), {reinterpret_cast<const uint8_t*>(&q), sizeof(q)}, nullptr);
        letGo();
        card->setVisibility(false);                  // (the next one, if there is one, comes with Changed)
        XApplication::requestFrame();
    }
    void see(const ClockRinging& r) {
        if (!r.count_) {
            if (card->isVisible()) { letGo(); card->setVisibility(false); XApplication::requestFrame(); }
            return;
        }
        id = r.first_.id_;
        const bool timer = r.first_.kind_ == ClockKind::Timer;
        char at[16];
        if (timer) std::snprintf(at, sizeof(at), r.first_.length_ >= 3600 ? "%d:%02d:%02d" : "%d:%02d", r.first_.length_ >= 3600 ? r.first_.length_ / 3600 : r.first_.length_ / 60,
                                 r.first_.length_ >= 3600 ? r.first_.length_ / 60 % 60 : r.first_.length_ % 60, r.first_.length_ % 60);
        else at[0] = 0;
        time->setText(timer ? std::string(at) : fbx::xkit::clockText(r.first_.minute_, XApplication::hour12()));
        std::string label(r.first_.label_, ::strnlen(r.first_.label_, sizeof(r.first_.label_)));
        if (label.size() > 60) {
            size_t n = 57;
            while (n && (static_cast<unsigned char>(label[n]) & 0xC0) == 0x80) --n;
            label = label.substr(0, n) + "…";
        }
        what->setText(label.empty() ? fbx::xkit::tr(timer ? "Time's up" : "Alarm") : label);
        more->setText(r.count_ > 1 ? fbx::xkit::trf("and {0} more", {std::to_string(r.count_ - 1)}) : "");
        more->setVisibility(r.count_ > 1);
        if (!card->isVisible()) letGo();
        card->setVisibility(true);
        XApplication::requestFrame();
    }
    void ask() {
        if (!g_shell_xbus) return;
        g_shell_xbus->Call("com.freebsdx.Clock", static_cast<uint32_t>(ClockOpcode::Ringing), {}, [this](const XBusMessage& m) {
            ClockRinging r{};
            std::memcpy(&r, m.payload_, sizeof(r));
            see(r);
        });
    }
};

}  // namespace

std::shared_ptr<Widget> buildRingWindow() {
    static auto w = std::make_shared<RingWindow>();
    w->time->setColor(ThemeRole::Text);
    w->what->setColor(ThemeRole::Text);
    w->more->setColor(ThemeRole::TextSecondary);
    auto button = [](const std::string& text, ClockAction a, Color c) {
        auto b = std::make_shared<ButtonWidget>(text, [a] { w->act(a); });
        b->setBackgroundColor(c);
        b->setBorderRadius(radius::control);
        b->setPadding(10);
        b->setFlexGrow(1.0f);
        return b;
    };
    w->snooze = button(fbx::xkit::tr("Snooze 10 min"), ClockAction::Snooze, shellTheme().surfaceRaised);
    w->stop = button(fbx::xkit::tr("Stop"), ClockAction::Stop, shellTheme().accentFill);
    auto buttons = std::make_shared<FlexRow>(std::vector<std::shared_ptr<Widget>>{w->snooze, w->stop});
    buttons->setGap(10);
    auto middle = std::make_shared<FlexColumn>(std::vector<std::shared_ptr<Widget>>{w->time, w->what, w->more});
    middle->setGap(6);
    middle->setCrossAxisAlignment(CrossAxisAlignment::Center);
    auto col = std::make_shared<FlexColumn>(std::vector<std::shared_ptr<Widget>>{middle, std::make_shared<Spacer>(1, 14), buttons});
    col->setCrossAxisAlignment(CrossAxisAlignment::Stretch);
    col->setPadding(22);
    w->card = std::make_shared<ContainerWidget>(col);
    w->card->setBackgroundColor(ThemeRole::Background, 0.98f);
    w->card->setBorderRadius(radius::card);
    w->card->setFixedSize(360, 214);
    w->card->setVisibility(false);
    g_see_ringing = [] { w->ask(); };
    return w->card;
}
