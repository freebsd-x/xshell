// ── xshell broadcast dispatcher ──
// Every XBus broadcast the shell receives (StateChanged from each service,
// notifications, theme, window list, …) is routed here to the panel that
// shows it. It was a 2.6k-line lambda in main() capturing 229 handles by
// value — 30 s of every main.cc compile went into building that closure.
// The handles now live in ShellContext; the aliases below give the body
// (moved verbatim) the names it always used. It only reads them, as the
// non-mutable lambda did.
#include "shell_panels.h"
#include <sys/stat.h>
#include <atomic>
#include <filesystem>
#include "xkit/application.h"
#include "xkit/overlay.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <format>
#include <thread>
#include <utility>
#include "shared/icons.h"
#include "xshell/shell_sandbox.h"
#include <string>
#include <vector>

// Updates are told once: which ones were is kept ("updates-told"), so the same
// list isn't announced again, at the next check or the next login. Up to date,
// it's forgotten, and whatever comes later is new.
static void noticeUpdates(const UpdateAvailableState& st) {
    const std::string names(st.names_, ::strnlen(st.names_, sizeof(st.names_)));
    if (st.count_ == 0) {
        clearNoticesOf("Updates");                     // (whoever updated had them in the list for good)
        if (!fbx::xshell::sandbox::readState("updates-told").empty())
            (void)fbx::xshell::sandbox::writeState("updates-told", "");
        return;
    }
    // Clicked, the notice opens a Terminal on this: pkg asks for the password and
    // to go ahead, and the window stays (no exit) so what it said can be read.
    // (The names go through a quoted here-document: printed, never run.)
    const bool script = fbx::xshell::sandbox::writeState("pkg-upgrade.sh",
        "# Written by the desktop's update notice.\n"
        "cat <<'FBX_UPDATES_END'\n"
        "Out of date:\n" + (names.empty() ? std::to_string(st.count_) + " package(s)" : names) + "\n"
        "\nUpdating with: sudo pkg upgrade\n"
        "(it asks for your password, then whether to go ahead)\n"
        "FBX_UPDATES_END\n"
        "echo\n"
        "sudo pkg upgrade\n"
        "echo\n"
        "echo \"Done. Close this window when you've read it.\"\n");
    const std::string opens_path = script ? fbx::xshell::sandbox::statePath("pkg-upgrade.sh") : "";

    const std::string told = std::to_string(st.count_) + "\n" + names;
    if (fbx::xshell::sandbox::readState("updates-told") == told) return;
    (void)fbx::xshell::sandbox::writeState("updates-told", told);

    // "tailscale 1.106.4_1 → 1.106.6" a line each, from the update service.
    std::vector<std::string> lines;
    for (size_t at = 0; at < names.size();) {
        size_t nl = names.find('\n', at);
        if (nl == std::string::npos) nl = names.size();
        if (nl > at) lines.push_back(names.substr(at, nl - at));
        at = nl + 1;
    }
    const std::string how = fbx::xkit::tr(opens_path.empty() ? "To update: sudo pkg upgrade" : "Click to update in a Terminal");
    std::string title, message;
    if (lines.empty()) {                               // (a service that doesn't say which)
        title = fbx::xkit::tr("Software Updates Available");
        message = fbx::xkit::trf(st.count_ == 1 ? "{0} package can be updated." : "{0} packages can be updated.", {std::to_string(st.count_)}) + " " + how;
    } else {
        title = st.count_ == 1 ? fbx::xkit::trf("Update for {0}", {lines[0].substr(0, lines[0].find(' '))})
                               : fbx::xkit::trf("{0} packages can be updated", {std::to_string(st.count_)});
        uint32_t shown = 0;
        for (const auto& l : lines) {   // as many as fit (the message holds 155 bytes)
            const uint32_t left = st.count_ - shown - 1;
            const size_t more = left ? 16 : 0;          // ", and N more"
            if (shown && message.size() + 2 + l.size() + more + 2 + how.size() > 150) break;
            message += (shown ? ", " : "") + l;
            ++shown;
        }
        if (st.count_ > shown) message += fbx::xkit::trf(", and {0} more", {std::to_string(st.count_ - shown)});
        message += ". " + how;
    }
    clearNoticesOf("Updates");                         // (this one says what there is now)
    if (opens_path.empty()) postNotice("Updates", title, message);
    else postNotice("Updates", title, message, "com.freebsdx.terminal", opens_path);
}

