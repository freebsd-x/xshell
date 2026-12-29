// ── xshell panel builders: networking: Wi-Fi, VPN, proxy, DNS, remote access, connections ──
// Definitions of buildXPanel(ctx) functions declared in shell_panels.h (see
// there for ShellContext and the `using namespace` rationale). One of six
// files split by area from the former shell_panels.cc so they compile in
// parallel and each compiler process stays small.
#include "shell_panels.h"
#include "xkit/application.h"
#include <format>
#include <cerrno>
#include <cstring>
#include <algorithm>
#include <iterator>
#include <ctime>
#include <thread>
#include "shared/icons.h"

// A saved network that couldn't be changed: says why.
static void sayWifiProblem(const XBusMessage& r) {
    SavedWifiResult res{};
    std::memcpy(&res, r.payload_, sizeof(res));
    if (res.ok_ || !g_shell_xbus) return;
    res.message_[sizeof(res.message_) - 1] = '\0';
    NotificationPayload note{};
    note.timeout_ms_ = 6000;
    std::strncpy(note.app_name_, tr("Wi-Fi").c_str(), sizeof(note.app_name_) - 1);
    std::strncpy(note.title_, tr("Saved network not changed").c_str(), sizeof(note.title_) - 1);
    std::strncpy(note.message_, res.message_, sizeof(note.message_) - 1);
    g_shell_xbus->Call("com.freebsdx.Notification", static_cast<uint32_t>(NotificationOpcode::Post),
                       {reinterpret_cast<const uint8_t*>(&note), sizeof(note)}, nullptr);
}

