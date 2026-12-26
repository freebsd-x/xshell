// ── xshell panel builders: display: brightness, colour, scaling, night light, lock and screen saver, GPU ──
// Definitions of buildXPanel(ctx) functions declared in shell_panels.h (see
// there for ShellContext and the `using namespace` rationale). One of six
// files split by area from the former shell_panels.cc so they compile in
// parallel and each compiler process stays small.
#include "shared/aside.h"
#include "shell_panels.h"
#include "xkit/application.h"
#include "xkit/translator.h"
#include <format>
#include <cerrno>
#include <cstring>
#include <algorithm>
#include <iterator>
#include <ctime>
#include <thread>
#include "shared/icons.h"

// Color Filter. An enable switch (SetEnabled) + a 4-way colour-blindness type
// button row (Normal/Deuter./Protan./Tritan. → SetType) + a monochrome switch
// (SetMonochrome) + an intensity slider/label (SetIntensity). update_cf_ui (fed by
// a GetState reply + broadcast + timer) reflects all controls (highlighting the
// active type button). kCfTypeLabels stays a builder-local static. Behaviour
// identical to the former inline block.
void buildColorFilterPanel(ShellContext& ctx) {
    ctx.cf_switch = std::make_shared<SwitchWidget>(false);
    ctx.cf_switch->setOnChanged([](bool on) {
        if (!g_shell_xbus) return;
        ColorFilterEnableRequest req{};
        req.enabled_ = on ? 1u : 0u;
        g_shell_xbus->Call("com.freebsdx.ColorFilter",
            static_cast<uint32_t>(ColorFilterOpcode::SetEnabled),
            {reinterpret_cast<const uint8_t*>(&req), sizeof(req)}, nullptr);
    });

    static const char* kCfTypeLabels[] = { "Normal", "Deuter.", "Protan.", "Tritan." };
    ctx.cf_type_btns = std::make_shared<std::array<std::shared_ptr<ButtonWidget>, 4>>();
    for (int i = 0; i < 4; ++i) {
        (*ctx.cf_type_btns)[i] = std::make_shared<ButtonWidget>(kCfTypeLabels[i], [i]() {
            if (!g_shell_xbus) return;
            ColorFilterTypeRequest req{};
            req.type_ = static_cast<uint32_t>(i);
            g_shell_xbus->Call("com.freebsdx.ColorFilter",
                static_cast<uint32_t>(ColorFilterOpcode::SetType),
                {reinterpret_cast<const uint8_t*>(&req), sizeof(req)}, nullptr);
        });
        (*ctx.cf_type_btns)[i]->setFontSize(textSize(TextRole::Caption));
        (*ctx.cf_type_btns)[i]->setFixedSize(58, 24);
        (*ctx.cf_type_btns)[i]->setBackgroundColor(ThemeRole::Surface);
    }
    ctx.cf_type_row = std::make_shared<FlexRow>(std::vector<std::shared_ptr<Widget>>{
        (*ctx.cf_type_btns)[0],
        std::make_shared<Spacer>(4, 1),
        (*ctx.cf_type_btns)[1],
        std::make_shared<Spacer>(4, 1),
        (*ctx.cf_type_btns)[2],
        std::make_shared<Spacer>(4, 1),
        (*ctx.cf_type_btns)[3],
    });

    ctx.cf_mono_switch = std::make_shared<SwitchWidget>(false);
    ctx.cf_mono_switch->setOnChanged([](bool on) {
        if (!g_shell_xbus) return;
        ColorFilterToggleRequest req{};
        req.enabled_ = on ? 1u : 0u;
        g_shell_xbus->Call("com.freebsdx.ColorFilter",
            static_cast<uint32_t>(ColorFilterOpcode::SetMonochrome),
            {reinterpret_cast<const uint8_t*>(&req), sizeof(req)}, nullptr);
    });

    ctx.cf_intensity_val    = std::make_shared<TextWidget>("100%", textSize(TextRole::Caption));
    ctx.cf_intensity_val->setColor(ThemeRole::TextSecondary);
    ctx.cf_intensity_slider = std::make_shared<SliderWidget>(100.0f, 0.0f, 100.0f);
    ctx.cf_intensity_slider->setOnChanged([cf_intensity_val = ctx.cf_intensity_val](float v) {
        cf_intensity_val->setText(std::format("{:.0f}%", v));
        if (!g_shell_xbus) return;
        ColorFilterIntensityRequest req{};
        req.intensity_ = static_cast<uint32_t>(v);
        g_shell_xbus->Call("com.freebsdx.ColorFilter",
            static_cast<uint32_t>(ColorFilterOpcode::SetIntensity),
            {reinterpret_cast<const uint8_t*>(&req), sizeof(req)}, nullptr);
    });
    ctx.cf_intensity_row = std::make_shared<FlexRow>(std::vector<std::shared_ptr<Widget>>{
        ctx.cf_intensity_slider,
        std::make_shared<Spacer>(6, 1),
        ctx.cf_intensity_val,
    });

    ctx.update_cf_ui = [cf_switch = ctx.cf_switch, cf_type_btns = ctx.cf_type_btns,
                        cf_mono_switch = ctx.cf_mono_switch,
                        cf_intensity_slider = ctx.cf_intensity_slider, cf_intensity_val = ctx.cf_intensity_val]
                       (const ColorFilterState& st) {
        cf_switch->setValue(st.enabled_ != 0);
        uint32_t t = std::min(st.type_, 3u);
        for (int i = 0; i < 4; ++i) {
            (*cf_type_btns)[i]->setBackgroundColor(
                (static_cast<uint32_t>(i) == t)
                    ? ThemeRole::AccentFill
                    : ThemeRole::Surface);
        }
        cf_mono_switch->setValue(st.monochrome_ != 0);
        float iv = std::clamp(static_cast<float>(st.intensity_), 0.0f, 100.0f);
        cf_intensity_slider->setValue(iv);
        cf_intensity_val->setText(std::format("{:.0f}%", iv));
    };
}

