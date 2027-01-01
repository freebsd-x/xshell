// The file chooser: shown for a sandboxed app's OpenFile/SaveFile (and a workspace's
// wallpaper), listing through the sandbox's read-only root. (Moved out of main.cc as it was.)
#include "shell_panels.h"
#include "xshell/file_filter.h"
#include "xshell/shell_sandbox.h"
#include "shared/icons.h"
#include "xkit/application.h"
#include "xkit/list_view.h"
#include "xkit/natural_order.h"
#include <algorithm>
#include <cctype>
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
    auto fc_all          = std::make_shared<bool>(false);                       // "Show all files" was pressed

    auto fc_title_w = std::make_shared<TextWidget>(fbx::xkit::tr("Open File"), textSize(TextRole::Title));
    fc_title_w->setColor(ThemeRole::Text);

    auto fc_path_w = std::make_shared<TextInputWidget>();       // where it is, and where to go: typed in
    fc_path_w->setAccessibilityLabel(fbx::xkit::tr("Folder path"));
    auto fc_find_w = std::make_shared<TextInputWidget>();
    fc_find_w->setPlaceholder(fbx::xkit::tr("Filter"));
    fc_find_w->setAccessibilityLabel(fbx::xkit::tr("Filter this folder by name"));
    for (const auto& f : {fc_path_w, fc_find_w}) {
        f->setFontSize(textSize(TextRole::Body));
        f->setFixedSize(f == fc_find_w ? 170 : 0, 34);
        f->setPadding(8);
        f->setCrossAxisAlignment(CrossAxisAlignment::Center);
        f->setBackgroundColor(ThemeRole::Surface);
        f->setBorderRadius(radius::control);
    }
    fc_path_w->setFlexGrow(1.0f);

    // As in Files: the places at the side, and a list where a click chooses and a double click opens.
    auto fc_places = std::make_shared<ListViewWidget>();
    fc_places->setPlain(true);
    fc_places->setAccessibilityLabel(fbx::xkit::tr("Places"));
    auto fc_list = std::make_shared<ListViewWidget>();
    fc_list->setOpenByDoubleClick(true);
    auto fc_there = std::make_shared<std::vector<std::string>>();                   // where each place is
    auto fc_found = std::make_shared<std::vector<std::pair<std::string, bool>>>();  // all in the folder: {name, is_dir}
    auto fc_shown = std::make_shared<std::vector<std::pair<std::string, bool>>>();  // those with a row

    auto fc_sel_w = std::make_shared<TextWidget>("", textSize(TextRole::Body));
    fc_sel_w->setColor(ThemeRole::Success);
    fc_sel_w->setMargin(6, 12, 0, 12);

    const auto say_marked = [fc_marked, fc_sel_w] {
        fc_sel_w->setText(fc_marked->empty()       ? std::string{}
                          : fc_marked->size() == 1 ? std::filesystem::path(fc_marked->front()).filename().string()
                                                   : fbx::xkit::trf("{0} files chosen", {std::to_string(fc_marked->size())}));
    };

    auto fc_save_field = std::make_shared<TextInputWidget>("");

    // What has no row, and why.
    auto fc_none_w = std::make_shared<TextWidget>("", textSize(TextRole::Body));
    fc_none_w->setColor(ThemeRole::TextSecondary);
    auto show_all = std::make_shared<std::function<void()>>();
    auto fc_all_btn = std::make_shared<ButtonWidget>(fbx::xkit::tr("Show all files"), [show_all] { if (*show_all) (*show_all)(); });
    fc_all_btn->setPadding(8);

    const auto path_of = [fc_current_path](const std::string& name) { return (*fc_current_path == "/" ? "" : *fc_current_path) + "/" + name; };
    const auto is_marked = [fc_marked](const std::string& path) { return std::find(fc_marked->begin(), fc_marked->end(), path) != fc_marked->end(); };

    // The rows, of what's in the folder.
    const auto fill = [fc_list, fc_found, fc_shown, fc_find_w, fc_filter_mime, fc_all, fc_all_btn, fc_none_w, fc_selected, fc_save_mode, path_of, is_marked, say_marked] {
        const auto lower = [](std::string s) {
            for (char& c : s) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
            return s;
        };
        const std::string& filter = *fc_filter_mime;
        const std::string part = lower(fc_find_w->getText());
        fc_shown->clear();
        std::vector<ListRow> rows;
        bool left_out = false, unlike = false;
        for (const auto& [name, is_dir] : *fc_found) {
            if (!is_dir && filter == kPickFolder) continue;
            if (!is_dir && !*fc_all && !fbx::xshell::fileWanted(name, filter)) { left_out = true; continue; }
            if (!part.empty() && lower(name).find(part) == std::string::npos) { unlike = true; continue; }
            ListRow row{.text = name, .icon = is_dir ? ListRow::Icon::Folder : ListRow::Icon::File};
            if (!is_dir && is_marked(path_of(name))) row.glyph = ICON_CHECK;
            rows.push_back(std::move(row));
            fc_shown->emplace_back(name, is_dir);
        }
        fc_none_w->setText(!rows.empty() ? "" : fbx::xkit::tr(unlike ? "(nothing has that in its name)" : "(empty)"));
        fc_all_btn->setVisibility(left_out);   // (what was asked for may not be what the file is called)
        fc_list->setRows(std::move(rows));
        if (!*fc_save_mode) { *fc_selected = ""; say_marked(); }
        XApplication::requestFrame();
    };
    fc_find_w->setOnChanged([fill](const std::string&) { fill(); });
    *show_all = [fc_all, fill] { *fc_all = true; fill(); };

    // rebuild_fc: goes to a folder. Lists through the sandbox's read-only root (shell_sandbox.h).
    auto fc_confirm = std::make_shared<std::function<void()>>();   // what the Open/Save button does
    auto rebuild_fc = std::make_shared<std::function<void(const std::string&)>>();
    *rebuild_fc = [fc_current_path, fc_path_w, fc_find_w, fc_selected, fc_sel_w, fc_found, fc_list, fc_places, fc_there, fill, say_marked](const std::string& to) {
        const std::string path = to;            // (it may be one of the places, made anew here)
        *fc_current_path = path;
        const char* h = std::getenv("HOME");
        const std::string home = h ? h : "";
        fc_path_w->setText(!home.empty() && (path == home || path.starts_with(home + "/")) ? "~" + path.substr(home.size()) : path);
        fc_find_w->setText("");
        *fc_selected = "";
        fc_sel_w->setText("");
        say_marked();                           // (those marked elsewhere stay so)

        fc_found->clear();
        std::vector<fbx::xshell::sandbox::Entry> found;
        fbx::xshell::sandbox::list(path, found);
        for (const auto& e : found)
            if (!e.name.empty() && e.name[0] != '.') fc_found->emplace_back(e.name, e.is_dir);
        std::sort(fc_found->begin(), fc_found->end(), [](const auto& a, const auto& b) {
            if (a.second != b.second) return a.second > b.second; // dirs first
            return fbx::xkit::nameBefore(a.first, b.first);   // as Files has them
        });
        fill();
        fc_list->showTop();

        std::vector<ListRow> rows;
        fc_there->clear();
        const auto place = [&](std::string name, ListRow::Icon icon, std::string at) {
            rows.push_back({.text = std::move(name), .icon = icon});
            fc_there->push_back(std::move(at));
        };
        if (!home.empty()) {
            place(fbx::xkit::tr("Home"), ListRow::Icon::Home, home);
            for (const char* u : {"Desktop", "Documents", "Downloads", "Music", "Pictures", "Videos"})
                if (fbx::xshell::sandbox::isDir(home + "/" + u)) place(fbx::xkit::tr(u), ListRow::Icon::Folder, home + "/" + u);
        }
        for (const auto& d : fbx::xshell::sandbox::drivesIn("/media")) place(d, ListRow::Icon::Drive, "/media/" + d);
        size_t in = ListViewWidget::kNone, most = 0;            // the innermost one that the folder is in
        for (size_t i = 0; i < fc_there->size(); ++i) {
            const std::string& p = (*fc_there)[i];
            if (p.size() > most && (path == p || path.starts_with(p + "/"))) { in = i; most = p.size(); }
        }
        fc_places->setRows(std::move(rows));
        fc_places->setCurrent(in);
    };
    const auto go = [w = std::weak_ptr(rebuild_fc), l = std::weak_ptr(fc_list)](const std::string& path) {
        if (const auto f = w.lock()) (*f)(path);
        if (const auto list = l.lock()) (void)XApplication::focusWidget(list);
    };
    fc_places->setOnOpen([fc_there, go](size_t i) { if (i < fc_there->size()) go(std::string((*fc_there)[i])); });

    // Any number of files: marked, or no longer.
    const auto mark = [fc_marked, fc_sel_w, fc_shown, path_of, say_marked, l = std::weak_ptr(fc_list)](size_t i, bool only_on) {
        const auto list = l.lock();
        if (!list || i >= fc_shown->size() || (*fc_shown)[i].second) return;
        const std::string path = path_of((*fc_shown)[i].first);
        const auto at = std::find(fc_marked->begin(), fc_marked->end(), path);
        const bool on = at == fc_marked->end();
        if (!on && only_on) return;
        if (on && fc_marked->size() >= kMaxPicked) {
            fc_sel_w->setText(fbx::xkit::trf("At most {0} files at once.", {std::to_string(kMaxPicked)}));
            return;
        }
        if (on && path.size() >= sizeof(FileChooserResponse::path_)) {   // (cut short, it would be another file's)
            fc_sel_w->setText(fbx::xkit::tr("The name is too long with its folders."));
            return;
        }
        if (on) fc_marked->push_back(path);
        else fc_marked->erase(at);
        list->setGlyph(i, on ? ICON_CHECK : "");
        say_marked();
        XApplication::requestFrame();
    };
    const auto choose = [fc_shown, fc_multi, fc_save_mode, fc_save_field, fc_selected, fc_sel_w, fc_filter_mime, path_of, mark](size_t i, bool clicked) {
        if (i >= fc_shown->size()) return;
        const auto [name, is_dir] = (*fc_shown)[i];
        if (*fc_multi) { if (clicked) mark(i, false); return; }
        if (*fc_save_mode) {
            // Saving: its name is the one to save by, and whether to replace it is still
            // asked. (Chosen here, it was replaced at once.)
            if (is_dir || !clicked) return;
            fc_save_field->setText(name);
            *fc_selected = "";
            fc_sel_w->setText("");
            return;
        }
        const bool takes = !is_dir || *fc_filter_mime == kPickFolder || *fc_filter_mime == kPickAny;
        *fc_selected = takes ? path_of(name) : "";
        fc_sel_w->setText(takes ? name : "");
        XApplication::requestFrame();
    };
    fc_list->setOnCurrent(choose);
    fc_list->setOnOpen([fc_shown, fc_multi, fc_save_mode, fc_marked, fc_confirm, path_of, is_marked, mark, choose, go](size_t i) {
        if (i >= fc_shown->size()) return;
        const auto [name, is_dir] = (*fc_shown)[i];
        if (is_dir) { go(path_of(name)); return; }
        if (*fc_multi) {
            // That one it is, if it's alone; among others, or tapped with a finger, it's marked or
            // no longer, as by a click.
            const bool alone = fc_marked->empty() || (fc_marked->size() == 1 && is_marked(path_of(name)));
            if (!alone || XApplication::pointerFromTouch()) { mark(i, false); return; }
            mark(i, true);
            if (fc_marked->empty()) return;     // (it can't be: said)
        } else {
            choose(i, true);
            if (*fc_save_mode) return;
        }
        if (*fc_confirm) (*fc_confirm)();
    });
    // Ctrl+click, Space, Shift and Ctrl+A: marks, where any number may be chosen.
    fc_list->setOnPicked([fc_multi, mark, choose, l = std::weak_ptr(fc_list)] {
        const auto list = l.lock();
        if (!list || list->pickedCount() == 0) return;
        const std::vector<size_t> rows = list->pickedRows();
        list->pickNone();
        if (!*fc_multi) { choose(list->current(), true); return; }
        for (const size_t i : rows) mark(i, rows.size() > 1);
    });
    fc_path_w->setOnSubmit([fc_sel_w, go, fc_shown, choose, l = std::weak_ptr(fc_list)](const std::string& typed) {
        namespace fs = std::filesystem;
        const char* home = std::getenv("HOME");
        std::string path = home && (typed == "~" || typed.starts_with("~/")) ? home + typed.substr(1) : typed;
        if (path.starts_with('/')) path = fs::path(path).lexically_normal().string();
        while (path.size() > 1 && path.ends_with('/')) path.pop_back();
        if (!path.starts_with('/') || !fbx::xshell::sandbox::exists(path)) {
            fc_sel_w->setText(fbx::xkit::tr("There's no folder or file at that path."));
            return;
        }
        if (fbx::xshell::sandbox::isDir(path)) { go(path); return; }
        const std::string name = fs::path(path).filename().string();
        go(fs::path(path).parent_path().string());
        for (size_t i = 0; i < fc_shown->size(); ++i)
            if ((*fc_shown)[i].first == name)
                if (const auto list = l.lock()) { list->show(i); choose(i, true); }
    });

    auto fc_back_btn = std::make_shared<ButtonWidget>(ICON_ARROW_UP "  " + fbx::xkit::tr("Up"), [fc_current_path, go] {
        const std::filesystem::path p(*fc_current_path);
        if (p.has_parent_path() && p != p.root_path()) go(p.parent_path().string());
    });
    fc_back_btn->setPadding(8);

    // OK / Cancel buttons
    auto fc_overlay_ptr = std::make_shared<std::shared_ptr<Widget>>(nullptr);
    // When ≥ 0, the OK button sets a per-workspace wallpaper instead of responding to FileChooser
    auto fc_wp_ws_idx = std::make_shared<int>(-1);
    auto fc_ok_btn = std::make_shared<ButtonWidget>(fbx::xkit::tr("Open"),
        [fc_overlay_ptr, fc_request_id, fc_selected, fc_save_mode, fc_current_path, fc_save_field,
         fc_wp_ws_idx, fc_sel_w, fc_filter_mime, fc_multi, fc_marked, fc_shown, go, path_of, l = std::weak_ptr(fc_list)]() {
            // Open, with a folder chosen that isn't what's wanted: into it.
            if (const auto list = l.lock(); list && !*fc_save_mode && fc_selected->empty() && fc_marked->empty() && *fc_filter_mime != kPickFolder && *fc_filter_mime != kPickAny &&
                                            list->current() < fc_shown->size() && (*fc_shown)[list->current()].second) {
                go(path_of((*fc_shown)[list->current()].first));
                return;
            }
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

    auto fc_list_scroll = std::make_shared<ScrollViewWidget>(fc_list);
    fc_list_scroll->setFlexGrow(1.0f);
    auto fc_side = std::make_shared<ScrollViewWidget>(fc_places);
    fc_side->setBackgroundColor(ThemeRole::Surface);
    fc_side->setFixedSize(170, 0);
    auto fc_middle = std::make_shared<FlexRow>(std::vector<std::shared_ptr<Widget>>{fc_side, fc_list_scroll});
    fc_middle->setCrossAxisAlignment(CrossAxisAlignment::Stretch);
    fc_middle->setFixedSize(0, 336);   // (room for the buttons below, with Korean's taller lines too)

    auto fc_nav_row = std::make_shared<FlexRow>(std::vector<std::shared_ptr<Widget>>{
        fc_back_btn, std::make_shared<Spacer>(8, 1), fc_path_w, std::make_shared<Spacer>(8, 1), fc_find_w
    });
    fc_nav_row->setPadding(8);
    fc_nav_row->setCrossAxisAlignment(CrossAxisAlignment::Center);

    auto fc_btn_row = std::make_shared<FlexRow>(std::vector<std::shared_ptr<Widget>>{
        fc_all_btn, std::make_shared<Spacer>(10, 1), fc_none_w, std::make_shared<Spacer>(1, 1, true),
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
        fc_middle,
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
    fc_overlay->setFixedSize(760, 540);
    fc_overlay->setVisibility(false);

    // Store back-pointer so ok/cancel buttons can hide the panel
    *fc_overlay_ptr = fc_overlay;

    return {fc_overlay, fc_request_id, fc_current_path, fc_filter_mime, fc_save_mode, fc_title_w, fc_ok_btn, fc_cancel_btn, fc_back_btn, fc_save_field, fc_sel_w, fc_selected, rebuild_fc, fc_list,
            [fc_multi, fc_marked, fc_all](bool several) {
                *fc_multi = several;
                *fc_all = false;
                fc_marked->clear();
            },
            fc_path_w, fc_find_w};
}
