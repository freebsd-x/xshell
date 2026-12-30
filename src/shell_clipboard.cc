// The clipboard history (Super+V): past copies, and a toolbar that changes the one tapped.
// Its list and Clear are wired in the XBus handler. (Moved out of main.cc as it was.)
#include "shell_panels.h"
#include "shared/letter_case.h"
#include "shared/icons.h"
#include "shared/personal_data.h"
#include <algorithm>
#include <cctype>
#include <cstring>
#include <functional>

namespace {
uint32_t chosen_id = 0;                 // the entry tapped last: here there's only its beginning

// The entry's whole text onto the clipboard, from where it's kept; then `then` if it's there still, else `gone`.
void copyEntry(uint32_t id, std::function<void()> then = {}, std::function<void()> gone = {}) {
    if (!g_shell_xbus) return;
    ClipHistoryIdRequest req{};
    req.id_ = id;
    g_shell_xbus->Call("com.freebsdx.ClipboardHistory", static_cast<uint32_t>(ClipboardHistoryOpcode::Copy), {reinterpret_cast<const uint8_t*>(&req), sizeof(req)},
                       [then = std::move(then), gone = std::move(gone)](const XBusMessage& m) {
        ClipHistoryStatusResponse done{};
        std::memcpy(&done, m.payload_, sizeof(done));
        if (const auto& next = done.success_ ? then : gone) next();
    });
}
}  // namespace

ClipboardWidgets buildClipboardHistory() {
    // ── Clipboard History Overlay ─────────────────────────────────────────────
    // Toggled by Super+V (InputEventType::ClipboardHistoryToggle).
    // Shows last 30 clipboard entries; click-to-repaste sets clipboard + dismisses.

    auto ch_entries = std::make_shared<std::vector<std::pair<uint32_t, std::string>>>(); // {id, text}
    auto ch_list_col_ptr = std::make_shared<std::shared_ptr<Widget>>(nullptr);

    auto ch_panel_col = std::make_shared<FlexColumn>();
    ch_panel_col->setGap(0);

    // Header
    auto ch_hdr = std::make_shared<FlexRow>();
    ch_hdr->setPadding(14);
    ch_hdr->setGap(8);

    auto ch_title = std::make_shared<TextWidget>(fbx::xkit::tr("Clipboard History"), textSize(TextRole::Subtitle));
    ch_title->setColor(ThemeRole::Text);
    ch_title->setFlexGrow(1.0f);
    ch_hdr->addChild(ch_title);

    // "Clear All" button placeholder — wired after xbus is available
    auto ch_clear_btn = std::make_shared<ButtonWidget>(fbx::xkit::tr("Clear"));
    ch_clear_btn->setFixedSize(52, 26);
    ch_clear_btn->setFontSize(textSize(TextRole::Body));
    ch_clear_btn->setBackgroundColor(ThemeRole::DangerFill);
    ch_hdr->addChild(ch_clear_btn);

    ch_panel_col->addChild(ch_hdr);

    auto ch_divider = std::make_shared<DividerWidget>();
    ch_panel_col->addChild(ch_divider);

    // Transform toolbar — operates on the last-tapped clipboard entry
    auto ch_selected_text = std::make_shared<std::string>();
    auto ch_xform_status  = std::make_shared<TextWidget>("", textSize(TextRole::Caption));
    ch_xform_status->setColor(ThemeRole::Success);

    auto make_xform_btn = [&](const std::string& label,
                              std::function<std::string(std::string)> fn) {
        auto btn = std::make_shared<ButtonWidget>(label,
            [ch_selected_text, ch_xform_status, fn = std::move(fn)]() {
                if (ch_selected_text->empty()) {
                    ch_xform_status->setText(fbx::xkit::tr("Tap an entry first"));
                    return;
                }
                copyEntry(chosen_id, [ch_xform_status, fn] {
                    if (!g_shell_xbus) return;
                    Clipboard::getString(*g_shell_xbus, [ch_xform_status, fn](const std::string& whole) {
                        if (whole.empty() || !g_shell_xbus) return;
                        Clipboard::setString(*g_shell_xbus, fn(whole));
                        ch_xform_status->setText(ICON_CHECK " " + fbx::xkit::tr("Copied"));
                    });
                }, [ch_selected_text, ch_xform_status] {          // (cleared, or thirty copied since)
                    ch_selected_text->clear();
                    ch_xform_status->setText(fbx::xkit::tr("Tap an entry first"));
                });
            });
        btn->setFixedSize(0, 26);   // (as wide as its words: Korean ones are longer)
        btn->setPadding(8);
        btn->setFontSize(textSize(TextRole::Caption));
        btn->setBackgroundColor(ThemeRole::Surface);
        return btn;
    };

    auto ch_upper_btn = make_xform_btn("UPPER", [](const std::string& s) {
        return fbx::shared::upperCase(s); });
    auto ch_lower_btn = make_xform_btn("lower", [](const std::string& s) {
        return fbx::shared::lowerCase(s); });
    auto ch_title_btn = make_xform_btn(fbx::xkit::tr("Title Case"), [](const std::string& s) {
        return fbx::shared::titleCase(s);
    });
    auto ch_trim_btn = make_xform_btn(fbx::xkit::tr("Trim"), [](std::string s) {
        auto l = s.find_first_not_of(" \t\n\r");
        auto r = s.find_last_not_of(" \t\n\r");
        return (l == std::string::npos) ? std::string{} : s.substr(l, r - l + 1);
    });

    auto ch_xform_row = std::make_shared<FlexRow>(std::vector<std::shared_ptr<Widget>>{
        ch_upper_btn, std::make_shared<Spacer>(4, 1),
        ch_lower_btn, std::make_shared<Spacer>(4, 1),
        ch_title_btn, std::make_shared<Spacer>(4, 1),
        ch_trim_btn,  std::make_shared<Spacer>(8, 1),
        ch_xform_status
    });
    ch_xform_row->setPadding(8);
    ch_xform_row->setBackgroundColor(ThemeRole::Background);
    ch_panel_col->addChild(ch_xform_row);
    ch_panel_col->addChild(std::make_shared<DividerWidget>());

    auto ch_list_col = std::make_shared<FlexColumn>();
    ch_list_col->setGap(1);
    *ch_list_col_ptr = ch_list_col;

    auto ch_scroll = std::make_shared<ScrollViewWidget>(ch_list_col);
    ch_scroll->setFlexGrow(1.0f);
    ch_panel_col->addChild(ch_scroll);

    auto ch_overlay = std::make_shared<ContainerWidget>(ch_panel_col);
    ch_overlay->setBackgroundColor(ThemeRole::Background, 0.97f);
    ch_overlay->setFixedSize(400, 520);
    ch_overlay->setVisibility(false);

    return {ch_entries, ch_list_col_ptr, ch_clear_btn, ch_selected_text, ch_xform_status, ch_overlay};
}