// OSD overlay (volume / brightness pop-up). Only the overlay widgets + the
// show_osd helper are created here; the brightness/volume slider re-wiring that
// fires the OSD stays in main() since it touches other panels' sliders.
void buildOsdOverlayPanel(ShellContext& ctx) {
    auto osd_icon      = std::make_shared<TextWidget>(ICON_VOLUME, textSize(TextRole::LargeTitle));
    auto osd_pct       = std::make_shared<TextWidget>("75%", textSize(TextRole::Body));
    osd_pct->setColor(ThemeRole::Text);
    auto osd_bar_fill  = std::make_shared<ContainerWidget>(nullptr);
    osd_bar_fill->setBackgroundColor(ThemeRole::Text);
    osd_bar_fill->setFixedSize(90.0f, 6.0f);
    auto osd_bar_rest  = std::make_shared<ContainerWidget>(nullptr);
    osd_bar_rest->setBackgroundColor(ThemeRole::SurfaceRaised);
    osd_bar_rest->setFixedSize(30.0f, 6.0f);
    auto osd_bar = std::make_shared<FlexRow>(std::vector<std::shared_ptr<Widget>>{
        osd_bar_fill, osd_bar_rest});
    auto osd_row = std::make_shared<FlexRow>(std::vector<std::shared_ptr<Widget>>{
        osd_icon, std::make_shared<Spacer>(12, 1),
        osd_bar,  std::make_shared<Spacer>(10, 1),
        osd_pct
    });
    // Not centred along the row: a centring row takes all the width it is given.
    // The shell's stack centres the pill, which hugs the row.
    osd_row->setCrossAxisAlignment(CrossAxisAlignment::Center);
    // The pill goes straight into the shell's centred stack, at its own size. It was
    // held in a 10000x10000 box, which stretched it (and its dark fill) over the
    // whole screen, taskbar included, every time the volume or brightness changed.
    auto osd_pill = std::make_shared<ContainerWidget>(osd_row);
    osd_pill->setBackgroundColor(ThemeRole::Background, 0.92f);
    osd_pill->setPadding(18);
    osd_pill->setVisibility(false);
    ctx.osd_overlay = osd_pill;

    // Generation counter — ensures only the latest show_osd timer hides the OSD
    auto osd_gen = std::make_shared<std::atomic<int>>(0);
    ctx.show_osd = std::make_shared<std::function<void(const std::string&, int)>>();
    *ctx.show_osd = [osd_overlay = ctx.osd_overlay, osd_icon, osd_pct, osd_bar_fill, osd_bar_rest, osd_gen]
            (const std::string& icon, int level) {
        osd_icon->setText(icon);
        osd_pct->setText(std::format("{}%", level));
        float fill = static_cast<float>(std::clamp(level, 0, 100)) * 1.2f;
        osd_bar_fill->setFixedSize(fill, 6.0f);
        osd_bar_rest->setFixedSize(120.0f - fill, 6.0f);
        osd_overlay->setVisibility(true);
        int gen = osd_gen->fetch_add(1) + 1;
        fbx::aside([osd_overlay, osd_gen, gen]() {
            std::this_thread::sleep_for(std::chrono::milliseconds(1500));
            fbx::xkit::XApplication::post([osd_overlay, osd_gen, gen]() {
                if (osd_gen->load() == gen) osd_overlay->setVisibility(false);
            });
        });
    };
}

