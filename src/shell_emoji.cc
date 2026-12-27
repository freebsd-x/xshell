// The emoji window (Super+.): emoji by group, those used lately, common symbols, and a
// search, in English or Korean. One chosen is typed into the app that was being typed in;
// where nothing takes it, it's on the clipboard.
#include "shell_helpers.h"
#include "shell_panels.h"
#include "xkit/application.h"
#include "xkit/theme.h"
#include "xshell/shell_sandbox.h"
#include "shared/icons.h"
#include "shared/personal_data.h"
#include "shared/settings_index.h"
#include "xrender/font_manager.h"
#include "xrender/text_shaper.h"

#include <algorithm>
#include <array>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

using namespace fbx::xkit;
using namespace fbx::shared;
namespace personal = fbx::shared::personal;

namespace {

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wc23-extensions"
constexpr char kList[] = {
#embed "../data/emoji.txt"
};
#pragma clang diagnostic pop

using Widgets = std::vector<std::shared_ptr<Widget>>;
const Color kNone = kTransparent, kChosen = shellTheme().pressed, kWhite = shellTheme().text, kDim = shellTheme().textSecondary;
constexpr int kAcross = 9;
constexpr size_t kRecent = 36, kMost = 180;      // kept; shown of what a search finds

struct Emoji {
    std::string_view sign, name;
    std::string find;                            // everything it's called, folded, between '|'
};
struct Group { std::string_view name; size_t from = 0, to = 0; };

// How each group is shown on its tab.
constexpr std::pair<std::string_view, const char*> kTabs[] = {
    {"Smileys", ICON_SMILE}, {"People", ICON_PERSON}, {"Nature", ICON_LEAF}, {"Food", ICON_COFFEE}, {"Travel", ICON_AIRPLANE},
    {"Activities", ICON_GAMEPAD}, {"Objects", ICON_BULB}, {"Signs", ICON_HEART}, {"Flags", ICON_FLAG}, {"Symbols", "Ω"},
};

// Whether there's a font that draws it, as one sign.
bool drawable(std::string_view sign) {
    auto* text = fbx::xrender::FontManager::getFace();
    auto* emoji = fbx::xrender::FontManager::getEmojiFace();
    if (!text) return false;
    const auto g = fbx::xrender::TextShaper::getInstance().shapeText(std::string(sign), text->hb_font_, text->face_id_,
                                                                    emoji ? emoji->hb_font_ : nullptr, emoji ? emoji->face_id_ : 0);
    return std::ranges::count_if(g, [](const auto& x) { return x.x_advance_ > 0; }) == 1 &&
           std::ranges::none_of(g, [](const auto& x) { return x.glyph_index_ == 0; });
}

struct Picker {
    std::shared_ptr<TextInputWidget> input = std::make_shared<TextInputWidget>();
    std::shared_ptr<FlexColumn> grid = std::make_shared<FlexColumn>(Widgets{}), window;
    std::shared_ptr<ScrollViewWidget> scroll;
    std::shared_ptr<TextWidget> heading = std::make_shared<TextWidget>("", textSize(TextRole::Body)), says = std::make_shared<TextWidget>("", textSize(TextRole::Body));
    std::vector<std::shared_ptr<ButtonWidget>> tabs;

    std::vector<Emoji> all;
    std::vector<Group> groups;
    std::vector<std::string> recent;
    size_t group = 0;                            // 0: those used lately; then groups[group - 1]
    std::string typed;
    struct Cell { std::shared_ptr<ButtonWidget> shown; std::string sign, name; };
    std::vector<Cell> cells;
    size_t chosen = 0;
    bool marked = false;                         // whether `chosen` is lit: Enter in the field is its

    // The list, when the window is first opened.
    void read() {
        if (!all.empty()) return;
        std::string_view text(kList, sizeof(kList));
        while (!text.empty()) {
            const size_t end = std::min(text.find('\n'), text.size());
            std::string_view line = text.substr(0, end);
            text.remove_prefix(std::min(end + 1, text.size()));
            if (line.empty() || line[0] == ';') continue;
            if (line.starts_with("# ")) {
                groups.push_back({line.substr(2), all.size(), all.size()});
                continue;
            }
            const size_t a = line.find('\t'), b = line.find('\t', a + 1);
            if (b == line.npos || groups.empty()) continue;
            Emoji e{line.substr(0, a), line.substr(a + 1, b - a - 1), {}};
            if (!drawable(e.sign)) continue;
            e.find = find::folded(std::string(e.name) + "|" + std::string(line.substr(b + 1)));
            all.push_back(std::move(e));
            groups.back().to = all.size();
        }
        std::istringstream kept(fbx::xshell::sandbox::readState("recent-emoji"));
        for (std::string l; recent.size() < kRecent && std::getline(kept, l);)
            if (named(l)) recent.push_back(l);
    }
    const Emoji* named(std::string_view sign) const {
        const auto it = std::ranges::find(all, sign, &Emoji::sign);
        return it == all.end() ? nullptr : &*it;
    }