// ── The input method's choices (Hanja) ────────────────────────────────────────
// Beside the caret of the window being typed into, which keeps the keyboard: the
// compositor reads the number and arrow keys, and a click here picks a row.
static std::array<ImChoiceRow, 9> g_ime_rows{};
static void showImeChoices(const ImChoices& l) {
    static uint64_t shown = 0;
    if (shown) OverlayManager::instance().dismiss(std::exchange(shown, 0));
    XApplication::requestFrame();
    const uint32_t rows = std::min<uint32_t>(l.rows_, static_cast<uint32_t>(g_ime_rows.size()));
    if (rows == 0) return;
    const Theme& th = ThemeManager::getInstance().getCurrentTheme();
    const Color dim{th.text.r, th.text.g, th.text.b, 0.6f};
    const auto label = [](const std::string& s, float size, Color c) {
        auto t = std::make_shared<TextWidget>(s, size);
        t->setColor(c);
        return t;
    };
    std::vector<std::shared_ptr<Widget>> list;
    for (uint32_t i = 0; i < rows; ++i) {
        const ImChoiceRow& r = g_ime_rows[i];
        const bool on = i == l.selected_;
        const Color text = on ? th.onAccent : th.text;
        auto row = std::make_shared<FlexRow>(std::vector<std::shared_ptr<Widget>>{
            label(std::to_string(i + 1), textSize(TextRole::Body), on ? text : dim), std::make_shared<Spacer>(10, 1),
            label(r.text_, textSize(TextRole::Title), text), std::make_shared<Spacer>(12, 1), label(r.note_, textSize(TextRole::Body), on ? text : dim)});
        row->setCrossAxisAlignment(CrossAxisAlignment::Center);
        auto b = std::make_shared<ButtonWidget>(row, [i]() {
            if (g_shell_xbus)
                g_shell_xbus->Call("com.freebsdx.InputMethod", static_cast<uint32_t>(ImOpcode::Choose),
                                   {reinterpret_cast<const uint8_t*>(&i), sizeof(i)}, nullptr);
        });
        b->setBackgroundColor(on ? th.accentFill : kTransparent);
        b->setPadding(6);
        list.push_back(b);
    }
    if (l.pages_ > 1)
        list.push_back(label(std::to_string(l.page_ + 1) + " / " + std::to_string(l.pages_), textSize(TextRole::Caption), dim));
    auto card = std::make_shared<FlexColumn>(std::move(list));
    card->setGap(2.0f);
    card->setPadding(6.0f);
    card->setBackgroundColor(th.surface);
    card->setBorderRadius(radius::card);
    OverlaySpec spec;
    spec.content = std::move(card);
    spec.anchor = overlay::Rect{l.x_, l.y_, 1.0f, l.height_ + 4.0f};
    spec.preferred = overlay::Side::Below;
    spec.on_dismiss = [] { shown = 0; };
    shown = OverlayManager::instance().show(std::move(spec));
    if (l.selected_ < rows) XApplication::announce(std::string(g_ime_rows[l.selected_].text_) + " " + g_ime_rows[l.selected_].note_);
}

