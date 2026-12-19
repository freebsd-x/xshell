// The clipboard history (Super+V): past copies, and a toolbar that changes the one tapped.
// Its list and Clear are wired in the XBus handler. (Moved out of main.cc as it was.)
#include "shell_panels.h"
#include "shared/icons.h"
#include <algorithm>
#include <cctype>
#include <cstring>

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

    auto ch_title = std::make_shared<TextWidget>("Clipboard History", 15.0f);
    ch_title->setColor(1.0f, 1.0f, 1.0f, 1.0f);
    ch_title->setFlexGrow(1.0f);
    ch_hdr->addChild(ch_title);

    // "Clear All" button placeholder — wired after xbus is available
    auto ch_clear_btn = std::make_shared<ButtonWidget>("Clear");
    ch_clear_btn->setFixedSize(52, 26);
    ch_clear_btn->setFontSize(12.0f);
    ch_clear_btn->setBackgroundColor(ThemeRole::DangerFill);
    ch_hdr->addChild(ch_clear_btn);

    ch_panel_col->addChild(ch_hdr);

    auto ch_divider = std::make_shared<DividerWidget>();
    ch_panel_col->addChild(ch_divider);

    // Transform toolbar — operates on the last-tapped clipboard entry
    auto ch_selected_text = std::make_shared<std::string>();
    auto ch_xform_status  = std::make_shared<TextWidget>("", 11.0f);
    ch_xform_status->setColor(ThemeRole::Success);

    auto make_xform_btn = [&](const char* label,
                              std::function<std::string(std::string)> fn) {
        auto btn = std::make_shared<ButtonWidget>(label,
            [ch_selected_text, ch_xform_status, fn = std::move(fn)]() {
                if (ch_selected_text->empty()) {
                    ch_xform_status->setText("Tap an entry first");
                    return;
                }
                std::string out = fn(*ch_selected_text);
                if (!g_shell_xbus) return;
                char buf[256] = {};
                std::strncpy(buf, out.c_str(), sizeof(buf) - 1);
                g_shell_xbus->Call("com.freebsdx.Clipboard", 0x01,
                    {reinterpret_cast<const uint8_t*>(buf), sizeof(buf)},
                    [ch_xform_status](const XBusMessage&) {
                        ch_xform_status->setText(ICON_CHECK " Copied");
                    });
            });
        btn->setFixedSize(62, 26);
        btn->setFontSize(11.0f);
        btn->setBackgroundColor(ThemeRole::Surface);
        return btn;
    };

    auto ch_upper_btn = make_xform_btn("UPPER", [](std::string s) {
        std::transform(s.begin(), s.end(), s.begin(), ::toupper); return s; });
    auto ch_lower_btn = make_xform_btn("lower", [](std::string s) {
        std::transform(s.begin(), s.end(), s.begin(), ::tolower); return s; });
    auto ch_title_btn = make_xform_btn("Title", [](std::string s) {
        bool cap = true;
        for (char& c : s) {
            if (std::isspace(static_cast<unsigned char>(c))) { cap = true; }
            else { c = cap ? static_cast<char>(::toupper(c))
                           : static_cast<char>(::tolower(c)); cap = false; }
        }
        return s;
    });
    auto ch_trim_btn = make_xform_btn("Trim", [](std::string s) {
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