    void opened() {
        read();
        typed.clear();
        input->setText("");
        say("");
        pick(recent.empty() ? 1 : 0);
    }

    void pick(size_t which) {
        group = which;
        if (!typed.empty()) { typed.clear(); input->setText(""); }
        show();
    }

    void show() {
        std::vector<const Emoji*> what;
        const std::string want = find::folded(typed);
        if (!want.empty()) {
            heading->setText(fbx::xkit::tr("Found"));
            std::vector<std::pair<int, const Emoji*>> found;
            for (const Emoji& e : all) if (const int m = matches(want, e)) found.emplace_back(m, &e);
            std::ranges::stable_sort(found, [](const auto& a, const auto& b) { return a.first > b.first; });
            for (const auto& [_, e] : found) if (what.size() < kMost) what.push_back(e);
        } else if (group == 0) {
            heading->setText(fbx::xkit::tr("Used lately"));
            for (const std::string& s : recent) if (const Emoji* e = named(s)) what.push_back(e);
        } else {
            const Group& g = groups[group - 1];
            heading->setText(fbx::xkit::tr(g.name));
            for (size_t i = g.from; i < g.to; ++i) what.push_back(&all[i]);
        }
        for (size_t i = 0; i < tabs.size(); ++i) tabs[i]->setBackgroundColor(want.empty() && i == group ? kChosen : kNone);

        grid->clearChildren();
        cells.clear();
        chosen = 0;
        marked = false;
        std::shared_ptr<FlexRow> row;
        for (const Emoji* e : what) {
            if (cells.size() % kAcross == 0) {
                row = std::make_shared<FlexRow>(Widgets{});
                row->setGap(2);
                grid->addChild(row);
            }
            auto sign = std::make_shared<TextWidget>(std::string(e->sign), textSize(TextRole::LargeTitle));
            sign->setColor(kWhite);
            auto b = std::make_shared<ButtonWidget>(sign, [this, at = cells.size()] { choose(at); });
            b->setFixedSize(42, 42);
            b->setPadding(0);
            b->setBorderRadius(radius::control);
            b->setBackgroundColor(kNone);
            b->setAccessibilityLabel(std::string(e->name));
            row->addChild(b);
            cells.push_back({b, std::string(e->sign), std::string(e->name)});
        }
        if (cells.empty()) {
            auto none = std::make_shared<TextWidget>(fbx::xkit::tr(want.empty() ? "What you choose comes here." : "Nothing is called that."), 13.0f);
            none->setColor(kDim);
            none->setMargin(20, 0, 0, 8);
            grid->addChild(none);
        }
        scroll->scrollToTop();
        // Enter in the field takes the first one found.
        if (!want.empty() && !cells.empty()) mark(0, false);
        XApplication::requestFrame();
    }
    // Every word of it begins one of the emoji's names.
    static int matches(const std::string& want, const Emoji& e) {
        if (want == e.sign) return 100;
        const std::string_view name = std::string_view(e.find).substr(0, e.find.find('|'));
        if (name == want) return 90;
        const auto begins = [&](std::string_view in, std::string_view w) {
            for (size_t p = in.find(w); p != in.npos; p = in.find(w, p + 1))
                if (p == 0 || in[p - 1] == ' ' || in[p - 1] == '|' || in[p - 1] == '-') return true;
            return false;
        };
        bool in_name = true, at_all = true;
        for (size_t p = 0; p < want.size();) {
            const size_t end = std::min(want.find(' ', p), want.size());
            if (end > p) {
                const auto w = std::string_view(want).substr(p, end - p);
                in_name = in_name && begins(name, w);
                at_all = at_all && begins(e.find, w);
            }
            p = end + 1;
        }
        return in_name ? (name.starts_with(want) ? 80 : 70) : !at_all ? 0 : ("|" + e.find + "|").find("|" + want + "|") != std::string::npos ? 60 : 40;
    }

    void mark(size_t i, bool speak) {
        if (i >= cells.size()) return;
        cells[chosen].shown->setBackgroundColor(kNone);
        chosen = i;
        marked = true;
        cells[i].shown->setBackgroundColor(kChosen);
        say(cells[i].name);
        if (!speak) return;
        (void)XApplication::reveal(cells[i].shown);
        XApplication::announce(cells[i].name);
        XApplication::requestFrame();
    }
    // The arrow keys. (The first press shows where they are.) One thing's lit, by them or by
    // Tab, and Enter is that one's: they take the keyboard back to the field.
    void move(int dx, int dy) {
        if (cells.empty()) return;
        const bool any = marked;
        if (const auto on = XApplication::getFocusedElement(); !on || on->sourceWidget() != input) (void)XApplication::focusWidget(input);
        else XApplication::requestFocus(on);         // (Tab goes on from there, not from what was clicked)
        const auto to = static_cast<ptrdiff_t>(chosen) + dx + dy * kAcross;
        mark(!any ? 0 : to < 0 || to >= static_cast<ptrdiff_t>(cells.size()) ? chosen : static_cast<size_t>(to), true);
    }
    // Tab went on: the mark goes, but in the field, with something looked for, Enter takes the first.
    void tabbed() {
        const auto on = XApplication::getFocusedElement();
        if (on && on->sourceWidget() == input && !typed.empty() && !cells.empty()) { mark(chosen, false); return; }
        if (chosen < cells.size()) cells[chosen].shown->setBackgroundColor(kNone);
        if (std::exchange(marked, false)) say("");
        XApplication::requestFrame();
    }
    void say(const std::string& s) { says->setText(s); }