void dispatchShellBroadcast(ShellContext& ctx, const XBusMessage& msg) {
    if (ctx.quick.heard) ctx.quick.heard(msg);
    if (ctx.widgets.heard) ctx.widgets.heard(msg);
    if (std::strcmp(msg.service_name_, "com.freebsdx.Configuration") == 0) { shellSettingChanged(msg); return; }
    if (std::strcmp(msg.service_name_, "com.freebsdx.AppManager") == 0 && msg.opcode_ == static_cast<uint32_t>(AppManagerOpcode::InstallProgress)) {
        AppInstallProgress p{};
        std::memcpy(&p, msg.payload_, sizeof(p));
        if (p.status_ == 1 && ctx.apps_changed) ctx.apps_changed();   // (done: installed or removed)
        return;
    }
    auto& ch_overlay = ctx.ch_overlay;
    auto& ch_entries = ctx.ch_entries;
    auto& ch_list_col_ptr = ctx.ch_list_col_ptr;
    auto& rebuild_ch = ctx.rebuild_ch;
    auto& reload_ch = ctx.reload_ch;
    auto& cp_overlay = ctx.cp_overlay;
    auto& search_portal = ctx.search_portal;
    auto& start_menu = ctx.start_menu;
    auto& action_center = ctx.action_center;
    auto& bar = ctx.bar;
    auto& apps = ctx.apps;
    auto& net_btn = ctx.net_btn;
    auto& qp_conn_w = ctx.qp_conn_w;
    auto& qp_ip_w = ctx.qp_ip_w;
    auto& qp_signal_w = ctx.qp_signal_w;
    auto& qp_disc_btn = ctx.qp_disc_btn;
    auto& do_scan_page = ctx.do_scan_page;
    auto& wifi_connect_col = ctx.wifi_connect_col;
    auto& rebuild_bt_devices = ctx.rebuild_bt_devices;
    auto& update_bt_ui = ctx.update_bt_ui;
    auto& update_cf_ui = ctx.update_cf_ui;
    auto& update_kb_bl_ui = ctx.update_kb_bl_ui;
    auto& update_ap_ui = ctx.update_ap_ui;
    auto& rebuild_aout = ctx.rebuild_aout;
    auto& update_mic_mute_ui = ctx.update_mic_mute_ui;
    auto& update_reduce_motion_ui = ctx.update_reduce_motion_ui;
    auto& update_wl_ui = ctx.update_wl_ui;
    auto& update_nl_ui = ctx.update_nl_ui;
    auto& mp_playing = ctx.mp_playing;
    auto& update_mp_ui = ctx.update_mp_ui;
    auto& qs_wifi_switch = ctx.qs_wifi_switch;
    auto& qs_bt_switch = ctx.qs_bt_switch;
    auto& bt_btn = ctx.bt_btn;
    auto& qs_dark_switch = ctx.qs_dark_switch;
    auto& load_tray = ctx.load_tray;
    auto& fc_overlay = ctx.fc_overlay;
    auto& fc_request_id = ctx.fc_request_id;
    auto& fc_current_path = ctx.fc_current_path;
    auto& fc_filter_mime = ctx.fc_filter_mime;
    auto& fc_save_mode = ctx.fc_save_mode;
    auto& fc_title_w = ctx.fc_title_w;
    auto& fc_ok_btn = ctx.fc_ok_btn;
    auto& fc_save_field = ctx.fc_save_field;
    auto& fc_sel_w = ctx.fc_sel_w;
    auto& fc_selected = ctx.fc_selected;
    auto& rebuild_fc = ctx.rebuild_fc;
    auto& show_osd = ctx.show_osd;
    auto& notif_badge_lbl = ctx.notif_badge_lbl;
    auto& notif_badge_box = ctx.notif_badge_box;
    auto& update_battery = ctx.update_battery;
    auto& shortcuts_overlay = ctx.shortcuts_overlay;
    auto& qs_dnd_switch = ctx.qs_dnd_switch;
    auto& update_upd_btn = ctx.update_upd_btn;
    auto& notes_overlay = ctx.notes_overlay;
    auto& update_monoaud_ui = ctx.update_monoaud_ui;

            if (std::strcmp(msg.service_name_, "com.freebsdx.Tray") == 0 &&
                msg.opcode_ == static_cast<uint32_t>(TrayOpcode::TrayChanged)) {
                if (load_tray && *load_tray) (*load_tray)(0);
                return;
            }

            // Pairing: the code to type on a keyboard; and how it went.
            if (std::strcmp(msg.service_name_, "com.freebsdx.Bluetooth") == 0 &&
                (msg.opcode_ == static_cast<uint32_t>(BluetoothOpcode::PairingCode) ||
                 msg.opcode_ == static_cast<uint32_t>(BluetoothOpcode::PairingDone))) {
                std::string says;
                if (msg.opcode_ == static_cast<uint32_t>(BluetoothOpcode::PairingCode)) {
                    BluetoothPairingCode code{};
                    std::memcpy(&code, msg.payload_, sizeof(code));
                    code.code_[sizeof(code.code_) - 1] = '\0';
                    says = trf("Type {0} on the keyboard, then press Enter.", {code.code_});
                } else {
                    BluetoothPairingDone done{};
                    std::memcpy(&done, msg.payload_, sizeof(done));
                    if (done.result_ != 0)
                        says = tr(done.result_ == -EHOSTDOWN ? "It didn't answer. Is it on, near, and ready to pair?"
                                                            : "It wouldn't pair. Put it in pairing mode and try again.");
                }
                *ctx.bt_note = says;
                ctx.bt_status_lbl->setText(says);
                XApplication::requestFrame();
                return;
            }

            // Bluetooth state changes — update qs_bt_switch, bt_btn, and device list
            if (std::strcmp(msg.service_name_, "com.freebsdx.Bluetooth") == 0 &&
                (msg.opcode_ == static_cast<uint32_t>(BluetoothOpcode::DeviceChanged) ||
                 msg.opcode_ == static_cast<uint32_t>(BluetoothOpcode::StateChanged) ||
                 msg.opcode_ == static_cast<uint32_t>(BluetoothOpcode::DeviceFound))) {
                if (g_shell_xbus) {
                    g_shell_xbus->Call("com.freebsdx.Bluetooth",
                        static_cast<uint32_t>(BluetoothOpcode::GetState), {},
                        [qs_bt_switch, bt_btn, update_bt_ui, rebuild_bt_devices](const XBusMessage& r) {
                            BluetoothState st{};
                            std::memcpy(&st, r.payload_, sizeof(st));
                            update_bt_ui(st);            // (On or Off, under it; and the list, if it's on)
                            if (!st.enabled_ && rebuild_bt_devices && *rebuild_bt_devices) (*rebuild_bt_devices)();
                            if (!btJustTapped()) qs_bt_switch->setValue(st.enabled_ != 0);
                            bt_btn->setVisibility(st.enabled_ != 0);
                        });
                }
                return;
            }

            // Network status changes — update taskbar indicator + quick panel header
            if (std::strcmp(msg.service_name_, "com.freebsdx.Network") == 0 &&
                msg.opcode_ == static_cast<uint32_t>(NetworkOpcode::NetworkChanged)) {
                NetworkStatus n{};
                std::memcpy(&n, msg.payload_, sizeof(n));
                // Update taskbar button text
                if (!n.is_connected_) {
                    net_btn->setText(ICON_CLOSE);
                    qp_conn_w->setText(ICON_RING " " + fbx::xkit::tr("Not connected"));
                    qp_ip_w->setText("");
                    qp_signal_w->setText("");
                    qp_disc_btn->setVisibility(false);
                } else {
                    std::string bars = n.current_ssid_[0]
                        ? signalBars(n.signal_strength_)
                        : ICON_SWAP;
                    std::string iface_label = n.current_ssid_[0]
                        ? std::string(n.current_ssid_)
                        : fbx::xkit::tr("Ethernet");
                    // The icon alone: its name is in its tooltip and Quick Settings.
                    net_btn->setText(n.current_ssid_[0] ? (bars.empty() ? std::string(ICON_WIFI) : bars) : std::string(ICON_NETWORK));
                    qp_conn_w->setText(ICON_DOT " " + iface_label);
                    qp_ip_w->setText(std::string(n.ip_address_));
                    if (n.current_ssid_[0] && n.signal_strength_ < 0)
                        qp_signal_w->setText(
                            signalBars(n.signal_strength_) +
                            std::format("  {} dBm", n.signal_strength_));
                    else
                        qp_signal_w->setText("");
                    qp_disc_btn->setVisibility(n.current_ssid_[0] != 0);   // (it leaves the Wi-Fi network)
                }
                // Update Wi-Fi switch, sub-label, and tracked SSID
                g_wifi_ssid = n.is_connected_ && n.current_ssid_[0]
                    ? std::string(n.current_ssid_) : "";
                qs_wifi_switch->setValue(n.is_connected_ && n.current_ssid_[0]);
                // Refresh the list so the active network's highlight follows: the
                // last scan's results (a new scan ends with NetworkChanged too, so
                // asking for one here would never stop).
                if (do_scan_page && *do_scan_page) (*do_scan_page)(0, true);
                return;
            }

            // A USB stick or a memory card came, or was taken out too early
            if (std::strcmp(msg.service_name_, "com.freebsdx.Sticks") == 0) {
                if (msg.opcode_ == static_cast<uint32_t>(StickOpcode::Event)) {
                    StickEvent e{};
                    std::memcpy(&e, msg.payload_, sizeof(e));
                    stickEvent(e);
                }
                return;
            }

            // Notification XBusMessages have the service name set
            if (std::strcmp(msg.service_name_, "com.freebsdx.Notification") == 0) {
                if (msg.opcode_ == static_cast<uint32_t>(NotificationOpcode::Post)) {
                    NotificationPayload payload{};
                    std::memcpy(&payload, msg.payload_, sizeof(payload));
                    noticeCame(payload);
                } else if (msg.opcode_ == static_cast<uint32_t>(NotificationOpcode::Dismiss)) {
                    uint32_t id = 0;
                    std::memcpy(&id, msg.payload_, sizeof(id));
                    noticeGone(id);
                } else if (msg.opcode_ == static_cast<uint32_t>(NotificationOpcode::Changed)) {
                    loadNotices();
                }
                return;
            }

            // Shell service broadcasts
            if (std::strcmp(msg.service_name_, "com.freebsdx.Shell") == 0) {
                // The desktop asks whether we still run: this is the UI thread, so yes.
                if (msg.opcode_ == static_cast<uint32_t>(ShellOpcode::Alive)) {
                    XApplication::getBus()->Call("com.freebsdx.Shell", static_cast<uint32_t>(ShellOpcode::Alive),
                                                 {msg.payload_, sizeof(uint32_t)}, nullptr);
                    return;
                }
                if (msg.opcode_ == static_cast<uint32_t>(ShellOpcode::LaunchWithFile)) {
                    ShellLaunchRequest req{};
                    std::memcpy(&req, msg.payload_, sizeof(req));
                    std::string app_id(req.app_id_);
                    std::string file_path(req.file_path_);
                    if (file_path.empty()) {   // too long for the message: it came beside it
                        const auto fd = XApplication::getBus()->takeIncomingFd();
                        // (8 KiB: a web address for "Open in Chromium" is often longer than
                        // a path may be. One longer still isn't opened cut short.)
                        char path[8192];
                        struct stat st {};
                        const ssize_t n = fd.isValid() && ::fstat(fd.get(), &st) == 0 ? ::pread(fd.get(), path, sizeof(path) - 1, 0) : 0;
                        const size_t length = n > 0 ? ::strnlen(path, static_cast<size_t>(n)) : 0;
                        const bool cut = n > 0 && length == static_cast<size_t>(n) && st.st_size > n;
                        if (length > 0 && !cut) file_path.assign(path, length);
                        // (Nothing beside it either: the app alone is wanted, with no file.)
                        if (fd.isValid() && file_path.empty()) return;
                    }
                    // "file": a file opened with the app that opens its kind (the
                    // compositor's, for a finished download the Browser asks it to open).
                    if (app_id == "file") {
                        if (file_path.starts_with('/')) openPath(file_path);
                        return;
                    }
                    // "ask:…": one app asking another to ask the person something
                    // (the Assistant, Settings "ask:dark=1"): to its window if it's open.
                    if (file_path.starts_with("ask:")) {
                        for (const auto& app : apps)
                            if (app.identifier == app_id) { openIn(app_id, file_path); break; }
                        return;
                    }
                    for (const auto& app : apps) {
                        if (app.identifier == app_id) {
                            launchApp(app.executable_path, file_path);
                            // Record in recent files: files, not addresses or "chromium:" pages.
                            std::error_code is_dir;   // (a folder, as an app's data folder: not a "recent file")
                            if (file_path.starts_with('/') && !std::filesystem::is_directory(file_path, is_dir)) {
                                std::string fname = file_path.substr(
                                    file_path.find_last_of("/\\") + 1);
                                g_recent_files.erase(
                                    std::remove_if(g_recent_files.begin(), g_recent_files.end(),
                                        [&file_path](const auto& e){ return e.second == file_path; }),
                                    g_recent_files.end());
                                g_recent_files.insert(g_recent_files.begin(), {fname, file_path});
                                if (g_recent_files.size() > 20) g_recent_files.resize(20);
                                saveRecentFiles();
                            }
                            break;
                        }
                    }
                    return;
                }
                if (msg.opcode_ == static_cast<uint32_t>(ShellOpcode::WorkspaceChanged)) {
                    WorkspaceChangedPayload payload{};
                    std::memcpy(&payload, msg.payload_, sizeof(payload));
                    bar.workspaceIs(static_cast<uint8_t>(payload.index_));
                } else if (msg.opcode_ == static_cast<uint32_t>(ShellOpcode::SwitcherUpdate)) {
                    uint32_t id = 0;
                    std::memcpy(&id, msg.payload_, sizeof(id));
                    bar.switcherAt(id);
                } else if (msg.opcode_ == static_cast<uint32_t>(ShellOpcode::SwitcherDismiss)) {
                    bar.switcherEnd();
                } else if (msg.opcode_ == static_cast<uint32_t>(ShellOpcode::DesktopPressed)) {
                    if (ctx.hide_keyboard) ctx.hide_keyboard();
                } else if (msg.opcode_ == static_cast<uint32_t>(ShellOpcode::AllWindows)) {
                    uint32_t on = 0;
                    std::memcpy(&on, msg.payload_, sizeof(on));
                    bar.allWindows(on != 0);
                } else if (msg.opcode_ == static_cast<uint32_t>(ShellOpcode::SnapPanel) ||
                           msg.opcode_ == static_cast<uint32_t>(ShellOpcode::SnapAssist)) {
                    if (ctx.snap.heard) ctx.snap.heard(msg);
                } else if (msg.opcode_ == static_cast<uint32_t>(ShellOpcode::WindowRows)) {
                    WindowRow r{};
                    std::memcpy(&r, msg.payload_, sizeof(r));
                    bar.sees(r);
                }
                return;
            }

            // The picker goes with the app that asked for it, as it was.
            static bool fc_away = false;
            if (std::strcmp(msg.service_name_, "com.freebsdx.FileChooser") == 0 &&
                msg.opcode_ == static_cast<uint32_t>(FileChooserOpcode::Aside)) {
                FileChooserAside a{};
                std::memcpy(&a, msg.payload_, sizeof(a));
                if (a.request_id_ != *fc_request_id || (!fc_away && !fc_overlay->isVisible())) return;
                fc_away = a.now_ == FileChooserAside::Now::Away;
                if (a.now_ == FileChooserAside::Now::Gone) *fc_request_id = 0;
                fc_overlay->setVisibility(a.now_ == FileChooserAside::Now::Back);
                return;
            }

            // File Chooser — service asks xshell to present a native picker
            if (std::strcmp(msg.service_name_, "com.freebsdx.FileChooser") == 0 &&
                msg.opcode_ == static_cast<uint32_t>(FileChooserOpcode::Show)) {
                FileChooserRequest req{};
                std::memcpy(&req, msg.payload_, sizeof(req));
                req.title_[sizeof(req.title_) - 1] = '\0';
                req.filter_mime_[sizeof(req.filter_mime_) - 1] = '\0';
                req.initial_path_[sizeof(req.initial_path_) - 1] = '\0';

                // One picker at a time: whoever was waiting gets an answer.
                if ((fc_overlay->isVisible() || std::exchange(fc_away, false)) && *fc_request_id != 0 && g_shell_xbus) {
                    FileChooserResponse gone{};
                    gone.opcode_     = static_cast<uint32_t>(FileChooserOpcode::Respond);
                    gone.request_id_ = *fc_request_id;
                    gone.cancelled_  = 1;
                    g_shell_xbus->Call("com.freebsdx.FileChooser",
                        static_cast<uint32_t>(FileChooserOpcode::Respond),
                        {reinterpret_cast<const uint8_t*>(&gone), sizeof(gone)}, nullptr);
                }

                *fc_request_id = req.request_id_;
                *fc_filter_mime = req.filter_mime_;
                *fc_save_mode   = (req.save_mode_ != 0);

                // ("Save <name>" from the desktop itself, for a download; but "Save As" is one of our own.)
                const std::string_view title(req.title_);
                const bool ours = fbx::xkit::tr(title) != title;
                fc_title_w->setText(!ours && *fc_save_mode && title.starts_with("Save ") ? fbx::xkit::trf("Save {0}", {title.substr(5)})
                                    : !title.empty()                             ? fbx::xkit::tr(title)
                                                   : fbx::xkit::tr(*fc_save_mode ? "Save File" : "Open File"));
                const bool folder = *fc_filter_mime == kPickFolder || *fc_filter_mime == kPickAny;
                fc_ok_btn->setText(fbx::xkit::tr(*fc_save_mode ? "Save" : folder ? "Choose" : "Open"));
                fc_save_field->setVisibility(*fc_save_mode);
                // To save, something that isn't a path is the name to suggest; so is what
                // follows a "//" after one.
                std::string suggested;
                if (*fc_save_mode && req.initial_path_[0] && req.initial_path_[0] != '/') suggested = std::exchange(req.initial_path_[0], '\0') + std::string(req.initial_path_ + 1);
                else if (char* at = *fc_save_mode ? std::strstr(req.initial_path_, "//") : nullptr) { suggested = at + 2; at[at == req.initial_path_ ? 1 : 0] = '\0'; }
                fc_save_field->setText(suggested);

                std::string start = req.initial_path_[0]
                    ? std::string(req.initial_path_)
                    : (std::getenv("HOME") ? std::string(std::getenv("HOME")) : "/");
                *fc_current_path = start;
                *fc_selected = "";
                fc_sel_w->setText("");
                if (ctx.fc_begin) ctx.fc_begin(req.multi_select_ != 0 && !*fc_save_mode);

                if (rebuild_fc && *rebuild_fc) (*rebuild_fc)(start);
                fc_overlay->setVisibility(true);
                return;
            }

            // Settings' Restart and Shut Down, asked and answered there.
            if (std::strcmp(msg.service_name_, "com.freebsdx.Session") == 0 && msg.transaction_id_ == 0 &&
                msg.opcode_ == static_cast<uint32_t>(DesktopSessionOpcode::Leave)) {
                DesktopLeave leave{};
                std::memcpy(&leave, msg.payload_, sizeof(leave));
                restartOrShutDown(leave.off_ != 0);
                return;
            }

            // Reset idle counter on actual user input (key, mouse, touch, scroll)
            if (std::strcmp(msg.service_name_, "com.freebsdx.Shell") == 0) {
                const auto* im = reinterpret_cast<const InputMessage*>(msg.payload_);
                if (im->type_ == InputEventType::MouseMove   ||
                    im->type_ == InputEventType::MouseButton ||
                    im->type_ == InputEventType::KeyPress    ||
                    im->type_ == InputEventType::MouseWheel) {
                    g_idle_ticks.store(0);
                }
            }

            // Raw InputMessage broadcasts (SearchToggle, DashboardToggle, ThemeChanged …)
            // They have no service name. A service's own message isn't one, whatever number
            // its payload starts with: a 6 or a 7 opened the search or the notifications.
            static constexpr InputMessage kNone{};
            const auto* input = msg.service_name_[0] ? &kNone : reinterpret_cast<const InputMessage*>(msg.payload_);
            if (input->type_ == InputEventType::ThemeChanged) {
                g_accent_idx = static_cast<uint32_t>(input->value_b_);
                g_shell_dark = input->value_a_ != 0;
                qs_dark_switch->setValue(input->value_a_ != 0);
            } else if (input->type_ == InputEventType::SearchToggle) {
                search_portal->setVisibility(!search_portal->isVisible());
            } else if (input->type_ == InputEventType::LauncherToggle) {
                const bool open = !start_menu->isVisible();
                if (open) search_portal->setVisibility(false);   // (they'd cover each other)
                start_menu->setVisibility(open);
            } else if (input->type_ == InputEventType::DashboardToggle) {
                action_center->setVisibility(!action_center->isVisible());
            } else if (input->type_ == InputEventType::ClipboardHistoryToggle) {
                ch_overlay->setVisibility(!ch_overlay->isVisible());
            } else if (input->type_ == InputEventType::ColorPickerToggle) {
                cp_overlay->setVisibility(!cp_overlay->isVisible());
            } else if (input->type_ == InputEventType::ShortcutHelpToggle) {
                shortcuts_overlay->setVisibility(!shortcuts_overlay->isVisible());
            } else if (input->type_ == InputEventType::QuickNoteToggle) {
                notes_overlay->setVisibility(!notes_overlay->isVisible());
            } else if (input->type_ == InputEventType::EmojiToggle) {
                ctx.emoji_window->setVisibility(!ctx.emoji_window->isVisible());
            } else if (input->type_ == InputEventType::WidgetsToggle && ctx.widgets.window) {
                ctx.widgets.window->setVisibility(!ctx.widgets.window->isVisible());
            } else if (input->type_ == InputEventType::OpenApp) {
                start_menu->setVisibility(false);
                search_portal->setVisibility(false);
                openIn(input->value_a_ == 0 ? "com.freebsdx.files" : "com.freebsdx.settings", "");
            } else if (input->type_ == InputEventType::SecureMenu && ctx.secure) {
                ctx.secure(input->value_a_);
            } else if (input->type_ == InputEventType::AssistantListen) {
                // Started, or brought to the front, listening (again: done talking).
                openIn("com.freebsdx.assistant", "listen");
            }
            if (std::strcmp(msg.service_name_, "com.freebsdx.ClipboardHistory") == 0 &&
                msg.opcode_ == static_cast<uint32_t>(ClipboardHistoryOpcode::HistoryChanged)) {
                if (*reload_ch) (*reload_ch)();
            }
            if (std::strcmp(msg.service_name_, "com.freebsdx.Screenshot") == 0) {
                const auto has = [&](ScreenshotOpcode o) { return msg.opcode_ == static_cast<uint32_t>(o); };
                if (has(ScreenshotOpcode::ScreenshotTaken)) {
                    ScreenshotResponse r{};
                    std::memcpy(&r, msg.payload_, sizeof(r));
                    ctx.capture.taken(r);
                } else if (has(ScreenshotOpcode::RecordingChanged)) {
                    ScreenshotRecordingState st{};
                    std::memcpy(&st, msg.payload_, sizeof(st));
                    ctx.capture.recording(st);
                } else if (has(ScreenshotOpcode::CaptureBar)) {
                    uint32_t part = 0;
                    std::memcpy(&part, msg.payload_, sizeof(part));
                    if (g_capture) g_capture(part, false);
                }
                return;
            }

            // Media player state changed — update QS panel controls
            if (std::strcmp(msg.service_name_, "com.freebsdx.MediaPlayer") == 0 &&
                msg.opcode_ == static_cast<uint32_t>(MediaPlayerOpcode::StateChanged)) {
                MediaPlayerState st{};
                std::memcpy(&st, msg.payload_, sizeof(st));
                update_mp_ui(st);
                return;
            }

            // Night Light state changed (schedule triggered or user toggled from another app)
            if (std::strcmp(msg.service_name_, "com.freebsdx.NightLight") == 0 &&
                msg.opcode_ == static_cast<uint32_t>(NightLightOpcode::StateChanged)) {
                NightLightState st{};
                std::memcpy(&st, msg.payload_, sizeof(st));
                update_nl_ui(st);
                return;
            }

            // Volume changed (keyboard keys or another client) — show OSD
            if (std::strcmp(msg.service_name_, "com.freebsdx.Audio") == 0 &&
                msg.opcode_ == static_cast<uint32_t>(AudioOpcode::VolumeChanged)) {
                AudioVolumeState st{};
                std::memcpy(&st, msg.payload_, sizeof(st));
                if (volumeChanged(st.volume_, st.muted_)) {
                    const std::string icon = st.muted_ ? ICON_MUTE : fbx::shared::iconAt(ICON_VOLUME, st.volume_ / 100.0);
                    (*show_osd)(icon, static_cast<int>(st.volume_));
                }
                if (rebuild_aout && *rebuild_aout) (*rebuild_aout)();   // (an output came, went, or was chosen)
            }

            // Power state changed — update battery indicator
            if (std::strcmp(msg.service_name_, "com.freebsdx.Power") == 0 &&
                msg.opcode_ == static_cast<uint32_t>(PowerOpcode::PowerChanged)) {
                PowerState ps{};
                std::memcpy(&ps, msg.payload_, sizeof(ps));
                (*update_battery)(ps);
                onBatteryReading(ps);
            }

            // Settings' Open Recovery: the computer restarts, once the open apps have closed
            if (std::strcmp(msg.service_name_, "com.freebsdx.Power") == 0 &&
                msg.opcode_ == static_cast<uint32_t>(PowerOpcode::RebootRecovery)) {
                leaveDesktop("Restart Anyway", [] { if (g_shell_xbus) g_shell_xbus->Call("com.freebsdx.Power", static_cast<uint32_t>(PowerOpcode::RebootRecovery), {}, nullptr); });
            }

            // Updates available — refresh badge and post one notification
            if (std::strcmp(msg.service_name_, "com.freebsdx.Update") == 0 &&
                msg.opcode_ == static_cast<uint32_t>(UpdateOpcode::UpdatesAvailable)) {
                UpdateAvailableState st{};
                std::memcpy(&st, msg.payload_, sizeof(st));
                update_upd_btn(st.count_);
                noticeUpdates(st);
            }

            if (std::strcmp(msg.service_name_, "com.freebsdx.PkgUpdates") == 0) updateState(msg);

            // Color filter toggled, type or intensity changed
            if (std::strcmp(msg.service_name_, "com.freebsdx.ColorFilter") == 0 &&
                msg.opcode_ == static_cast<uint32_t>(ColorFilterOpcode::StateChanged)) {
                ColorFilterState st{};
                std::memcpy(&st, msg.payload_, sizeof(st));
                update_cf_ui(st);
                return;
            }

            // Keyboard backlight brightness changed (Fn key or external tool)
            if (std::strcmp(msg.service_name_, "com.freebsdx.KeyboardBacklight") == 0 &&
                msg.opcode_ == static_cast<uint32_t>(KeyboardBacklightOpcode::StateChanged)) {
                KeyboardBacklightState st{};
                std::memcpy(&st, msg.payload_, sizeof(st));
                update_kb_bl_ui(st);
                return;
            }

            // Airplane mode toggled — sync switch + Wi-Fi/BT switches
            if (std::strcmp(msg.service_name_, "com.freebsdx.AirplaneMode") == 0 &&
                msg.opcode_ == static_cast<uint32_t>(AirplaneModeOpcode::StateChanged)) {
                AirplaneModeState st{};
                std::memcpy(&st, msg.payload_, sizeof(st));
                update_ap_ui(st);
                return;
            }

            // Mic mute toggled (by any client) — sync QS switch + status label
            if (std::strcmp(msg.service_name_, "com.freebsdx.MicMute") == 0 &&
                msg.opcode_ == static_cast<uint32_t>(MicMuteOpcode::StateChanged)) {
                MicMuteState st{};
                std::memcpy(&st, msg.payload_, sizeof(st));
                update_mic_mute_ui(st);
                return;
            }

            // Reduce motion toggled externally (e.g. Accessibility settings)
            if (std::strcmp(msg.service_name_, "com.freebsdx.ReduceMotion") == 0 &&
                msg.opcode_ == static_cast<uint32_t>(ReduceMotionOpcode::StateChanged)) {
                ReduceMotionState st{};
                std::memcpy(&st, msg.payload_, sizeof(st));
                update_reduce_motion_ui(st);
                return;
            }

            // The input method's list of choices (Hanja): its rows, then the list.
            if (std::strcmp(msg.service_name_, "com.freebsdx.InputMethod") == 0 &&
                msg.opcode_ == static_cast<uint32_t>(ImOpcode::ChoiceRow)) {
                ImChoiceRow r{};
                std::memcpy(&r, msg.payload_, sizeof(r));
                r.text_[sizeof(r.text_) - 1] = r.note_[sizeof(r.note_) - 1] = '\0';
                if (r.row_ < g_ime_rows.size()) g_ime_rows[r.row_] = r;
                return;
            }
            if (std::strcmp(msg.service_name_, "com.freebsdx.InputMethod") == 0 &&
                msg.opcode_ == static_cast<uint32_t>(ImOpcode::Choices)) {
                ImChoices l{};
                std::memcpy(&l, msg.payload_, sizeof(l));
                showImeChoices(l);
                return;
            }

            // Do Not Disturb, turned on or off in Settings, or its time is over
            if (std::strcmp(msg.service_name_, "com.freebsdx.DoNotDisturb") == 0 &&
                msg.opcode_ == static_cast<uint32_t>(DoNotDisturbOpcode::StateChanged)) {
                DoNotDisturbState st{};
                std::memcpy(&st, msg.payload_, sizeof(st));
                qs_dnd_switch->setValue(st.enabled_ != 0);
                XApplication::requestFrame();
                return;
            }

            // Wake lock expired or was cancelled externally
            if (std::strcmp(msg.service_name_, "com.freebsdx.WakeLock") == 0 &&
                msg.opcode_ == static_cast<uint32_t>(WakeLockOpcode::StateChanged)) {
                WakeLockState st{};
                std::memcpy(&st, msg.payload_, sizeof(st));
                update_wl_ui(st);
                return;
            }

            // Calendar changed, or a reminder came — refresh upcoming events list
            if (std::strcmp(msg.service_name_, "com.freebsdx.Calendar") == 0 &&
                (msg.opcode_ == static_cast<uint32_t>(CalendarOpcode::EventReminder) ||
                 msg.opcode_ == static_cast<uint32_t>(CalendarOpcode::Changed))) {
                ctx.calendar.changed();
                return;
            }
            if (std::strcmp(msg.service_name_, "com.freebsdx.AppSandbox") == 0 &&
                msg.opcode_ == static_cast<uint32_t>(AppSandboxOpcode::ConsentRequested)) {
                AppSandboxConsentRequest r{};
                std::memcpy(&r, msg.payload_, sizeof(r));
                if (g_show_consent) g_show_consent(r);
                return;
            }
            if (std::strcmp(msg.service_name_, "com.freebsdx.Clock") == 0 && msg.opcode_ == static_cast<uint32_t>(ClockOpcode::Changed)) {
                if (g_see_ringing) g_see_ringing();
                return;
            }
            if (std::strcmp(msg.service_name_, "com.freebsdx.Print") == 0 &&
                msg.opcode_ == static_cast<uint32_t>(PrintSpoolerOpcode::Show)) {
                PrintShow s{};
                std::memcpy(&s, msg.payload_, sizeof(s));
                if (g_show_print) g_show_print(s);
                return;
            }
            if (std::strcmp(msg.service_name_, "com.freebsdx.AppTimeLimit") == 0 &&
                msg.opcode_ == static_cast<uint32_t>(AppTimeLimitOpcode::LimitReached)) {
                AppTimeLimitReached r{};
                std::memcpy(&r, msg.payload_, sizeof(r));
                if (g_show_times_up) g_show_times_up(r);
                return;
            }
            if (std::strcmp(msg.service_name_, "com.freebsdx.MonoAudio") == 0 &&
                msg.opcode_ == static_cast<uint32_t>(MonoAudioOpcode::StateChanged)) {
                MonoAudioState st{};
                std::memcpy(&st, msg.payload_, sizeof(st));
                update_monoaud_ui(st);
                return;
            }
}

namespace {
std::atomic<int64_t> g_volume_seen{-1};   // volume | muted << 8; -1: not yet
}

void volumeSeen(uint32_t volume, uint32_t muted) noexcept {
    g_volume_seen = static_cast<int64_t>(volume) | static_cast<int64_t>(muted ? 1 : 0) << 8;
}

bool volumeChanged(uint32_t volume, uint32_t muted) noexcept {
    const int64_t now = static_cast<int64_t>(volume) | static_cast<int64_t>(muted ? 1 : 0) << 8;
    return g_volume_seen.exchange(now) != now;
}
