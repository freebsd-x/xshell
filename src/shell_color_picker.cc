// The colour picker (Super+P): hue, saturation and value, recent colours, and copy as
// HEX or RGB (the copy buttons are wired in the XBus handler). (Moved out of main.cc as it was.)
#include "shell_panels.h"
#include "shared/icons.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>

ColorPickerWidgets buildColorPicker() {
    // ── Color Picker overlay (Super+P) ───────────────────────────────────────
    // HSV state shared between slider callbacks and the Run lambda
    auto cp_h = std::make_shared<float>(200.0f);  // hue   0-360
    auto cp_s = std::make_shared<float>(0.70f);   // sat   0-1
    auto cp_v = std::make_shared<float>(0.85f);   // value 0-1
    auto cp_recent = std::make_shared<std::vector<std::array<float,3>>>();

    // Forward-declare update lambda so slider callbacks can call it
    auto update_cp = std::make_shared<std::function<void()>>();

    // Swatch preview
    auto cp_swatch = std::make_shared<FlexRow>();
    cp_swatch->setFixedSize(286, 64);
    cp_swatch->setBackgroundColor(ThemeRole::AccentFill); // initial ~H200 S70 V85

    // Hex / RGB text labels
    auto cp_hex_lbl = std::make_shared<TextWidget>("#33AADA", 18.0f);
    cp_hex_lbl->setColor(1.0f, 1.0f, 1.0f, 1.0f);
    cp_hex_lbl->setFontWeight(600); // SemiBold

    auto cp_rgb_lbl = std::make_shared<TextWidget>("rgb(51, 170, 218)", 11.0f);
    cp_rgb_lbl->setColor(ThemeRole::TextSecondary);

    // Slider value labels
    auto cp_h_lbl = std::make_shared<TextWidget>("H 200", 11.0f);
    cp_h_lbl->setColor(ThemeRole::TextSecondary);
    cp_h_lbl->setFixedSize(40, 16);

    auto cp_s_lbl = std::make_shared<TextWidget>("S  70%", 11.0f);
    cp_s_lbl->setColor(ThemeRole::TextSecondary);
    cp_s_lbl->setFixedSize(40, 16);

    auto cp_v_lbl = std::make_shared<TextWidget>("V  85%", 11.0f);
    cp_v_lbl->setColor(ThemeRole::TextSecondary);
    cp_v_lbl->setFixedSize(40, 16);

    // HSV sliders — callbacks forward to update_cp once it's populated in Run
    auto cp_h_slider = std::make_shared<SliderWidget>(200.0f, 0.0f, 360.0f,
        [update_cp, cp_h](float v) { *cp_h = v; if (*update_cp) (*update_cp)(); });
    cp_h_slider->setFixedSize(0, 20);

    auto cp_s_slider = std::make_shared<SliderWidget>(0.70f, 0.0f, 1.0f,
        [update_cp, cp_s](float v) { *cp_s = v; if (*update_cp) (*update_cp)(); });
    cp_s_slider->setFixedSize(0, 20);

    auto cp_v_slider = std::make_shared<SliderWidget>(0.85f, 0.0f, 1.0f,
        [update_cp, cp_v](float v) { *cp_v = v; if (*update_cp) (*update_cp)(); });
    cp_v_slider->setFixedSize(0, 20);

    // Recent colors row (up to 8 swatches)
    auto cp_recent_row = std::make_shared<FlexRow>();
    cp_recent_row->setGap(5);
    cp_recent_row->setFixedSize(0, 28);

    // Copy buttons (callbacks set inside Run lambda where xbus is available)
    auto cp_copy_hex_btn = std::make_shared<ButtonWidget>("Copy HEX", nullptr);
    cp_copy_hex_btn->setFixedSize(0, 28);
    cp_copy_hex_btn->setBackgroundColor(ThemeRole::AccentFill);

    auto cp_copy_rgb_btn = std::make_shared<ButtonWidget>("Copy RGB", nullptr);
    cp_copy_rgb_btn->setFixedSize(0, 28);
    cp_copy_rgb_btn->setBackgroundColor(ThemeRole::SurfaceRaised);

    // Assemble rows
    auto mk_slider_row = [](std::shared_ptr<Widget> label,
                             std::shared_ptr<Widget> slider) {
        auto row = std::make_shared<FlexRow>();
        row->setCrossAxisAlignment(CrossAxisAlignment::Center);
        row->setGap(8);
        row->addChild(label);
        auto wrap = std::make_shared<FlexRow>();
        wrap->setFlexGrow(1.0f);
        wrap->addChild(slider);
        row->addChild(wrap);
        return row;
    };

    auto cp_copy_row = std::make_shared<FlexRow>(std::vector<std::shared_ptr<Widget>>{
        cp_copy_hex_btn, std::make_shared<Spacer>(8, 1), cp_copy_rgb_btn
    });

    auto cp_panel_col = std::make_shared<FlexColumn>();
    cp_panel_col->setGap(8);
    cp_panel_col->setPadding(12);
    {
        auto title = std::make_shared<TextWidget>(ICON_PALETTE "  Color Picker", 14.0f);
        title->setFontWeight(600); // SemiBold
        title->setColor(1.0f, 1.0f, 1.0f, 1.0f);
        cp_panel_col->addChild(title);
    }
    cp_panel_col->addChild(cp_swatch);
    cp_panel_col->addChild(cp_hex_lbl);
    cp_panel_col->addChild(cp_rgb_lbl);
    cp_panel_col->addChild(std::make_shared<DividerWidget>());
    cp_panel_col->addChild(mk_slider_row(cp_h_lbl, cp_h_slider));
    cp_panel_col->addChild(mk_slider_row(cp_s_lbl, cp_s_slider));
    cp_panel_col->addChild(mk_slider_row(cp_v_lbl, cp_v_slider));
    cp_panel_col->addChild(std::make_shared<DividerWidget>());
    cp_panel_col->addChild(cp_recent_row);
    cp_panel_col->addChild(cp_copy_row);

    auto cp_overlay = std::make_shared<ContainerWidget>(cp_panel_col);
    cp_overlay->setBackgroundColor(ThemeRole::Background, 0.97f);
    cp_overlay->setFixedSize(320, 400);
    cp_overlay->setVisibility(false);

    return {cp_h, cp_s, cp_v, cp_recent, update_cp, cp_swatch, cp_hex_lbl, cp_rgb_lbl, cp_h_lbl, cp_s_lbl, cp_v_lbl, cp_recent_row, cp_copy_hex_btn, cp_copy_rgb_btn, cp_overlay};
}
