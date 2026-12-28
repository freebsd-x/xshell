// Two cards the compositor asks for: Screen Time's "Time's up" (an app's daily limit), and
// the first-use permission question (g_show_times_up, g_show_consent). (Moved out of main.cc as it was.)
#include "shell_panels.h"
#include "shared/icons.h"
#include "xkit/application.h"
#include "xkit/element.h"
#include <cstring>
#include <sstream>
#include <string>

// A button chosen with Tab before the question came, or in it, isn't pressed by the next Enter.
// (A field being typed in keeps the keyboard.)
void letGo() {
    const auto now = XApplication::getFocusedElement();
    if (const auto node = now ? now->getRenderNode() : nullptr; node && node->cursor() == CursorShape::Pointer) XApplication::requestFocus(nullptr);
}

CardWidgets buildCards() {
    // ── Screen Time "Time's up" card ─────────────────────────────────────────
    // Shown when an app reaches its daily limit (AppTimeLimit LimitReached):
    // close the app now, or allow 15 more minutes today.
    auto tu_app_id = std::make_shared<std::string>();
    auto tu_title  = std::make_shared<TextWidget>(tr("Time's up"), textSize(TextRole::Title));
    tu_title->setColor(ThemeRole::Text);
    auto tu_msg = std::make_shared<TextWidget>("", textSize(TextRole::Body));
    tu_msg->setColor(ThemeRole::TextSecondary);
    auto tu_overlay_ptr = std::make_shared<std::shared_ptr<Widget>>(nullptr);
    auto tu_send = [tu_app_id, tu_overlay_ptr](AppTimeLimitOpcode op, uint32_t minutes) {
        if (*tu_overlay_ptr) (*tu_overlay_ptr)->setVisibility(false);
        letGo();
        if (!g_shell_xbus || tu_app_id->empty()) return;
        AppTimeLimitAppRequest req{};
        std::strncpy(req.app_id_, tu_app_id->c_str(), sizeof(req.app_id_) - 1);
        req.minutes_ = minutes;
        g_shell_xbus->Call("com.freebsdx.AppTimeLimit", static_cast<uint32_t>(op),
                           {reinterpret_cast<const uint8_t*>(&req), sizeof(req)}, nullptr);
    };
    auto tu_more_btn = std::make_shared<ButtonWidget>(tr("15 more minutes"),
        [tu_send]() { tu_send(AppTimeLimitOpcode::Extend, 15); });
    auto tu_close_btn = std::make_shared<ButtonWidget>(tr("Close app"),
        [tu_send]() { tu_send(AppTimeLimitOpcode::CloseApp, 0); });
    auto tu_btn_row = std::make_shared<FlexRow>(std::vector<std::shared_ptr<Widget>>{
        std::make_shared<Spacer>(1, 1, true),
        tu_more_btn, std::make_shared<Spacer>(10, 1), tu_close_btn
    });
    auto tu_col = std::make_shared<FlexColumn>(std::vector<std::shared_ptr<Widget>>{
        tu_title, std::make_shared<Spacer>(1, 8), tu_msg, std::make_shared<Spacer>(1, 16), tu_btn_row
    });
    tu_col->setPadding(16);
    // Bound the rows to the card's width; otherwise the button row's flexible
    // spacer grows to the column's unbounded 100000 px and the buttons land
    // off-screen.
    tu_col->setCrossAxisAlignment(CrossAxisAlignment::Stretch);
    auto tu_overlay = std::make_shared<ContainerWidget>(tu_col);
    tu_overlay->setBackgroundColor(ThemeRole::Background, 0.97f);
    tu_overlay->setFixedSize(420, 150);
    tu_overlay->setVisibility(false);
    *tu_overlay_ptr = tu_overlay;

    // ── First-use permission card ────────────────────────────────────────────
    // A sandboxed app asked for the camera / microphone / screen for the first
    // time; its request waits until the user answers here (SetPermission).
    auto pc_app_id = std::make_shared<std::string>();
    auto pc_perm   = std::make_shared<uint32_t>(0);
    auto pc_title  = std::make_shared<TextWidget>("", textSize(TextRole::Subtitle));
    pc_title->setColor(ThemeRole::Text);
    auto pc_msg = std::make_shared<TextWidget>("", textSize(TextRole::Body));
    pc_msg->setColor(ThemeRole::TextSecondary);
    auto pc_hosts = std::make_shared<FlexColumn>();   // network: each host it asks for
    auto pc_overlay_ptr = std::make_shared<std::shared_ptr<Widget>>(nullptr);
    // A press meant for what was there before (another question, a window) isn't an answer.
    auto pc_since = std::make_shared<std::chrono::steady_clock::time_point>();
    auto pc_answer = [pc_app_id, pc_perm, pc_overlay_ptr, pc_since](bool allow) {
        if (std::chrono::steady_clock::now() - *pc_since < std::chrono::milliseconds(400)) return;
        if (*pc_overlay_ptr) (*pc_overlay_ptr)->setVisibility(false);
        letGo();
        if (!g_shell_xbus || pc_app_id->empty()) return;
        AppSandboxPermRequest req{};
        std::strncpy(req.identifier_, pc_app_id->c_str(), sizeof(req.identifier_) - 1);
        req.permission_ = *pc_perm;
        req.allowed_    = allow ? 1u : 0u;
        g_shell_xbus->Call("com.freebsdx.AppSandbox", static_cast<uint32_t>(AppSandboxOpcode::SetPermission),
                           {reinterpret_cast<const uint8_t*>(&req), sizeof(req)}, nullptr);
    };
    auto pc_deny_btn  = std::make_shared<ButtonWidget>(tr("Don't Allow"), [pc_answer]() { pc_answer(false); });
    auto pc_allow_btn = std::make_shared<ButtonWidget>(tr("Allow"), [pc_answer]() { pc_answer(true); });
    auto pc_btn_row = std::make_shared<FlexRow>(std::vector<std::shared_ptr<Widget>>{
        std::make_shared<Spacer>(1, 1, true),
        pc_deny_btn, std::make_shared<Spacer>(10, 1), pc_allow_btn
    });
    auto pc_col = std::make_shared<FlexColumn>(std::vector<std::shared_ptr<Widget>>{
        pc_title, std::make_shared<Spacer>(1, 8), pc_msg, pc_hosts,
        std::make_shared<Spacer>(1, 16), pc_btn_row
    });
    pc_col->setPadding(16);
    pc_col->setCrossAxisAlignment(CrossAxisAlignment::Stretch);
    auto pc_overlay = std::make_shared<ContainerWidget>(pc_col);
    pc_overlay->setBackgroundColor(ThemeRole::Background, 0.97f);
    pc_overlay->setFixedSize(460, 150);
    pc_overlay->setVisibility(false);
    *pc_overlay_ptr = pc_overlay;
    g_show_consent = [pc_since, pc_app_id, pc_perm, pc_title, pc_msg, pc_hosts, pc_overlay](const AppSandboxConsentRequest& r) {
        char id[sizeof(r.identifier_) + 1]{}, name[sizeof(r.display_name_) + 1]{};
        std::memcpy(id, r.identifier_, sizeof(r.identifier_));
        std::memcpy(name, r.display_name_, sizeof(r.display_name_));
        const char* what = r.permission_ == 1 ? "your camera"
                         : r.permission_ == 2 ? "your microphone"
                         : r.permission_ == 5 ? "your screen (screen capture)"
                                              : "a protected resource";
        *pc_app_id = id;
        *pc_perm   = r.permission_;
        *pc_since  = std::chrono::steady_clock::now();
        const std::string app = name[0] ? name : id;
                pc_title->setText(trf("Allow {0}?", {app}));
        pc_msg->setText(r.permission_ == 0 ? trf("{0} would like to send and receive data with:", {app})
                                           : trf("{0} would like to use {1}.", {app, tr(what)}));
        char detail[sizeof(r.detail_) + 1]{};
        std::memcpy(detail, r.detail_, sizeof(r.detail_));
        std::istringstream lines(r.permission_ == 0 ? detail : "");
        size_t n = 0;
        pc_hosts->clearChildren();
        for (std::string line; n < 4 && std::getline(lines, line); ++n) {
            auto h = std::make_shared<TextWidget>(line, textSize(TextRole::Body));
            h->setColor(ThemeRole::Text);
            pc_hosts->addChild(h);
        }
        // The AI on this computer: how much is fetched, and from where. Asked each time.
        if (r.permission_ == kConsentLocalAi) {
            std::istringstream sizes(detail);
            uint64_t model = 0, speech = 0;
            sizes >> model >> speech;
            const auto shown = [](uint64_t bytes) {
                char t[32];
                std::snprintf(t, sizeof(t), bytes >= 1'000'000'000 ? "%.1f GB" : "%.0f MB", static_cast<double>(bytes) / (bytes >= 1'000'000'000 ? 1e9 : 1e6));
                return std::string(t);
            };
            pc_title->setText(tr("Set up an AI on this computer?"));
            pc_msg->setText(trf("{0} would like to have these fetched from huggingface.co:", {app}));
            for (const std::string& line : {trf("The model, Qwen2.5 1.5B: {0}", {shown(model)}), speech ? trf("The speech model, Whisper base: {0}", {shown(speech)}) : std::string()}) {
                if (line.empty()) continue;
                auto h = std::make_shared<TextWidget>(line, textSize(TextRole::Body));
                h->setColor(ThemeRole::Text);
                pc_hosts->addChild(h);
                ++n;
            }
        }
        pc_overlay->setFixedSize(460, 150 + 18 * static_cast<float>(n));
        letGo();
        pc_overlay->setVisibility(true);
    };
    g_show_times_up = [tu_app_id, tu_msg, tu_overlay](const AppTimeLimitReached& r) {
        char id[sizeof(r.app_id_) + 1]{}, name[sizeof(r.app_name_) + 1]{};
        std::memcpy(id, r.app_id_, sizeof(r.app_id_));
        std::memcpy(name, r.app_name_, sizeof(r.app_name_));
        *tu_app_id = id;
                tu_msg->setText(trf("{0} has reached today's {1}-minute limit.", {std::string(name[0] ? name : id), std::to_string(r.limit_minutes_)}));
        letGo();
        tu_overlay->setVisibility(true);
    };

    return {tu_overlay, pc_overlay};
}
