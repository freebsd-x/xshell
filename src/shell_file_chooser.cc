// The file chooser: shown for a sandboxed app's OpenFile/SaveFile (and a workspace's
// wallpaper), listing through the sandbox's read-only root. (Moved out of main.cc as it was.)
#include "shell_panels.h"
#include "xshell/file_filter.h"
#include "xshell/shell_sandbox.h"
#include "shared/icons.h"
#include "xkit/natural_order.h"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstring>
#include <filesystem>

FileChooserWidgets buildFileChooser() {
    // Presented on behalf of sandboxed apps when they request OpenFile/SaveFile.
    auto fc_request_id   = std::make_shared<uint32_t>(0);
    auto fc_current_path = std::make_shared<std::string>("");
    auto fc_selected     = std::make_shared<std::string>("");
    auto fc_filter_mime  = std::make_shared<std::string>("");
    auto fc_save_mode    = std::make_shared<bool>(false);
    auto fc_multi        = std::make_shared<bool>(false);                       // any number may be chosen
    auto fc_marked       = std::make_shared<std::vector<std::string>>();        // those chosen so far, in any folder
    auto fc_marked_at    = std::make_shared<std::chrono::steady_clock::time_point>();   // the last press on a file
    auto fc_all          = std::make_shared<bool>(false);                       // "Show all files" was pressed

    auto fc_title_w = std::make_shared<TextWidget>(fbx::xkit::tr("Open File"), textSize(TextRole::Title));
    fc_title_w->setColor(ThemeRole::Text);

    auto fc_path_w = std::make_shared<TextWidget>("", textSize(TextRole::Caption));
    fc_path_w->setColor(ThemeRole::TextSecondary);

    auto fc_list_col = std::make_shared<FlexColumn>(std::vector<std::shared_ptr<Widget>>{});
    // Rows take the panel's width: a long name shows whole, and a row is a big target.
    fc_list_col->setCrossAxisAlignment(CrossAxisAlignment::Stretch);

    auto fc_sel_w = std::make_shared<TextWidget>("", textSize(TextRole::Body));
    fc_sel_w->setColor(ThemeRole::Success);
    fc_sel_w->setMargin(6, 12, 0, 12);

    const auto say_marked = [fc_marked, fc_sel_w] {
        fc_sel_w->setText(fc_marked->empty()       ? std::string{}
                          : fc_marked->size() == 1 ? std::filesystem::path(fc_marked->front()).filename().string()
                                                   : fbx::xkit::trf("{0} files chosen", {std::to_string(fc_marked->size())}));
    };

    auto fc_save_field = std::make_shared<TextInputWidget>("");

    // rebuild_fc — populates fc_list_col from a directory path.
    // Lists through the sandbox's read-only root (shell_sandbox.h).
    auto rebuild_fc = std::make_shared<std::function<void(const std::string&)>>();
    auto fc_confirm = std::make_shared<std::function<void()>>();   // what the Open/Save button does
    *rebuild_fc = [fc_list_col, fc_current_path, fc_path_w, fc_filter_mime,
                   fc_selected, fc_sel_w, fc_confirm, fc_save_mode, fc_save_field, fc_multi, fc_marked, fc_marked_at, fc_all, say_marked,
                   rebuild_fc_weak = std::weak_ptr<std::function<void(const std::string&)>>(rebuild_fc)](
                       const std::string& path) {
        namespace fs = std::filesystem;
        *fc_current_path = path;

        // Shorten $HOME prefix for display
        std::string display = path;
        const char* home = std::getenv("HOME");
        if (home && *home && (display == home || display.starts_with(std::string(home) + "/")))
            display = "~" + display.substr(std::strlen(home));
        fc_path_w->setText(display);

        fc_list_col->clearChildren();
        *fc_selected = "";
        say_marked();   // (those marked elsewhere stay so)

        // Collect directory entries — dirs first, then files
        std::vector<std::pair<std::string, bool>> entries; // {name, is_dir}
        {
            std::vector<fbx::xshell::sandbox::Entry> found;   // read-only, through the sandbox
            fbx::xshell::sandbox::list(path, found);
            for (const auto& e : found) {
                if (e.name.empty() || e.name[0] == '.') continue; // skip hidden
                entries.emplace_back(e.name, e.is_dir);
            }
        }
        std::sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) {
            if (a.second != b.second) return a.second > b.second; // dirs first
            return fbx::xkit::nameBefore(a.first, b.first);   // as Files has them
        });

        const std::string& filter = *fc_filter_mime;
        size_t left_out = 0;
        for (const auto& [name, is_dir] : entries) {
            if (!is_dir && filter == kPickFolder) continue;
            if (!is_dir && !*fc_all && !fbx::xshell::fileWanted(name, filter)) {
                ++left_out;
                continue;
            }

            std::string icon = is_dir ? ICON_FOLDER : ICON_FILE;
            std::string label = is_dir ? (name + "/") : name;
            std::string full_path = (path == "/" ? "" : path) + "/" + name;

            std::shared_ptr<Widget> entry_row;
            if (is_dir) {
                auto row = std::make_shared<FlexRow>(std::vector<std::shared_ptr<Widget>>{
                    std::make_shared<TextWidget>(icon, textSize(TextRole::Body)),
                    std::make_shared<Spacer>(6, 1),
                    [&]{ auto w = std::make_shared<TextWidget>(label, textSize(TextRole::Body));
                         w->setColor(ThemeRole::Text); return w; }(),
                    std::make_shared<Spacer>(1, 1, true)   // names start at the left
                });
                std::string fp = full_path;
                auto rf_w = rebuild_fc_weak;
                entry_row = std::make_shared<ButtonWidget>(row, [fp, rf_w]() {
                    if (auto rf = rf_w.lock()) (*rf)(fp);
                });
            } else {
                const bool marked = std::find(fc_marked->begin(), fc_marked->end(), full_path) != fc_marked->end();
                auto icon_w = std::make_shared<TextWidget>(marked ? ICON_CHECK : icon, textSize(TextRole::Body));
                icon_w->setColor(marked ? ThemeRole::Success : ThemeRole::Text);
                auto row = std::make_shared<FlexRow>(std::vector<std::shared_ptr<Widget>>{
                    icon_w,
                    std::make_shared<Spacer>(6, 1),
                    [&]{ auto w = std::make_shared<TextWidget>(label, textSize(TextRole::Body));
                         w->setColor(ThemeRole::Text); return w; }(),
                    std::make_shared<Spacer>(1, 1, true)   // names start at the left
                });
                std::string fp = full_path;
                auto sel = fc_selected;
                auto sel_w = fc_sel_w;
                // Activating the selected file again opens it (double-click, Enter Enter).
                entry_row = std::make_shared<ButtonWidget>(row, [fp, sel, sel_w, fc_confirm, fc_save_mode, fc_save_field, fc_multi, fc_marked, fc_marked_at, say_marked, icon, icon_w]() {
                    if (*fc_multi) {   // marked, or no longer
                        // Pressed twice at once (a double click, Enter Enter): that one is it, as where only one may be.
                        const auto now = std::chrono::steady_clock::now();
                        const bool twice = now - std::exchange(*fc_marked_at, now) < std::chrono::milliseconds(700);
                        if (twice && fc_marked->size() == 1 && fc_marked->front() == fp) {
                            if (*fc_confirm) (*fc_confirm)();
                            return;
                        }
                        const auto at = std::find(fc_marked->begin(), fc_marked->end(), fp);
                        const bool on = at == fc_marked->end();
                        if (on && fc_marked->size() >= kMaxPicked) {
                            sel_w->setText(fbx::xkit::trf("At most {0} files at once.", {std::to_string(kMaxPicked)}));
                            return;
                        }
                        if (on && fp.size() >= sizeof(FileChooserResponse::path_)) {   // (cut short, it would be another file's)
                            sel_w->setText(fbx::xkit::tr("The name is too long with its folders."));
                            return;
                        }
                        if (on) fc_marked->push_back(fp);
                        else fc_marked->erase(at);
                        icon_w->setText(on ? ICON_CHECK : icon);
                        icon_w->setColor(on ? ThemeRole::Success : ThemeRole::Text);
                        say_marked();
                        return;
                    }
                    // Saving: its name is the one to save by, and whether to replace it is still
                    // asked. (Chosen here, it was replaced at once.)
                    if (*fc_save_mode) {
                        fc_save_field->setText(std::filesystem::path(fp).filename().string());
                        *sel = "";
                        sel_w->setText("");
                        return;
                    }
                    if (*sel == fp) { if (*fc_confirm) (*fc_confirm)(); return; }
                    *sel = fp;
                    auto f = std::filesystem::path(fp).filename().string();
                    sel_w->setText(f);
                });
            }
            entry_row->setPadding(3);
            fc_list_col->addChild(entry_row);
        }
        if (left_out > 0) {   // (what was asked for may not be what the file is called)
            auto all = std::make_shared<ButtonWidget>(fbx::xkit::tr("Show all files"), [fc_all, fc_current_path, rebuild_fc_weak] {
                *fc_all = true;
                if (auto rf = rebuild_fc_weak.lock()) (*rf)(std::string(*fc_current_path));
            });
            all->setPadding(3);
            fc_list_col->addChild(all);
        }
    };

    // Back button — navigate to parent directory
    auto fc_back_btn = std::make_shared<ButtonWidget>(ICON_ARROW_LEFT " " + fbx::xkit::tr("Back"),
        [fc_current_path, rebuild_fc]() {
            if (!rebuild_fc || !*rebuild_fc) return;
            namespace fs = std::filesystem;
            fs::path p(*fc_current_path);
            if (p.has_parent_path() && p != p.root_path())
                (*rebuild_fc)(p.parent_path().string());
        });
    fc_back_btn->setPadding(6);

    // OK / Cancel buttons
    auto fc_overlay_ptr = std::make_shared<std::shared_ptr<Widget>>(nullptr);
    // When ≥ 0, the OK button sets a per-workspace wallpaper instead of responding to FileChooser
    auto fc_wp_ws_idx = std::make_shared<int>(-1);
    auto fc_ok_btn = std::make_shared<ButtonWidget>(fbx::xkit::tr("Open"),
        [fc_overlay_ptr, fc_request_id, fc_selected, fc_save_mode, fc_current_path, fc_save_field,
         fc_wp_ws_idx, fc_sel_w, fc_filter_mime, fc_multi, fc_marked]() {
            if (*fc_multi) {
                if (fc_marked->empty() || !g_shell_xbus) return;
                const std::vector<std::string> chosen = std::exchange(*fc_marked, {});
                for (const std::string& one : chosen) {
                    FileChooserResponse resp{};
                    resp.opcode_     = static_cast<uint32_t>(FileChooserOpcode::Respond);
                    resp.request_id_ = *fc_request_id;
                    resp.count_      = static_cast<uint32_t>(chosen.size());
                    std::strncpy(resp.path_, one.c_str(), sizeof(resp.path_) - 1);
                    g_shell_xbus->Call("com.freebsdx.FileChooser", resp.opcode_, {reinterpret_cast<const uint8_t*>(&resp), sizeof(resp)}, [](const XBusMessage&) {});
                }
                if (*fc_overlay_ptr) (*fc_overlay_ptr)->setVisibility(false);
                return;
            }
            std::string path;
            if (*fc_save_mode) {
                std::string fname = fc_save_field->getText();
                // A name, not a way somewhere else.
                if (fname.empty() || fname == "." || fname == ".." ||
                    fname.find('/') != std::string::npos) return;
                path = (*fc_current_path == "/" ? "" : *fc_current_path) + "/" + fname;
                // Saving over a file needs a second press: it would be replaced.
                if (fbx::xshell::sandbox::exists(path) && *fc_selected != path) {
                    *fc_selected = path;
                    fc_sel_w->setText(fbx::xkit::trf("\"{0}\" exists. Press Save again to replace it.", {fname}));
                    return;
                }
            } else {
                path = *fc_selected;
                // Where a folder will do, none of its files chosen means the folder shown.
                if (path.empty() && (*fc_filter_mime == kPickFolder || *fc_filter_mime == kPickAny)) path = *fc_current_path;
                if (path.empty()) return;
            }
            if (!g_shell_xbus) return;
            // Cut short, it would be another file's.
            if (path.size() >= std::min(sizeof(FileChooserResponse::path_), sizeof(WallpaperWorkspaceRequest::path_))) {
                fc_sel_w->setText(fbx::xkit::tr(*fc_save_mode ? "The name is too long with its folders. Choose a shorter one." : "The name is too long with its folders."));
                return;
            }

            // Wallpaper-picker mode: set per-workspace wallpaper directly
            if (*fc_wp_ws_idx >= 0) {
                WallpaperWorkspaceRequest req{};
                req.workspace_idx_ = static_cast<uint32_t>(*fc_wp_ws_idx);
                req.fit_mode_      = 0u; // Cover
                std::strncpy(req.path_, path.c_str(), sizeof(req.path_) - 1);
                g_shell_xbus->Call("com.freebsdx.Wallpaper",
                    static_cast<uint32_t>(WallpaperOpcode::SetWorkspaceWallpaper),
                    {reinterpret_cast<const uint8_t*>(&req), sizeof(req)}, nullptr);
                *fc_wp_ws_idx = -1;
                if (*fc_overlay_ptr) (*fc_overlay_ptr)->setVisibility(false);
                return;
            }

            FileChooserResponse resp{};
            resp.opcode_      = static_cast<uint32_t>(FileChooserOpcode::Respond);
            resp.request_id_  = *fc_request_id;
            resp.cancelled_   = 0;
            resp.count_       = 1;
            std::strncpy(resp.path_, path.c_str(), sizeof(resp.path_) - 1);

            g_shell_xbus->Call("com.freebsdx.FileChooser",
                static_cast<uint32_t>(FileChooserOpcode::Respond),
                {reinterpret_cast<const uint8_t*>(&resp), sizeof(resp)},
                [](const XBusMessage&) {});

            if (*fc_overlay_ptr) (*fc_overlay_ptr)->setVisibility(false);
        });
    fc_ok_btn->setPadding(8);
    *fc_confirm = [fc_ok_btn_w = std::weak_ptr<ButtonWidget>(fc_ok_btn)]() {
        if (auto b = fc_ok_btn_w.lock()) b->click();
    };
    // Enter in the name field is the Save button; a new name needs a new "replace?".
    fc_save_field->setOnSubmit([fc_ok_btn](const std::string&) { fc_ok_btn->click(); });
    fc_save_field->setOnChanged([fc_selected, fc_sel_w](const std::string&) {
        *fc_selected = "";
        fc_sel_w->setText("");
    });
    fc_ok_btn->setBackgroundColor(ThemeRole::AccentFill);

    auto fc_cancel_btn = std::make_shared<ButtonWidget>(fbx::xkit::tr("Cancel"),
        [fc_overlay_ptr, fc_request_id, fc_wp_ws_idx]() {
            if (*fc_overlay_ptr) (*fc_overlay_ptr)->setVisibility(false);
            // It was our own picker, for a wallpaper: no app waits for an answer, and the
            // next file chosen isn't one.
            if (std::exchange(*fc_wp_ws_idx, -1) >= 0) return;
            if (!g_shell_xbus) return;
            FileChooserResponse resp{};
            resp.opcode_      = static_cast<uint32_t>(FileChooserOpcode::Respond);
            resp.request_id_  = *fc_request_id;
            resp.cancelled_   = 1;
            g_shell_xbus->Call("com.freebsdx.FileChooser",
                static_cast<uint32_t>(FileChooserOpcode::Respond),
                {reinterpret_cast<const uint8_t*>(&resp), sizeof(resp)},
                [](const XBusMessage&) {});
            if (*fc_overlay_ptr) (*fc_overlay_ptr)->setVisibility(false);
        });
    fc_cancel_btn->setPadding(8);

    auto fc_list_scroll = std::make_shared<ScrollViewWidget>(fc_list_col);
    fc_list_scroll->setFixedSize(560, 324);   // (room for the buttons below, with Korean's taller lines too)

    auto fc_nav_row = std::make_shared<FlexRow>(std::vector<std::shared_ptr<Widget>>{
        fc_back_btn, std::make_shared<Spacer>(10, 1), fc_path_w
    });
    fc_nav_row->setPadding(8);
    fc_nav_row->setCrossAxisAlignment(CrossAxisAlignment::Center);

    auto fc_btn_row = std::make_shared<FlexRow>(std::vector<std::shared_ptr<Widget>>{
        std::make_shared<Spacer>(1, 1, true),
        fc_cancel_btn, std::make_shared<Spacer>(10, 1), fc_ok_btn
    });
    fc_btn_row->setPadding(8);

    auto fc_title_row = std::make_shared<FlexRow>(std::vector<std::shared_ptr<Widget>>{
        fc_title_w, std::make_shared<Spacer>(1, 1, true)
    });
    fc_title_row->setPadding(12);

    auto fc_panel_col = std::make_shared<FlexColumn>(std::vector<std::shared_ptr<Widget>>{
        fc_title_row,
        std::make_shared<DividerWidget>(),
        fc_nav_row,
        std::make_shared<DividerWidget>(),
        fc_list_scroll,
        std::make_shared<DividerWidget>(),
        fc_save_field,
        fc_sel_w,
        fc_btn_row
    });
    fc_panel_col->setPadding(4);
    // Stretch bounds the rows to the panel's width: without it the button
    // row's flexible spacer grew to 100000 px, pushing Cancel/Open off-screen.
    fc_panel_col->setCrossAxisAlignment(CrossAxisAlignment::Stretch);

    auto fc_overlay = std::make_shared<ContainerWidget>(fc_panel_col);
    fc_overlay->setBackgroundColor(ThemeRole::Background, 0.97f);
    fc_overlay->setFixedSize(600, 520);
    fc_overlay->setVisibility(false);

    // Store back-pointer so ok/cancel buttons can hide the panel
    *fc_overlay_ptr = fc_overlay;

    return {fc_overlay, fc_request_id, fc_current_path, fc_filter_mime, fc_save_mode, fc_title_w, fc_ok_btn, fc_cancel_btn, fc_back_btn, fc_save_field, fc_sel_w, fc_selected, rebuild_fc,
            [fc_multi, fc_marked, fc_all](bool several) {
                *fc_multi = several;
                *fc_all = false;
                fc_marked->clear();
            }};
}