// Network + Wi-Fi (absorbed into Quick Settings). Connection status widgets
// (conn/ip/signal/bandwidth) + rx/tx sparklines + a scan-result list + an inline
// Wi-Fi connect panel (SSID label + password input + Join/Cancel, hidden until a
// secured network's "→" is tapped) + a paged scan loader (do_scan_page, weak-self
// recursive) + a Disconnect button. The connect-form widgets stay builder-local
// (held by wifi_connect_col / captured by do_scan_page); only the status widgets,
// sparklines, scan list, connect col, scan loader, and disconnect button escape
// (they hit the card/broadcast/timer/OnConnect sites). Behaviour identical to the
// former inline block.
void buildNetworkWifiPanel(ShellContext& ctx) {
    ctx.qp_conn_w   = std::make_shared<TextWidget>(ICON_RING " " + tr("Not connected"), textSize(TextRole::Body));
    ctx.qp_ip_w     = std::make_shared<TextWidget>("", textSize(TextRole::Body));
    ctx.qp_signal_w = std::make_shared<TextWidget>("", textSize(TextRole::Body));
    ctx.qp_bw_w     = std::make_shared<TextWidget>("", textSize(TextRole::Body));
    ctx.qp_ip_w->setColor(ThemeRole::TextSecondary);
    ctx.qp_signal_w->setColor(ThemeRole::TextSecondary);
    ctx.qp_bw_w->setColor(ThemeRole::TextSecondary);

    // Network speed sparklines
    ctx.net_rx_spark_lbl = std::make_shared<TextWidget>(ICON_ARROW_DOWN " " ICON_SPARK_1 ICON_SPARK_1 ICON_SPARK_1 ICON_SPARK_1 ICON_SPARK_1 ICON_SPARK_1 ICON_SPARK_1 ICON_SPARK_1 ICON_SPARK_1 ICON_SPARK_1, textSize(TextRole::Caption));
    ctx.net_tx_spark_lbl = std::make_shared<TextWidget>(ICON_ARROW_UP " " ICON_SPARK_1 ICON_SPARK_1 ICON_SPARK_1 ICON_SPARK_1 ICON_SPARK_1 ICON_SPARK_1 ICON_SPARK_1 ICON_SPARK_1 ICON_SPARK_1 ICON_SPARK_1, textSize(TextRole::Caption));
    ctx.net_rx_spark_lbl->setFontFamily("monospace");
    ctx.net_tx_spark_lbl->setFontFamily("monospace");
    ctx.net_rx_spark_lbl->setColor(ThemeRole::Success);
    ctx.net_tx_spark_lbl->setColor(ThemeRole::Warning);

    ctx.qp_net_list = std::make_shared<FlexColumn>(std::vector<std::shared_ptr<Widget>>{});
    ctx.qp_net_list->setCrossAxisAlignment(CrossAxisAlignment::Stretch);
    ctx.qp_net_list->setGap(2);

    // Wi-Fi connect panel — shown inline when user taps "→" on a secured network.
    ctx.wifi_connect_col     = std::make_shared<FlexColumn>();
    auto wifi_selected_ssid  = std::make_shared<std::string>();
    auto wifi_ssid_lbl       = std::make_shared<TextWidget>("", textSize(TextRole::Caption));
    wifi_ssid_lbl->setColor(ThemeRole::AccentText);
    auto wifi_pass_input     = std::make_shared<TextInputWidget>();
    wifi_pass_input->setPlaceholder(tr("Password (empty if saved)"));
    wifi_pass_input->setAccessibilityLabel(tr("Password"));
    wifi_pass_input->setPasswordMode(true);
    wifi_pass_input->setFixedSize(0, 28);
    wifi_pass_input->setFlexGrow(1.0f);
    auto wifi_eye = std::make_shared<TextWidget>(ICON_EYE, textSize(TextRole::Body));
    auto wifi_show_btn = std::make_shared<ButtonWidget>(wifi_eye);
    wifi_show_btn->setFixedSize(28, 28);
    auto wifi_show = [wifi_pass_input, wifi_eye, btn = std::weak_ptr<ButtonWidget>(wifi_show_btn)](bool shown) {
        wifi_pass_input->setPasswordMode(!shown);
        wifi_eye->setText(shown ? ICON_EYE_OFF : ICON_EYE);
        if (auto b = btn.lock()) b->setAccessibilityLabel(tr(shown ? "Hide the password" : "Show the password"));
    };
    wifi_show(false);
    wifi_show_btn->setOnPressed([wifi_pass_input, wifi_show] {
        wifi_show(wifi_pass_input->passwordMode());
        wifi_pass_input->focus();
        fbx::xkit::XApplication::requestFrame();
    });
    auto wifi_pass_row = std::make_shared<FlexRow>(std::vector<std::shared_ptr<Widget>>{wifi_pass_input, wifi_show_btn});
    wifi_pass_row->setGap(6);
    wifi_pass_row->setFixedSize(0, 28);
    wifi_pass_row->setCrossAxisAlignment(CrossAxisAlignment::Center);
    auto wifi_join = [wifi_connect_col = ctx.wifi_connect_col, wifi_selected_ssid, wifi_pass_input]() {
            if (!g_shell_xbus || wifi_selected_ssid->empty()) return;
            WifiConnectRequest req{};
            std::strncpy(req.ssid_,       wifi_selected_ssid->c_str(), sizeof(req.ssid_) - 1);
            std::strncpy(req.passphrase_, wifi_pass_input->getText().c_str(), sizeof(req.passphrase_) - 1);
            g_shell_xbus->Call("com.freebsdx.Network",
                static_cast<uint32_t>(NetworkOpcode::Connect),
                {reinterpret_cast<const uint8_t*>(&req), sizeof(req)}, nullptr);
            wifi_pass_input->setText("");
            wifi_connect_col->setVisibility(false);
        };
    auto wifi_join_btn = std::make_shared<ButtonWidget>(tr("Join"), wifi_join);
    wifi_pass_input->setOnSubmit([wifi_join](const std::string&) { fbx::xkit::XApplication::post(wifi_join); });
    wifi_join_btn->setBackgroundColor(ThemeRole::AccentFill);
    wifi_join_btn->setColor(ThemeRole::OnAccent);
    wifi_join_btn->setFixedSize(60, 28);
    auto wifi_cancel_btn = std::make_shared<ButtonWidget>(tr("Cancel"),
        [wifi_connect_col = ctx.wifi_connect_col, wifi_pass_input]() { wifi_pass_input->setText(""); wifi_connect_col->setVisibility(false); });
    wifi_cancel_btn->setFixedSize(60, 28);
    auto wifi_join_row = std::make_shared<FlexRow>(std::vector<std::shared_ptr<Widget>>{
        wifi_join_btn, std::make_shared<Spacer>(6, 1), wifi_cancel_btn
    });
    {
        std::vector<std::shared_ptr<Widget>> ch{
            wifi_ssid_lbl,
            std::make_shared<Spacer>(1, 4),
            wifi_pass_row,
            std::make_shared<Spacer>(1, 6),
            wifi_join_row,
        };
        for (auto& c : ch) ctx.wifi_connect_col->addChild(c);
    }
    ctx.wifi_connect_col->setBackgroundColor(ThemeRole::Surface);
    ctx.wifi_connect_col->setPadding(8);
    ctx.wifi_connect_col->setVisibility(false);

    // Paged scan loader — uses weak_ptr self-reference to avoid circular shared_ptr
    ctx.do_scan_page = std::make_shared<std::function<void(uint32_t, bool)>>();
    *ctx.do_scan_page = [qp_net_list = ctx.qp_net_list, wifi_connect_col = ctx.wifi_connect_col,
                     wifi_selected_ssid, wifi_ssid_lbl, wifi_pass_input, wifi_show,
                     asked = std::make_shared<uint32_t>(0),   // (asked for again before it's all here: the last one fills it)
                     do_scan_weak = std::weak_ptr<std::function<void(uint32_t, bool)>>(ctx.do_scan_page)](
                        uint32_t page, bool cached_only) {
        if (!g_shell_xbus) return;
        WifiScanRequest req{};
        req.page_ = page;
        req.cached_only_ = cached_only ? 1 : 0;
        if (page == 0) ++*asked;
        g_shell_xbus->Call("com.freebsdx.Network",
            static_cast<uint32_t>(NetworkOpcode::Scan),
            {reinterpret_cast<const uint8_t*>(&req), sizeof(req)},
            [qp_net_list, wifi_connect_col, wifi_selected_ssid,
             wifi_ssid_lbl, wifi_pass_input, wifi_show, do_scan_weak, page, asked, mine = *asked](const XBusMessage& resp) {
                if (mine != *asked) return;
                WifiScanPage pg{};
                std::memcpy(&pg, resp.payload_, sizeof(pg));
                if (pg.page_ == 0) qp_net_list->clearChildren();
                if (pg.valid_) {
                    const auto& net = pg.network_;
                    std::string ssid = std::string(net.ssid_);
                    bool is_secure   = net.is_secure_ != 0;
                    bool is_active   = (!ssid.empty() && ssid == g_wifi_ssid);

                    auto name_lbl = std::make_shared<TextWidget>(
                        signalBars(net.signal_strength_) + "  " + ssid
                        + (is_secure ? " " ICON_LOCK : ""), textSize(TextRole::Body));
                    name_lbl->setColor(is_active
                        ? ThemeRole::Success
                        : ThemeRole::Text);

                    // The whole row is the button. (It was the arrow alone: a click on the name
                    // did nothing but put the panel away.)
                    auto mark = std::make_shared<TextWidget>(is_active ? ICON_CHECK : ICON_ARROW_RIGHT, textSize(TextRole::Body));
                    auto row = std::make_shared<FlexRow>(
                        std::vector<std::shared_ptr<Widget>>{
                            name_lbl, std::make_shared<Spacer>(1, 1, true), mark, std::make_shared<Spacer>(8, 1)});   // (the scroll bar's)
                    row->setGap(4);
                    row->setCrossAxisAlignment(CrossAxisAlignment::Center);
                    row->setFlexGrow(1.0f);
                    auto conn_btn = std::make_shared<ButtonWidget>(row,
                        [ssid, is_secure, wifi_connect_col,
                         wifi_selected_ssid, wifi_ssid_lbl, wifi_pass_input, wifi_show]() {
                            if (!g_shell_xbus) return;
                            if (!is_secure) {
                                WifiConnectRequest req{};
                                std::strncpy(req.ssid_, ssid.c_str(), sizeof(req.ssid_) - 1);
                                g_shell_xbus->Call("com.freebsdx.Network",
                                    static_cast<uint32_t>(NetworkOpcode::Connect),
                                    {reinterpret_cast<const uint8_t*>(&req), sizeof(req)}, nullptr);
                            } else {
                                *wifi_selected_ssid = ssid;
                                wifi_ssid_lbl->setText(trf("Connect to: {0}", {ssid}));
                                wifi_pass_input->setText("");
                                wifi_show(false);
                                wifi_connect_col->setVisibility(true);
                                fbx::xkit::XApplication::post([wifi_pass_input] { wifi_pass_input->focus(); });   // (once it's there)
                            }
                        });
                    conn_btn->setFixedSize(0, 32);
                    conn_btn->setPadding(4);
                    conn_btn->setBorderRadius(radius::control);
                    conn_btn->setBackgroundColor(ThemeRole::Surface);
                    conn_btn->setAccessibilityLabel(is_active ? ssid + ", " + tr("Connected") : trf("Connect to: {0}", {ssid}));
                    qp_net_list->addChild(conn_btn);
                }
                if (pg.has_more_ && page < 15) {
                    if (auto fn = do_scan_weak.lock()) (*fn)(page + 1, true);
                }
            });
    };

    ctx.qp_disc_btn = std::make_shared<ButtonWidget>(tr("Disconnect"), []() {
        if (!g_shell_xbus) return;
        g_shell_xbus->Call("com.freebsdx.Network",
            static_cast<uint32_t>(NetworkOpcode::Disconnect), {}, nullptr);
    });
    ctx.qp_disc_btn->setVisibility(false);
}

