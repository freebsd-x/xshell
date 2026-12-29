// Quick settings' plain controls: the Do Not Disturb and dark switches, the brightness
// and volume sliders, and the volume presets. (Moved out of main.cc as they were.)
#include "shell_panels.h"
#include <array>
#include <format>

QuickControls buildQuickControls() {
    auto qs_dnd_switch = std::make_shared<SwitchWidget>(false);
    qs_dnd_switch->setOnChanged([](bool on) {           // (the same one as in Settings)
        if (!g_shell_xbus) return;
        DoNotDisturbRequest req{};
        req.enabled_ = on ? 1u : 0u;
        g_shell_xbus->Call("com.freebsdx.DoNotDisturb", static_cast<uint32_t>(DoNotDisturbOpcode::SetState),
                           {reinterpret_cast<const uint8_t*>(&req), sizeof(req)}, nullptr);
    });

    auto qs_dark_switch = std::make_shared<SwitchWidget>(false);
    qs_dark_switch->setOnChanged([](bool on) {
        if (!g_shell_xbus) return;
        ThemeSetRequest req{};
        req.dark_mode_  = on ? 1u : 0u;
        req.accent_idx_ = g_accent_idx;
        g_shell_xbus->Call("com.freebsdx.Theme",
            static_cast<uint32_t>(ThemeOpcode::SetTheme),
            {reinterpret_cast<const uint8_t*>(&req), sizeof(req)}, nullptr);
    });

    // Brightness
    auto qs_bright_val    = std::make_shared<TextWidget>("100%", textSize(TextRole::Caption));
    auto qs_bright_slider = std::make_shared<SliderWidget>(100.0f, 0.0f, 100.0f);
    qs_bright_val->setColor(ThemeRole::TextSecondary);
    qs_bright_slider->setOnChanged([qs_bright_val](float v) {
        qs_bright_val->setText(std::format("{}%", static_cast<int>(v)));
        if (!g_shell_xbus) return;
        BacklightState req{};
        req.level_ = static_cast<uint32_t>(v);
        g_shell_xbus->Call("com.freebsdx.Backlight",
            static_cast<uint32_t>(BacklightOpcode::SetBrightness),
            {reinterpret_cast<const uint8_t*>(&req), sizeof(req)}, nullptr);
    });

    // Volume
    auto qs_vol_val    = std::make_shared<TextWidget>("75%", textSize(TextRole::Caption));
    auto qs_vol_slider = std::make_shared<SliderWidget>(75.0f, 0.0f, 100.0f);
    qs_vol_val->setColor(ThemeRole::TextSecondary);
    qs_vol_slider->setOnChanged([qs_vol_val](float v) {
        qs_vol_val->setText(std::format("{}%", static_cast<int>(v)));
        if (!g_shell_xbus) return;
        AudioVolumeRequest req{};
        req.volume_ = static_cast<uint32_t>(v);
        req.muted_  = 0xFF; // leave mute state unchanged
        g_shell_xbus->Call("com.freebsdx.Audio",
            static_cast<uint32_t>(AudioOpcode::SetVolume),
            {reinterpret_cast<const uint8_t*>(&req), sizeof(req)}, nullptr);
    });

    // Volume preset buttons
    static constexpr int kVolPresets[] = {25, 50, 75, 100};
    static constexpr int kNumVolPresets = 4;
    auto vol_preset_btns = std::make_shared<
        std::array<std::shared_ptr<ButtonWidget>, kNumVolPresets>>();

    auto apply_vol_preset = [qs_vol_slider, qs_vol_val, vol_preset_btns](int idx) {
        g_vol_preset = idx;
        saveVolPreset();
        int level = kVolPresets[idx];
        qs_vol_slider->setValue(static_cast<float>(level));
        qs_vol_val->setText(std::format("{}%", level));
        if (g_shell_xbus) {
            AudioVolumeRequest req{};
            req.volume_ = static_cast<uint32_t>(level);
            req.muted_  = 0xFF;
            g_shell_xbus->Call("com.freebsdx.Audio",
                static_cast<uint32_t>(AudioOpcode::SetVolume),
                {reinterpret_cast<const uint8_t*>(&req), sizeof(req)}, nullptr);
        }
        for (int i = 0; i < kNumVolPresets; ++i) {
            if (i == idx) (*vol_preset_btns)[i]->setBackgroundColor(ThemeRole::AccentFill, 0.95f);
            else          (*vol_preset_btns)[i]->setBackgroundColor(ThemeRole::Surface);
        }
    };

    auto vol_preset_row = std::make_shared<FlexRow>(std::vector<std::shared_ptr<Widget>>{});
    for (int i = 0; i < kNumVolPresets; ++i) {
        int pi = i;
        auto btn = std::make_shared<ButtonWidget>(
            std::format("{}%", kVolPresets[i]),
            [apply_vol_preset, pi]() { apply_vol_preset(pi); });
        btn->setFixedSize(58, 28);
        btn->setFontSize(textSize(TextRole::Caption));
        btn->setBackgroundColor(ThemeRole::Surface);
        (*vol_preset_btns)[i] = btn;
        vol_preset_row->addChild(btn);
        if (i < kNumVolPresets - 1) vol_preset_row->addChild(std::make_shared<Spacer>(4, 1));
    }

    return {qs_dnd_switch, qs_dark_switch, qs_bright_val, qs_bright_slider, qs_vol_val, qs_vol_slider, vol_preset_row};
}