// What the clipboard history does once the XBus is up: draws its entries, pastes one,
// Clear all, and loads the history a page at a time. (Moved out of main()'s XBus
// connect handler as it was.)
ClipboardLoaders wireClipboardHistory(const ClipboardWidgets& ch, XBusClient& xbus) {
    auto ch_entries = ch.entries; auto ch_list_col_ptr = ch.list_col_ptr; auto ch_clear_btn = ch.clear_btn;
    auto ch_selected_text = ch.selected_text; auto ch_xform_status = ch.xform_status; auto ch_overlay = ch.overlay;
    auto rebuild_ch = std::make_shared<std::function<void()>>();
    *rebuild_ch = [ch_entries, ch_list_col_ptr, ch_overlay,
                   ch_selected_text, ch_xform_status]() {
        auto lc_base = *ch_list_col_ptr;
        if (!lc_base) return;
        auto lc = std::dynamic_pointer_cast<FlexColumn>(lc_base);
        if (!lc) return;
        lc->clearChildren();

        if (ch_entries->empty()) {
            auto empty_lbl = std::make_shared<TextWidget>(fbx::xkit::tr("No clipboard history"), textSize(TextRole::Body));
            empty_lbl->setColor(ThemeRole::TextSecondary);
            empty_lbl->setPadding(16);
            lc->addChild(empty_lbl);
            return;
        }

        // Detect whether a clipboard entry is an image file path
        auto is_image_path = [](const std::string& t) -> bool {
            if (t.empty() || t[0] != '/') return false;
            if (t.find('\n') != std::string::npos) return false;
            std::string low = t;
            for (char& c : low) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);      // (a camera's .JPG)
            const char* exts[] = { ".png", ".jpg", ".jpeg", ".gif",
                                   ".webp", ".bmp", nullptr };
            for (int i = 0; exts[i]; ++i) {
                size_t el = std::strlen(exts[i]);
                if (low.size() >= el &&
                    low.compare(low.size() - el, el, exts[i]) == 0)
                    return true;
            }
            return false;
        };

        for (const auto& [id, text] : *ch_entries) {
            std::string entry_text = text;
            auto paste_and_close = [id, entry_text, ch_overlay, ch_selected_text,
                                    ch_xform_status]() {
                *ch_selected_text = entry_text;
                ch_xform_status->setText("");
                chosen_id = id;
                copyEntry(id);
                ch_overlay->setVisibility(false);
            };

            if (is_image_path(text)) {
                // Render a thumbnail with the file path below it
                auto thumb = std::make_shared<ImageWidget>(text);
                thumb->setFixedSize(0, 100);
                thumb->setFitMode(ImageFitMode::Contain);

                auto path_lbl = std::make_shared<TextWidget>(
                    text.substr(text.rfind('/') + 1), 11.0f);
                path_lbl->setColor(ThemeRole::TextSecondary);
                path_lbl->setPadding(4);

                auto card_col = std::make_shared<FlexColumn>(
                    std::vector<std::shared_ptr<Widget>>{ thumb, path_lbl });
                card_col->setBackgroundColor(ThemeRole::Surface);

                auto row = std::make_shared<ButtonWidget>(card_col, paste_and_close);
                row->setPadding(0);
                lc->addChild(row);
            } else {
                // Its beginning, on one line, in whole letters.
                std::string preview = personal::cut(text, 60);
                if (preview.size() < text.size()) preview += "…";
                for (char& c : preview) if (c == '\n' || c == '\r' || c == '\t') c = ' ';
                auto row = std::make_shared<ButtonWidget>(preview, paste_and_close);
                row->setFixedSize(0, 42);
                row->setPadding(14);
                row->setFontSize(textSize(TextRole::Body));
                lc->addChild(row);
            }
        }
        // Keep the action-center clipboard panel in sync
    };

    // Wire Clear All button now that xbus is available
    ch_clear_btn->onClick([ch_entries, ch_list_col_ptr, ch_overlay, rebuild_ch, &xbus]() {
        xbus.Call("com.freebsdx.ClipboardHistory",
                  static_cast<uint32_t>(ClipboardHistoryOpcode::Clear), {},
                  [ch_entries, rebuild_ch](const XBusMessage&) {
                      ch_entries->clear();
                      if (*rebuild_ch) (*rebuild_ch)();
                  });
    });

    // Initial load of clipboard history
    auto load_ch_page = std::make_shared<std::function<void(uint32_t)>>();
    *load_ch_page = [ch_entries, rebuild_ch, load_ch_page, &xbus,
                     asked = std::make_shared<uint32_t>(0)](uint32_t page) {   // (copied twice at once: the last asked fills it)
        if (page == 0) { ++*asked; ch_entries->clear(); }
        ClipHistoryPageRequest req{};
        req.page_ = page;
        xbus.Call("com.freebsdx.ClipboardHistory",
                  static_cast<uint32_t>(ClipboardHistoryOpcode::GetPage),
                  {reinterpret_cast<const uint8_t*>(&req), sizeof(req)},
                  [page, ch_entries, rebuild_ch, load_ch_page, asked, mine = *asked](const XBusMessage& ack) {
                      if (mine != *asked) return;
                      ClipHistoryPage pg{};
                      std::memcpy(&pg, ack.payload_, sizeof(pg));
                      if (pg.valid_) {
                          pg.entry_.text_[sizeof(pg.entry_.text_) - 1] = '\0';
                          ch_entries->emplace_back(pg.entry_.id_,
                                                   std::string(pg.entry_.text_));
                      }
                      if (pg.has_more_ && *load_ch_page)
                          (*load_ch_page)(page + 1);
                      else if (*rebuild_ch)
                          (*rebuild_ch)();
                  });
    };
    (*load_ch_page)(0);

    auto reload_ch = std::make_shared<std::function<void()>>();
    *reload_ch = [ch_entries, load_ch_page]() {
        ch_entries->clear();
        if (*load_ch_page) (*load_ch_page)(0);
    };

    return {rebuild_ch, reload_ch};
}