    void choose(size_t i) {
        if (i >= cells.size() || !g_shell_xbus) return;
        mark(i, false);
        ImType t{};
        personal::put(t.text_, cells[i].sign);
        g_shell_xbus->Call("com.freebsdx.InputMethod", static_cast<uint32_t>(ImOpcode::Type), {reinterpret_cast<const uint8_t*>(&t), sizeof(t)},
            [this, sign = cells[i].sign, name = cells[i].name](const XBusMessage& m) {
                uint32_t typed_it = 0;
                std::memcpy(&typed_it, m.payload_, sizeof(typed_it));
                if (typed_it) { remember(sign); XApplication::announce(name); return; }
                // No text field there (or one for a password, which is nobody's business:
                // it isn't kept as used).
                struct { char text[252]; uint8_t pad[4]; } c{};
                personal::put(c.text, sign);
                g_shell_xbus->Call("com.freebsdx.Clipboard", 0x01, {reinterpret_cast<const uint8_t*>(&c), sizeof(c)}, nullptr);
                say(fbx::xkit::tr("Copied: paste it where you want it."));
                XApplication::announce(fbx::xkit::tr("Copied"));
                XApplication::requestFrame();
            });
    }
    void remember(const std::string& sign) {
        std::erase(recent, sign);
        recent.insert(recent.begin(), sign);
        if (recent.size() > kRecent) recent.resize(kRecent);
        std::string kept;
        for (const auto& r : recent) kept += r + "\n";
        (void)fbx::xshell::sandbox::writeState("recent-emoji", kept);
    }
};

}  // namespace

EmojiWidgets buildEmoji() {
    auto* p = new Picker;                        // (as long as the desktop runs)
    p->input->setPlaceholder(ICON_SEARCH "  " + fbx::xkit::tr("Search emoji and symbols…"));
    p->input->setFixedSize(0, 36);
    p->input->setFontSize(textSize(TextRole::Subtitle));
    p->input->setOnChanged([p](const std::string& t) { p->typed = t; p->show(); });
    p->input->setOnSubmit([p](const std::string&) { if (p->marked) p->choose(p->chosen); });

    auto tabs = std::make_shared<FlexRow>(Widgets{});
    tabs->setMainAxisAlignment(MainAxisAlignment::SpaceBetween);
    const auto tab = [&](const char* sign, std::string_view name) {
        auto t = std::make_shared<TextWidget>(sign, textSize(TextRole::Subtitle));
        t->setColor(kWhite);
        auto b = std::make_shared<ButtonWidget>(t, [p, at = p->tabs.size()] { p->pick(at); });
        b->setFixedSize(34, 32);
        b->setPadding(0);
        b->setBorderRadius(radius::control);
        b->setBackgroundColor(kNone);
        b->setAccessibilityLabel(fbx::xkit::tr(name));
        tabs->addChild(b);
        p->tabs.push_back(b);
    };
    tab(ICON_CLOCK, "Used lately");
    for (const auto& [name, sign] : kTabs) tab(sign, name);

    p->heading->setColor(kDim);
    p->heading->setFontWeight(600);
    p->heading->setMargin(0, 0, 0, 4);
    p->says->setColor(kDim);
    p->says->setFixedSize(0, 18);
    p->grid->setGap(2);
    p->scroll = std::make_shared<ScrollViewWidget>(p->grid);
    p->scroll->setFlexGrow(1.0f);
    p->window = std::make_shared<FlexColumn>(Widgets{p->input, tabs, p->heading, p->scroll, p->says});
    p->window->setGap(10);
    p->window->setCrossAxisAlignment(CrossAxisAlignment::Stretch);
    p->window->setBackgroundColor(ThemeRole::Background, 0.97f);
    p->window->setBorderRadius(radius::card);
    p->window->setPadding(16);
    p->window->setFixedSize(440, 470);
    p->window->setStackAnchor(StackAnchor::BottomRight);
    p->window->setMargin(0, 14, 76, 0);          // over the taskbar
    p->window->setVisibility(false);
    return {p->window, p->input, [p] { p->opened(); }, [p](int dx, int dy) { p->move(dx, dy); }, [p] { p->tabbed(); }};
}
