// The file chooser: shown for a sandboxed app's OpenFile/SaveFile (and a workspace's
// wallpaper), listing through the sandbox's read-only root. (Moved out of main.cc as it was.)
#include "shell_panels.h"
#include "xshell/shell_sandbox.h"
#include "shared/icons.h"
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

    auto fc_title_w = std::make_shared<TextWidget>(fbx::xkit::tr("Open File"), textSize(TextRole::Title));
    fc_title_w->setColor(ThemeRole::Text);

    auto fc_path_w = std::make_shared<TextWidget>("", textSize(TextRole::Caption));
    fc_path_w->setColor(ThemeRole::TextSecondary);

    auto fc_list_col = std::make_shared<FlexColumn>(std::vector<std::shared_ptr<Widget>>{});
    // Rows take the panel's width: a long name shows whole, and a row is a big target.
    fc_list_col->setCrossAxisAlignment(CrossAxisAlignment::Stretch);

    auto fc_sel_w = std::make_shared<TextWidget>("", textSize(TextRole::Body));
    fc_sel_w->setColor(ThemeRole::Success);

    auto fc_save_field = std::make_shared<TextInputWidget>("");

    // rebuild_fc — populates fc_list_col from a directory path.
    // Lists through the sandbox's read-only root (shell_sandbox.h).
    auto rebuild_fc = std::make_shared<std::function<void(const std::string&)>>();
    auto fc_confirm = std::make_shared<std::function<void()>>();   // what the Open/Save button does
    *rebuild_fc = [fc_list_col, fc_current_path, fc_path_w, fc_filter_mime,
                   fc_selected, fc_sel_w, fc_confirm, fc_save_mode, fc_save_field,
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
        fc_sel_w->setText("");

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
        // Simple category map for MIME-prefix filtering ("image/*", "video/*", …)
        static const std::pair<const char*, const char*> kExtMime[] = {
            {"jpg","image/"},{"jpeg","image/"},{"png","image/"},{"gif","image/"},
            {"webp","image/"},{"bmp","image/"},{"svg","image/"},{"ico","image/"},
            {"jpe","image/"},{"tif","image/"},{"tiff","image/"},{"avif","image/"},
            {"mp4","video/"},{"mkv","video/"},{"avi","video/"},{"mov","video/"},{"webm","video/"},
            {"m4v","video/"},{"mpg","video/"},{"mpeg","video/"},{"ts","video/"},{"wmv","video/"},{"ogv","video/"},{"3gp","video/"},
            {"mp3","audio/"},{"flac","audio/"},{"ogg","audio/"},{"wav","audio/"},{"aac","audio/"},
            {"m4a","audio/"},{"opus","audio/"},{"oga","audio/"},{"wma","audio/"},{"aif","audio/"},{"aiff","audio/"},
            {"txt","text/"},{"md","text/"},{"html","text/"},{"css","text/"},{"js","text/"},
            {"json","text/"},{"xml","text/"},{"csv","text/"},{"sh","text/"},
            {"pdf","application/"},{"zip","application/"},{"tar","application/"},
            {"gz","application/"},{"xpkg","application/"},
            {"ttf","font/"},{"otf","font/"},{"ttc","font/"},{"otc","font/"},{"pcf","font/"},{"bdf","font/"},
            {nullptr, nullptr}
        };

        for (const auto& [name, is_dir] : entries) {
            if (!is_dir && filter == kPickFolder) continue;
            if (!is_dir && !filter.empty() && filter != "*/*") {
                // Apply MIME category filter (e.g. "image/*")
                auto dot = name.rfind('.');
                std::string ext = (dot != std::string::npos) ? name.substr(dot + 1) : "";
                for (auto& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                bool pass = false;
                // Wildcard category: "image/*"
                if (filter.size() > 2 && filter.back() == '*') {
                    std::string cat = filter.substr(0, filter.size() - 1); // "image/"
                    for (auto* p = kExtMime; p->first; ++p) {
                        if (ext == p->first && std::string(p->second).starts_with(cat)) {
                            pass = true; break;
                        }
                    }
                } else {
                    pass = true; // non-wildcard: show all
                }
                if (!pass) continue;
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
                auto row = std::make_shared<FlexRow>(std::vector<std::shared_ptr<Widget>>{
                    std::make_shared<TextWidget>(icon, textSize(TextRole::Body)),
                    std::make_shared<Spacer>(6, 1),
                    [&]{ auto w = std::make_shared<TextWidget>(label, textSize(TextRole::Body));
                         w->setColor(ThemeRole::Text); return w; }(),
                    std::make_shared<Spacer>(1, 1, true)   // names start at the left
                });
                std::string fp = full_path;
                auto sel = fc_selected;
                auto sel_w = fc_sel_w;
                // Activating the selected file again opens it (double-click, Enter Enter).
                entry_row = std::make_shared<ButtonWidget>(row, [fp, sel, sel_w, fc_confirm, fc_save_mode, fc_save_field]() {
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
         fc_wp_ws_idx, fc_sel_w, fc_filter_mime]() {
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
    fc_list_scroll->setFixedSize(560, 340);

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

    return {fc_overlay, fc_request_id, fc_current_path, fc_filter_mime, fc_save_mode, fc_title_w, fc_ok_btn, fc_cancel_btn, fc_back_btn, fc_save_field, fc_sel_w, fc_selected, rebuild_fc};
}
