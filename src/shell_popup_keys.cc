// The shell's popups and the keyboard: while one that's used from the keyboard is open the
// shell has the keyboard; each opens ready to type in; Esc closes the topmost; arrows move
// in Start, search, emoji, snap layouts and the widgets board. And, each frame, the
// taskbar following the theme and the Start button lit. (Moved out of main() as it was.)
#include "shell_popup_keys.h"
#include "xkit/application.h"
#include "xkit/overlay.h"
#include <algorithm>
#include <utility>

void installPopupKeys(ShellContext& ctx, const PopupKeys& k) {
    const auto& start = k.start; auto behind = k.behind; auto search_for = k.search_for; const auto& emoji = k.emoji;
    const auto& search = k.search; auto search_portal = search.window; auto search_input = search.input;
    auto action_center = k.action_center; const auto qs_panel = ctx.quick.window;
    auto fc_overlay = k.fc.overlay; auto fc_save_mode = k.fc.save_mode; auto fc_save_field = k.fc.save_field;
    auto fc_list = k.fc.list; auto fc_cancel_btn = k.fc.cancel_btn;
    auto fc_path_field = k.fc.path_field; auto fc_find_field = k.fc.find_field;
    auto taskbar = k.taskbar; auto start_row = k.start_row; auto start_btn = k.start_btn; auto start_place = k.start_place;
    auto logo_on_dark = k.logo_on_dark; auto logo_on_light = k.logo_on_light;
    const auto& bar = k.bar; const auto& capture = k.capture; const auto& snap = k.snap;
    const auto& kb_popups = k.kb_popups; const auto& esc_order = k.esc_order;
    auto grabbed = std::make_shared<bool>(false);
    auto search_was_open = std::make_shared<bool>(false);
    auto emoji_was_open = std::make_shared<bool>(false);
    auto fc_was_open = std::make_shared<bool>(false);
    // Taskbar theme state: design colours of its items, and the theme last applied.
    auto tb_design = std::make_shared<taskbar_theme::DesignMap>();
    auto tb_applied_dark = std::make_shared<int>(-1);   // -1: not yet applied
    // The three that open from the taskbar: one at a time.
    auto open_panel = std::make_shared<std::shared_ptr<Widget>>();
    XApplication::setOnFrame([quick = ctx.quick, calendar = ctx.calendar, start, behind, open_panel, qs_panel, search_for, kb_popups, grabbed, emoji, emoji_was_open, search_was_open, search_portal, search_input, search, action_center,
                              fc_was_open, fc_overlay, fc_save_mode, fc_save_field, fc_list,
                              taskbar, start_row, start_btn, start_place, start_lit = std::make_shared<int>(-1), logo_on_dark, logo_on_light, bar, capture,
                              tb_design, tb_applied_dark, snap, board = ctx.widgets]() {
        bar.frame();
        board.frame();
        snap.frame();
        capture.frame();
        for (const std::shared_ptr<Widget>& w : {start.window, quick.window, std::shared_ptr<Widget>(action_center), board.window}) {
            if (!w->isVisible() || w == *open_panel) continue;
            if (*open_panel) (*open_panel)->setVisibility(false);
            *open_panel = w;
            if (w == start.window) { start.opened(); (void)XApplication::focusWidget(start.input); }
            else if (w == quick.window) quick.opened();
            else if (w == board.window) { board.opened(); break; }    // (it comes in from the left)
            else calendar.opened();
            slideUp(w);
            break;
        }
        if (*open_panel && !(*open_panel)->isVisible()) open_panel->reset();
        behind->setVisibility(*open_panel != nullptr);
        quick.frame();
        // The taskbar follows the theme. Re-applied every frame in the light
        // theme (items such as window chips are rebuilt with dark-design
        // colours), once on the switch back to dark.
        const bool dark = g_shell_dark;
        const bool switched = *tb_applied_dark != static_cast<int>(dark);
        if (switched || !dark) {
            for (const auto& item : taskbar->children()) taskbar_theme::apply(item, dark, *tb_design);
            taskbar_theme::prune(*tb_design);
        }
        if (switched)   // the bar's own glass
            taskbar->setBackgroundColor(dark ? withAlpha(shellTheme().background, 0.88f)
                                             : withAlpha(ThemeManager::getInstance().theme(false).background, 0.88f));
        if (switched) {
            start_row->clearChildren();
            start_row->addChild(dark ? logo_on_dark : logo_on_light);
            *tb_applied_dark = static_cast<int>(dark);
        }
        {   // The start button lit (taskbar_theme::startLit); after the theme pass, which
            // would take its fill for a design colour.
            float px = 0, py = 0;
            XApplication::cursorPosition(px, py);
            const auto lit = taskbar_theme::startLit(start.window->isVisible(), start_place->under(px, py));
            if (static_cast<int>(lit) != *start_lit || !dark) {
                if (lit == taskbar_theme::StartLit::Open) start_btn->setBackgroundColor(ThemeRole::AccentSubtle);
                else start_btn->setBackgroundColor(lit == taskbar_theme::StartLit::None ? kTransparent
                                                   : ThemeManager::getInstance().theme(dark).pressed);
                if (static_cast<int>(lit) != *start_lit) XApplication::requestFrame();
                *start_lit = static_cast<int>(lit);
            }
        }

        // (A menu too: its arrows, Enter and Esc. And a question: Start closes before it asks
        // about uninstalling, and the keys went to the window behind until it was clicked.)
        const auto& over = OverlayManager::instance().overlays();
        const bool want = std::any_of(kb_popups.begin(), kb_popups.end(),
                                      [](const auto& w) { return w && w->isVisible(); }) ||
                          std::any_of(over.begin(), over.end(), [](const OverlaySpec& o) { return o.menu || o.modal; });
        if (want != *grabbed && g_shell_xbus) {
            *grabbed = want;
            uint32_t on = want ? 1u : 0u;
            g_shell_xbus->Call("com.freebsdx.Shell", static_cast<uint32_t>(ShellOpcode::KeyboardGrab),
                               {reinterpret_cast<const uint8_t*>(&on), sizeof(on)}, nullptr);
        }
        const bool search_open = search_portal->isVisible();
        if (search_open && !*search_was_open) {
            search.opened();
            (void)XApplication::focusWidget(search_input);
            if (!search_for->empty()) {
                search_input->setText(std::exchange(*search_for, {}));
                if (search_input->onChange()) search_input->onChange()(search_input->text());
            }
        }
        if (!search_open && *search_was_open) search.closed();
        noticesLookedAt(action_center->isVisible());
        *search_was_open = search_open;
        const bool emoji_open = emoji.window->isVisible();
        if (emoji_open && !*emoji_was_open) { emoji.opened(); (void)XApplication::focusWidget(emoji.input); }
        *emoji_was_open = emoji_open;
        // The picker opens ready for the keyboard: the name field when
        // saving; for opening, Tab goes from Back into the files.
        const bool fc_open = fc_overlay->isVisible();
        if (fc_open && !*fc_was_open) {
            if (*fc_save_mode) (void)XApplication::focusWidget(fc_save_field);
            else               (void)XApplication::focusWidget(fc_list);
        }
        *fc_was_open = fc_open;
    });
    // Esc closes the topmost open popup (not the permission / Time's-up
    // cards: those need an answer) and cancels the file chooser. In search, ↓ / ↑
    // move through the results (Enter opens one).
    XApplication::setOnShortcut([cards = k.cards, esc_order, start, emoji, search_portal, search, fc_overlay, fc_cancel_btn, fc_path_field, fc_find_field, capture, snap, board = ctx.widgets](const InputMessage& in) {
        if (in.type_ != InputEventType::KeyPress || in.value_b_ == 0 || (in.modifiers_ & (2u | 4u | 8u)))
            return false;
        // Tab goes to a card's answers, not the taskbar's buttons under it; Enter or Space gives
        // the one it's on, and with none chosen does nothing.
        if (in.value_a_ == 15)
            for (const auto& w : cards)
                if (w->isVisible()) return XApplication::moveFocusWithin(w, (in.modifiers_ & 1u) == 0);
        // And in an open panel it stays there, from its first: it went to the taskbar's buttons
        // under it. (Something asked over it has it: xkit's own.)
        if (in.value_a_ == 15 && OverlayManager::question(OverlayManager::instance().overlays()) < 0) {
            if (fc_overlay->isVisible()) return XApplication::moveFocusWithin(fc_overlay, (in.modifiers_ & 1u) == 0);
            for (const auto& w : esc_order)
                if (w && w->isVisible()) {
                    const bool moved = XApplication::moveFocusWithin(w, (in.modifiers_ & 1u) == 0);
                    if (w == start.window) start.tabbed();
                    else if (w == emoji.window) emoji.tabbed();
                    else if (w == board.window) board.tabbed();
                    return moved;
                }
        }
        // The picker, with the keys in its list or on a button: a letter typed goes to the filter,
        // and "/" or "~" begins a path, as in Files. (One had to click the field first.)
        if (fc_overlay->isVisible() && OverlayManager::question(OverlayManager::instance().overlays()) < 0 &&
            static_cast<uint32_t>(in.char_value_) > 32 && static_cast<uint32_t>(in.char_value_) != 127) {
            const auto focused = XApplication::getFocusedElement();
            const bool in_a_field = focused && focused->getRenderNode() && focused->getRenderNode()->cursor() == CursorShape::Text;
            if (!in_a_field) {
                const bool path = in.char_value_ == '/' || in.char_value_ == '~';
                (void)XApplication::focusWidget(path ? fc_path_field : fc_find_field);
                if (path) fc_path_field->selectAll();
                return false;               // (the key itself is the field's now)
            }
        }
        constexpr int kEsc = 1, kUp = 103, kDown = 108, kLeft = 105, kRight = 106, kEnter = 28, kPadEnter = 96, kMenu = 127, kF10 = 68;
        // The widgets board: arrows between widgets, Enter opens one, Menu (Shift+F10) its menu.
        if ((in.value_a_ == kUp || in.value_a_ == kDown || in.value_a_ == kLeft || in.value_a_ == kRight) &&
            board.move(in.value_a_ == kLeft ? -1 : in.value_a_ == kRight ? 1 : 0, in.value_a_ == kUp ? -1 : in.value_a_ == kDown ? 1 : 0))
            return true;
        if ((in.value_a_ == kEnter || in.value_a_ == kPadEnter) && board.enter()) return true;
        if ((in.value_a_ == kMenu || (in.value_a_ == kF10 && (in.modifiers_ & 1u))) && board.menu()) return true;
        if (in.value_a_ == kEsc) {
            if (capture.cancel()) return true;
            if (snap.cancel()) return true;
            if (fc_overlay->isVisible()) { fc_cancel_btn->click(); return true; }
            if (g_cancel_print && g_cancel_print()) return true;
            for (const auto& w : esc_order)
                if (w && w->isVisible()) { w->setVisibility(false); return true; }
            return false;
        }
        if ((in.value_a_ == kUp || in.value_a_ == kDown || in.value_a_ == kLeft || in.value_a_ == kRight) &&
            snap.move(in.value_a_ == kLeft ? -1 : in.value_a_ == kRight ? 1 : 0, in.value_a_ == kUp ? -1 : in.value_a_ == kDown ? 1 : 0))
            return true;
        if ((in.value_a_ == kEnter || in.value_a_ == kPadEnter) && snap.enter()) return true;
        if (emoji.window->isVisible() && (in.value_a_ == kUp || in.value_a_ == kDown || in.value_a_ == kLeft || in.value_a_ == kRight)) {
            emoji.move(in.value_a_ == kLeft ? -1 : in.value_a_ == kRight ? 1 : 0, in.value_a_ == kUp ? -1 : in.value_a_ == kDown ? 1 : 0);
            return true;
        }
        if (start.window->isVisible() && (in.value_a_ == kUp || in.value_a_ == kDown || in.value_a_ == kLeft || in.value_a_ == kRight)) {
            start.move(in.value_a_ == kLeft ? -1 : in.value_a_ == kRight ? 1 : 0, in.value_a_ == kUp ? -1 : in.value_a_ == kDown ? 1 : 0);
            return true;
        }
        if ((in.value_a_ == kDown || in.value_a_ == kUp) && search_portal->isVisible()) {
            search.move(in.value_a_ == kDown);
            return true;
        }
        return false;
    });
}
