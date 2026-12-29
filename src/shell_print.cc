// The print window. An app asks to print; here the user says on what and how, or that
// nothing is to be printed. The app learns the paper and the pages, nothing else.
#include "shell_panels.h"

std::function<void(const PrintShow&)> g_show_print;
std::function<bool()>                 g_cancel_print;

namespace {

constexpr float kWide = 480, kLabel = 92;
const Color kText = shellTheme().text, kDim = shellTheme().textSecondary, kBad = shellTheme().danger, kRow = shellTheme().surfaceRaised;

struct PrintWindow : std::enable_shared_from_this<PrintWindow> {
    PrintShow                ask{};
    std::vector<PrinterInfo> printers;
    std::vector<uint32_t> problems;           // each one's PrinterProblem
    int      picked = -1;             // -1: Save as PDF
    bool     chosen = false;          // by the user: what arrives later doesn't change it
    bool     some_pages = false;
    uint32_t looked = 0;              // for which question the printers were asked for
    bool     found = false, running = false;

    std::shared_ptr<TextWidget>  title = std::make_shared<TextWidget>(fbx::xkit::tr("Print"), textSize(TextRole::Title));
    std::shared_ptr<TextWidget>  what  = std::make_shared<TextWidget>("", textSize(TextRole::Body));
    std::shared_ptr<TextWidget>  said  = std::make_shared<TextWidget>("", textSize(TextRole::Body));
    std::shared_ptr<FlexColumn>  list  = std::make_shared<FlexColumn>();
    std::shared_ptr<FlexColumn>  body  = std::make_shared<FlexColumn>();
    std::shared_ptr<ScrollViewWidget> scroll = std::make_shared<ScrollViewWidget>(list);
    std::shared_ptr<StepperWidget> copies = std::make_shared<StepperWidget>(1.0f, 1.0f, 99.0f, 1.0f);
    std::shared_ptr<SegmentedControlWidget> pages, paper, color, sides;
    std::shared_ptr<TextInputWidget> range = std::make_shared<TextInputWidget>("");
    std::shared_ptr<ButtonWidget> cancel, print;
    std::shared_ptr<ContainerWidget> card;

    [[nodiscard]] bool saving() const { return picked < 0; }
    static std::string name(const PrinterInfo& p) { return {p.name_, ::strnlen(p.name_, sizeof(p.name_))}; }

    void say(const std::string& text, bool bad = false) {
        said->setText(fbx::xkit::tr(text));   // (in the desktop's language)
        said->setColor(bad ? kBad : kDim);
    }

    void build() {
        auto weak = weak_from_this();
        auto again = [weak](int) { if (auto w = weak.lock()) w->arrange(); };
        title->setColor(ThemeRole::Text);
        what->setColor(kDim);
        pages = std::make_shared<SegmentedControlWidget>(std::vector<std::string>{fbx::xkit::tr("All"), fbx::xkit::tr("Only some")}, 0, [weak](int i) {
            if (auto w = weak.lock()) { w->some_pages = i == 1; w->arrange(); }
        });
        paper = std::make_shared<SegmentedControlWidget>(std::vector<std::string>{"A4", fbx::xkit::tr("Letter"), fbx::xkit::tr("Legal"), "A3"}, 0, again, 72.0f);
        color = std::make_shared<SegmentedControlWidget>(std::vector<std::string>{fbx::xkit::tr("Colour"), fbx::xkit::tr("Grey")}, 0);
        sides = std::make_shared<SegmentedControlWidget>(std::vector<std::string>{fbx::xkit::tr("One side"), fbx::xkit::tr("Both sides")}, 0);
        range->setPlaceholder("2-5");
        range->setFixedSize(120, 28);
        range->setBorderRadius(radius::control);
        range->setPadding(5);
        range->setBackgroundColor(ThemeRole::Background);
        range->setAccessibilityLabel(fbx::xkit::tr("Pages to print, for example 2-5"));
        copies->setAccessibilityLabel(fbx::xkit::tr("Copies"));
        range->setOnSubmit([weak](const std::string&) { if (auto w = weak.lock()) w->answer(true); });
        cancel = std::make_shared<ButtonWidget>(fbx::xkit::tr("Cancel"), [weak] { if (auto w = weak.lock()) w->answer(false); });
        print = std::make_shared<ButtonWidget>(fbx::xkit::tr("Print"), [weak] { if (auto w = weak.lock()) w->answer(true); });
        print->setBorderRadius(radius::control);
        print->setBackgroundColor(ThemeRole::AccentFill);
        list->setCrossAxisAlignment(CrossAxisAlignment::Stretch);
        list->setGap(3);
        body->setCrossAxisAlignment(CrossAxisAlignment::Stretch);
        body->setPadding(16);
        body->setGap(10);
        card = std::make_shared<ContainerWidget>(body);
        card->setBackgroundColor(ThemeRole::Background, 0.97f);
        card->setBorderRadius(radius::card);
        card->setVisibility(false);
        arrange();
    }