// Airplane Mode (cross-coupled). A switch bound to com.freebsdx.AirplaneMode
// SetEnabled; enabling it immediately clears the sibling Wi-Fi/Bluetooth QS
// switches, and update_ap_ui restores them from the reported state. Those sibling
// switches (qs_wifi_switch/qs_bt_switch) are main()-locals passed by const-ref —
// program lifetime, so capturing copies in the escaping closures is safe.
// Behaviour identical to the former inline block.
void buildAirplaneModePanel(ShellContext& ctx,
                                   const std::shared_ptr<SwitchWidget>& qs_wifi_switch,
                                   const std::shared_ptr<SwitchWidget>& qs_bt_switch) {
    ctx.ap_switch = std::make_shared<SwitchWidget>(false);
    ctx.ap_switch->setOnChanged([ap_switch = ctx.ap_switch, qs_wifi_switch, qs_bt_switch](bool on) {
        if (!g_shell_xbus) return;
        AirplaneModeEnableRequest req{};
        req.enabled_ = on ? 1u : 0u;
        g_shell_xbus->Call("com.freebsdx.AirplaneMode",
            static_cast<uint32_t>(AirplaneModeOpcode::SetEnabled),
            {reinterpret_cast<const uint8_t*>(&req), sizeof(req)}, nullptr);
        // Immediately reflect disabled radios in the existing QS switches
        if (on) {
            qs_wifi_switch->setValue(false);
            qs_bt_switch->setValue(false);
        }
    });

    ctx.update_ap_ui = [ap_switch = ctx.ap_switch, qs_wifi_switch, qs_bt_switch]
                       (const AirplaneModeState& st) {
        ap_switch->setValue(st.enabled_ != 0);
        if (st.enabled_) {
            qs_wifi_switch->setValue(false);
            qs_bt_switch->setValue(false);
        } else {
            qs_wifi_switch->setValue(st.wifi_was_on_ != 0);
            qs_bt_switch->setValue(st.bt_was_on_ != 0);
        }
    };
}
