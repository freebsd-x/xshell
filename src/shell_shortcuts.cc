// The keyboard shortcut help (Super+/). (Moved out of main.cc as it was.)
#include "shell_panels.h"
#include "shared/icons.h"

ShortcutsWidgets buildShortcutsHelp() {
    // ── Keyboard shortcut help overlay (Super+/) ─────────────────────────────
    // Static table of all system shortcuts; toggled by ShortcutHelpToggle broadcast.
    auto make_sc_row = [](const std::string& key, const std::string& desc) {
        auto key_lbl = std::make_shared<TextWidget>(key, textSize(TextRole::Body));
        key_lbl->setColor(ThemeRole::AccentText);   // the keys, highlighted
        key_lbl->setFixedSize(180, 18);
        auto desc_lbl = std::make_shared<TextWidget>(desc, textSize(TextRole::Body));
        desc_lbl->setColor(ThemeRole::Text);
        auto row = std::make_shared<FlexRow>(std::vector<std::shared_ptr<Widget>>{
            key_lbl, std::make_shared<Spacer>(12, 1), desc_lbl
        });
        row->setPadding(3);
        return row;
    };

    struct ScSection {
        std::string title;
        std::vector<std::pair<std::string,std::string>> entries;
    };
    std::vector<ScSection> sc_sections = {
        { "Windows",  { {"Super + " ICON_ARROW_UP,          "Maximise window"},
                        {"Super + " ICON_ARROW_DOWN,          "Restore window"},
                        {"Super + " ICON_ARROW_LEFT " / " ICON_ARROW_RIGHT,      "Snap window left / right"},
                        {"Super + Z",          "Snap layouts"},
                        {"Super + Shift + " ICON_ARROW_LEFT "/" ICON_ARROW_RIGHT,"Move window to next output"},
                        {"Super + D",          "Show the desktop, or the windows again"},
                        {"Super + Q",          "Close focused window"},
                        {"Super + A",          "Cycle window layout"},
                        {"Super + [ / ]",      "Tiling: narrower / wider main column"},
                        {"Super + M",          "Tiling: the window to the main column"},
                        {"Super + Shift + H/J/K/L", "To the window left / below / above / right"} } },
        { "Apps",     { {"Super",               "Start menu"},
                        {"Super + Space",       "Spotlight search"},
                        {"Super + 1 to 9",      "Go to a workspace"},
                        {"Super + Shift + 1 to 9", "Move the window to a workspace"},
                        {"Super + F",           "Open Files"},
                        {"Super + S",           "Open Settings"},
                        {"Super + Enter",       "Open the Terminal"},
                        {"Super + W",           "Widgets"},
                        {"Super + H",           "Ask the Assistant aloud"},
                        {"Super + N",           "Quick note"},
                        {"Super + V",           "Clipboard history"},
                        {"Super + .",           "Emoji and symbols"},
                        {"Super + C",           "Notification centre"},
                        {"Super + P",           "Colour picker"},
                        {"Super + /",           "This shortcut guide"} } },
        { "System",   { {"Super + L",            "Lock screen"},
                        {"Print Screen",        "Full-screen screenshot"},
                        {"Shift + Print Screen","Region screenshot"},
                        {"Alt + Tab",           "Switch windows (forward)"},
                        {"Alt + Shift + Tab",   "Switch windows (backward)"},
                        {"Ctrl + Alt + Del",    "Lock, switch user, sign out"},
                        {"Ctrl + Alt + Esc",    "Force quit the desktop"},
                        {"Super + F3",          "Toggle compositor debug HUD"} } },
        { "Media",    { {"Volume Up / Down",    "Adjust system volume"},
                        {"Mute",                "Toggle mute"},
                        {"Brightness Up / Down","Adjust screen brightness"},
                        {"Play / Pause",        "Media playback toggle"},
                        {"Next / Prev",         "Next / previous track"} } },
    };

    auto sc_col = std::make_shared<FlexColumn>(std::vector<std::shared_ptr<Widget>>{});
    sc_col->setGap(2.0f);

    for (const auto& sec : sc_sections) {
        auto hdr_lbl = std::make_shared<TextWidget>(fbx::xkit::tr(sec.title), textSize(TextRole::Caption));
        hdr_lbl->setColor(ThemeRole::AccentText);
        sc_col->addChild(std::make_shared<Spacer>(1, 8));
        sc_col->addChild(hdr_lbl);
        sc_col->addChild(std::make_shared<DividerWidget>());
        for (const auto& [k, d] : sec.entries)
            sc_col->addChild(make_sc_row(k, fbx::xkit::tr(d)));
    }

    auto sc_title = std::make_shared<TextWidget>(fbx::xkit::tr("Keyboard Shortcuts"), textSize(TextRole::Subtitle));
    sc_title->setColor(ThemeRole::Text);
    auto sc_close_btn = std::make_shared<ButtonWidget>(ICON_CLOSE, [](){});
    sc_close_btn->setFontSize(textSize(TextRole::Subtitle));
    sc_close_btn->setPadding(6);

    auto sc_header_row = std::make_shared<FlexRow>(std::vector<std::shared_ptr<Widget>>{
        sc_title, std::make_shared<Spacer>(1, 1, true), sc_close_btn
    });
    sc_header_row->setPadding(12);

    auto sc_scroll = std::make_shared<ScrollViewWidget>(sc_col);
    sc_scroll->setFixedSize(520, 420);

    auto sc_panel_col = std::make_shared<FlexColumn>(std::vector<std::shared_ptr<Widget>>{
        sc_header_row,
        std::make_shared<DividerWidget>(),
        sc_scroll
    });

    auto shortcuts_overlay = std::make_shared<ContainerWidget>(sc_panel_col);
    shortcuts_overlay->setBackgroundColor(ThemeRole::Background, 0.97f);
    shortcuts_overlay->setFixedSize(560, 500);
    shortcuts_overlay->setVisibility(false);

    *sc_close_btn = ButtonWidget(sc_close_btn->child(), [shortcuts_overlay]() {
        shortcuts_overlay->setVisibility(false);
    });

    return {shortcuts_overlay};
}