    std::shared_ptr<Widget> row(const std::string& label, std::vector<std::shared_ptr<Widget>> controls) {
        auto l = std::make_shared<TextWidget>(fbx::xkit::tr(label), textSize(TextRole::Body));
        l->setColor(kText);
        l->setFixedSize(kLabel, 0);
        controls.insert(controls.begin(), l);
        auto r = std::make_shared<FlexRow>(std::move(controls));
        r->setFixedSize(0, 30);
        r->setGap(8);
        r->setCrossAxisAlignment(CrossAxisAlignment::Center);
        return r;
    }

    std::shared_ptr<Widget> printerRow(int i) {
        std::string label = fbx::xkit::tr("Save as PDF"), more;
        if (i >= 0) {
            const auto& p = printers[static_cast<size_t>(i)];
            label = name(p);
            more = std::string(p.description_, ::strnlen(p.description_, sizeof(p.description_)));
            const uint32_t problem = static_cast<size_t>(i) < problems.size() ? problems[static_cast<size_t>(i)] : 0;
            if (problem != 0) more = fbx::xkit::tr(printerProblemWords(problem)) + (more.empty() ? "" : " · " + more);
            else if (p.state_ == 2) more = fbx::xkit::tr("stopped") + (more.empty() ? "" : " · " + more);
        }
        auto a = std::make_shared<TextWidget>(label, textSize(TextRole::Body));
        a->setColor(kText);
        auto b = std::make_shared<TextWidget>(more, textSize(TextRole::Caption));
        b->setColor(kDim);
        b->setFlexGrow(1.0f);
        auto r = std::make_shared<FlexRow>(std::vector<std::shared_ptr<Widget>>{a, b});
        r->setGap(10);
        r->setPadding(6);
        r->setCrossAxisAlignment(CrossAxisAlignment::Center);
        auto weak = weak_from_this();
        auto button = std::make_shared<ButtonWidget>(r, [weak, i] {
            if (auto w = weak.lock()) { w->picked = i; w->chosen = true; w->state(); w->arrange(); }
        });
        button->setFixedSize(0, 30);
        button->setBorderRadius(radius::control);
        if (i == picked) button->setBackgroundColor(ThemeRole::AccentSubtle);
        else             button->setBackgroundColor(kRow);
        button->setAccessibilityLabel(i == picked ? fbx::xkit::trf("{0}, chosen", {label}) : label);
        return button;
    }

    // What there is to say about printers.
    void state() {
        if (!found) return say("Looking for printers…");
        if (printers.empty()) return say("No printer has been set up.");
        if (!saving() && static_cast<size_t>(picked) < problems.size()) {
            const uint32_t p = problems[static_cast<size_t>(picked)];
            if (p == 1) return say("This printer is out of paper. What you print waits until paper is put in.");
            if (p == 2) return say("Paper is stuck in this printer. What you print waits until it's cleared.");
            if (p == 3) return say("A cover of this printer is open. What you print waits until it's closed.");
            if (p == 5) return say("This printer is out of ink or toner. What you print waits until it's replaced.");
            if (p == 7) return say("This printer needs attention: look at its own screen.");
        }
        if (!saving() && printers[static_cast<size_t>(picked)].state_ == 2)
            return say("This printer isn't answering, or has stopped. What you print waits for it, up to ten minutes.");
        say("");
    }

    // (Only what applies is in the window: something hidden would leave its room empty.)
    void arrange() {
        list->clearChildren();
        for (int i = -1; i < static_cast<int>(printers.size()); ++i) list->addChild(printerRow(i));
        const float rows = static_cast<float>(std::min<size_t>(printers.size() + 1, 4));
        scroll->setFixedSize(0, rows * 33 - 3);
        body->clearChildren();
        float tall = 2 * 16;
        auto add = [&](const std::shared_ptr<Widget>& w, float h) {
            body->addChild(w);
            tall += h + (body->children().size() > 1 ? 10 : 0);
        };
        add(title, 24);
        add(what, 17);
        add(scroll, rows * 33 - 3);
        title->setFixedSize(0, 24); what->setFixedSize(0, 17); said->setFixedSize(0, 17);
        if (!said->text().empty()) add(said, 17);
        if (!saving()) add(row("Copies", {copies}), 30);
        if (ask.pages_ != 1) {
            std::vector<std::shared_ptr<Widget>> c{pages};
            if (some_pages) c.push_back(range);
            add(row("Pages", std::move(c)), 30);
        }
        if (!saving() || !ask.own_pages_) add(row("Paper", {paper}), 30);   // (a PDF saved keeps its own)
        if (!saving()) {
            add(row("Colour", {color}), 30);
            add(row("Sides", {sides}), 30);
        }
        print->setText(fbx::xkit::tr(saving() ? "Save…" : "Print"));
        auto buttons = std::make_shared<FlexRow>(std::vector<std::shared_ptr<Widget>>{
            std::make_shared<Spacer>(1, 1, true), cancel, std::make_shared<Spacer>(10, 1), print});
        buttons->setFixedSize(0, 34);
        add(buttons, 34);
        card->setFixedSize(kWide, tall);
    }