// Night Light (compositor colour-temperature control). Temp switch + slider +
// value label, plus a schedule sub-panel (switch + from/to time inputs + Apply).
// send_nl_temp / send_nl_schedule stay builder-local helper closures. Behaviour
// is identical to the former inline block.
void buildNightLightPanel(ShellContext& ctx) {
    ctx.nl_switch   = std::make_shared<SwitchWidget>(false);
    ctx.nl_temp_val = std::make_shared<TextWidget>("4000 K", textSize(TextRole::Caption));
    ctx.nl_temp_val->setColor(ThemeRole::TextSecondary);
    // Slider: 2700 K (warm amber) → 6500 K (neutral/cool)
    ctx.nl_slider = std::make_shared<SliderWidget>(4000.0f, 2700.0f, 6500.0f);

    auto send_nl_temp = [nl_slider = ctx.nl_slider]() {
        if (!g_shell_xbus) return;
        NightLightTempRequest req{};
        req.temperature_k_ = static_cast<uint32_t>(nl_slider->value());
        g_shell_xbus->Call("com.freebsdx.NightLight",
            static_cast<uint32_t>(NightLightOpcode::SetTemperature),
            {reinterpret_cast<const uint8_t*>(&req), sizeof(req)}, nullptr);
    };
    ctx.nl_switch->setOnChanged([](bool on) {
        if (!g_shell_xbus) return;
        NightLightEnableRequest req{};
        req.enabled_ = on ? 1u : 0u;
        g_shell_xbus->Call("com.freebsdx.NightLight",
            static_cast<uint32_t>(NightLightOpcode::SetEnabled),
            {reinterpret_cast<const uint8_t*>(&req), sizeof(req)}, nullptr);
    });
    ctx.nl_slider->setOnChanged([nl_temp_val = ctx.nl_temp_val, send_nl_temp](float v) {
        nl_temp_val->setText(std::format("{} K", static_cast<int>(v)));
        send_nl_temp();
    });

    ctx.nl_hdr_row = std::make_shared<FlexRow>(std::vector<std::shared_ptr<Widget>>{
        std::make_shared<TextWidget>(ICON_THERMOMETER, textSize(TextRole::Subtitle)),
        std::make_shared<Spacer>(8, 1),
        std::make_shared<TextWidget>(tr("Night Light"), textSize(TextRole::Body)),
        std::make_shared<Spacer>(1, 1, true),
        ctx.nl_switch
    });
    ctx.nl_slider_row = std::make_shared<FlexRow>(std::vector<std::shared_ptr<Widget>>{
        std::make_shared<TextWidget>(ICON_SUNSET, textSize(TextRole::Subtitle)),
        std::make_shared<Spacer>(8, 1),
        ctx.nl_slider,
        std::make_shared<Spacer>(8, 1),
        ctx.nl_temp_val
    });

    // Schedule: "From HH:MM  To HH:MM" time inputs + Apply button
    ctx.nl_sched_switch = std::make_shared<SwitchWidget>(false);
    ctx.nl_from_input   = std::make_shared<TextInputWidget>();
    ctx.nl_from_input->setPlaceholder("20:00");
    ctx.nl_from_input->setFixedSize(56, 28);
    ctx.nl_to_input = std::make_shared<TextInputWidget>();
    ctx.nl_to_input->setPlaceholder("07:00");
    ctx.nl_to_input->setFixedSize(56, 28);

    auto send_nl_schedule = [nl_sched_switch = ctx.nl_sched_switch,
                             nl_from_input = ctx.nl_from_input, nl_to_input = ctx.nl_to_input]() {
        if (!g_shell_xbus) return;
        NightLightScheduleRequest req{};
        req.enabled_ = nl_sched_switch->value() ? 1u : 0u;
        auto from = nl_from_input->getText();
        auto to   = nl_to_input->getText();
        std::strncpy(req.from_time_, from.c_str(), sizeof(req.from_time_) - 1);
        std::strncpy(req.to_time_,   to.c_str(),   sizeof(req.to_time_) - 1);
        g_shell_xbus->Call("com.freebsdx.NightLight",
            static_cast<uint32_t>(NightLightOpcode::SetSchedule),
            {reinterpret_cast<const uint8_t*>(&req), sizeof(req)}, nullptr);
    };
    ctx.nl_sched_switch->setOnChanged([send_nl_schedule](bool) { send_nl_schedule(); });

    ctx.nl_sched_hdr = std::make_shared<FlexRow>(std::vector<std::shared_ptr<Widget>>{
        std::make_shared<TextWidget>(tr("Schedule"), textSize(TextRole::Caption)),
        std::make_shared<Spacer>(1, 1, true),
        ctx.nl_sched_switch
    });
    ctx.nl_sched_times = std::make_shared<FlexRow>(std::vector<std::shared_ptr<Widget>>{
        std::make_shared<TextWidget>(tr("From"), textSize(TextRole::Caption)),
        std::make_shared<Spacer>(6, 1),
        ctx.nl_from_input,
        std::make_shared<Spacer>(12, 1),
        std::make_shared<TextWidget>(tr("To"), textSize(TextRole::Caption)),
        std::make_shared<Spacer>(6, 1),
        ctx.nl_to_input,
        std::make_shared<Spacer>(1, 1, true),
        std::make_shared<ButtonWidget>(tr("Apply"), [send_nl_schedule]() { send_nl_schedule(); })
    });

    ctx.update_nl_ui = [nl_switch = ctx.nl_switch, nl_slider = ctx.nl_slider,
                         nl_temp_val = ctx.nl_temp_val, nl_sched_switch = ctx.nl_sched_switch,
                         nl_from_input = ctx.nl_from_input, nl_to_input = ctx.nl_to_input]
                        (const NightLightState& st) {
        nl_switch->setValue(st.enabled_ != 0);
        nl_slider->setValue(static_cast<float>(st.temperature_k_));
        nl_temp_val->setText(std::format("{} K", st.temperature_k_));
        nl_sched_switch->setValue(st.schedule_enabled_ != 0);
        if (st.from_time_[0]) nl_from_input->setText(std::string(st.from_time_));
        if (st.to_time_[0])   nl_to_input->setText(std::string(st.to_time_));
    };
}

