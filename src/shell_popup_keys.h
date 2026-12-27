// The popups and the keyboard (shell_popup_keys.cc).
#pragma once
#include "shell_panels.h"
#include "shell_taskbar_theme.h"
#include <memory>
#include <string>
#include <vector>

struct PopupKeys {
    StartWidgets start;
    std::shared_ptr<BehindWidget> behind;
    std::shared_ptr<std::string> search_for;           // typed in Start, for search
    EmojiWidgets emoji;
    SearchWidgets search;
    std::shared_ptr<FlexColumn> action_center;
    FileChooserWidgets fc;
    std::shared_ptr<FlexRow> taskbar, start_row;
    std::shared_ptr<ButtonWidget> start_btn;
    std::shared_ptr<taskbar_theme::PlaceWidget> start_place;
    std::shared_ptr<ImageWidget> logo_on_dark, logo_on_light;
    TaskbarWidgets bar;
    CaptureWidgets capture;
    SnapWidgets snap;
    std::vector<std::shared_ptr<Widget>> kb_popups;    // open: the shell has the keyboard
    std::vector<std::shared_ptr<Widget>> esc_order;    // Esc closes the first open one
    std::vector<std::shared_ptr<Widget>> cards;        // that ask something, the topmost first: Tab stays in one
};
void installPopupKeys(ShellContext& ctx, const PopupKeys& k);