    void show(const PrintShow& s) {
        ask = s;
        printers.clear();
        picked = -1;
        chosen = some_pages = found = running = false;
        const std::string doc(s.title_, ::strnlen(s.title_, sizeof(s.title_))), app(s.app_, ::strnlen(s.app_, sizeof(s.app_)));
        std::string count = s.pages_ > 0 ? ", " + fbx::xkit::trf(s.pages_ == 1 ? "{0} page" : "{0} pages", {std::to_string(s.pages_)}) : "";
        what->setText((doc.empty() ? fbx::xkit::tr("A document") : shortName(doc)) + count + (app.empty() ? "" : " · " + fbx::xkit::trf("from {0}", {fbx::xkit::tr(app)})));
        copies->setValue(1);
        pages->setSelected(0);
        range->setText("");
        paper->setSelected(s.paper_ == 0 ? 1 : s.paper_ == 1 ? 0 : static_cast<int>(std::min(s.paper_, 3u)));
        color->setSelected(s.color_ == 1);
        sides->setSelected(s.duplex_ != 0);
        state();
        arrange();
        letGo();
        card->setVisibility(true);
        ++looked;
        look(0);
    }

    static std::string shortName(const std::string& s) {
        if (s.size() <= 44) return s;
        size_t n = 42;
        while (n > 0 && (s[n] & 0xC0) == 0x80) --n;
        return s.substr(0, n) + "…";
    }

    void look(uint32_t page) {
        if (!g_shell_xbus) return;
        g_shell_xbus->Call("com.freebsdx.Print", static_cast<uint32_t>(PrintSpoolerOpcode::ListPrinters),
                           {reinterpret_cast<const uint8_t*>(&page), sizeof(page)},
                           [weak = weak_from_this(), page, now = looked](const XBusMessage& m) {
                               PrinterListPage p{};
                               std::memcpy(&p, m.payload_, sizeof(p));
                               if (auto w = weak.lock(); w && w->looked == now) w->got(page, p);
                           });
    }

    void got(uint32_t page, const PrinterListPage& p) {
        running = p.running_ != 0;
        if (p.count_ > 0) { printers.push_back(p.printer_); problems.push_back(p.problem_); }
        if (p.count_ > 0 && page + 1 < p.total_ && page < 63) return look(page + 1);
        found = true;
        const std::string last(ask.printer_, ::strnlen(ask.printer_, sizeof(ask.printer_)));
        if (!chosen)
            for (size_t i = 0; i < printers.size(); ++i)
                if (last == "?" ? printers[i].is_default_ != 0 : name(printers[i]) == last) picked = static_cast<int>(i);
        state();
        arrange();
    }

    void answer(bool yes) {
        if (!card->isVisible()) return;
        PrintAnswer a{};
        a.id_ = ask.id_;
        if (yes) {
            if (some_pages && ask.pages_ != 1 && !parsePageRange(range->text(), ask.pages_, a.from_, a.to_)) {
                say(ask.pages_ > 0 ? fbx::xkit::trf("Which pages? For example 2-5. There are {0}.", {std::to_string(ask.pages_)})
                                   : fbx::xkit::tr("Which pages? For example 3, or 2-5."), true);
                return arrange();
            }
            a.print_ = 1;
            if (!saving()) std::strncpy(a.printer_, name(printers[static_cast<size_t>(picked)]).c_str(), sizeof(a.printer_) - 1);
            a.copies_ = static_cast<uint32_t>(copies->value());
            static constexpr PrintPaper kPapers[] = {PrintPaper::A4, PrintPaper::Letter, PrintPaper::Legal, PrintPaper::A3};
            a.paper_ = static_cast<uint32_t>(kPapers[std::clamp(paper->selected(), 0, 3)]);
            a.color_ = color->selected() == 1;
            a.duplex_ = sides->selected() == 1;
        }
        card->setVisibility(false);
        letGo();
        if (g_shell_xbus)
            g_shell_xbus->Call("com.freebsdx.Print", static_cast<uint32_t>(PrintSpoolerOpcode::Answer),
                               {reinterpret_cast<const uint8_t*>(&a), sizeof(a)}, nullptr);
    }
};

}  // namespace

std::shared_ptr<Widget> buildPrintWindow() {
    static std::shared_ptr<PrintWindow> window;
    window = std::make_shared<PrintWindow>();
    window->build();
    g_show_print = [](const PrintShow& s) { window->show(s); };
    g_cancel_print = [] {
        if (!window->card->isVisible()) return false;
        window->answer(false);
        return true;
    };
    return window->card;
}
