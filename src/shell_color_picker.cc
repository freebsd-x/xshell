// The colour picker (Super+P): hue, saturation and value, recent colours, and copy as
// HEX or RGB (the copy buttons are wired in the XBus handler). (Moved out of main.cc as it was.)
#include "shell_panels.h"
#include "shared/icons.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>

namespace {
// HSV (h in degrees, s and v 0..1) to RGB 0..1.
void hsv_to_rgb(float h, float s, float v, float& r, float& g, float& b) {
    float c = v * s;
    float x = c * (1.0f - std::fabs(std::fmod(h / 60.0f, 2.0f) - 1.0f));
    float m = v - c;
    if      (h < 60)  { r=c+m; g=x+m; b=m;   }
    else if (h < 120) { r=x+m; g=c+m; b=m;   }
    else if (h < 180) { r=m;   g=c+m; b=x+m; }
    else if (h < 240) { r=m;   g=x+m; b=c+m; }
    else if (h < 300) { r=x+m; g=m;   b=c+m; }
    else              { r=c+m; g=m;   b=x+m; }
}
}  // namespace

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
    auto cp_hex_lbl = std::make_shared<TextWidget>("#33AADA", textSize(TextRole::Title));
    cp_hex_lbl->setColor(ThemeRole::Text);
    cp_hex_lbl->setFontWeight(600); // SemiBold

    auto cp_rgb_lbl = std::make_shared<TextWidget>("rgb(51, 170, 218)", textSize(TextRole::Caption));
    cp_rgb_lbl->setColor(ThemeRole::TextSecondary);

    // Slider value labels
    auto cp_h_lbl = std::make_shared<TextWidget>("H 200", textSize(TextRole::Caption));
    cp_h_lbl->setColor(ThemeRole::TextSecondary);
    cp_h_lbl->setFixedSize(40, 16);

    auto cp_s_lbl = std::make_shared<TextWidget>("S  70%", textSize(TextRole::Caption));
    cp_s_lbl->setColor(ThemeRole::TextSecondary);
    cp_s_lbl->setFixedSize(40, 16);

    auto cp_v_lbl = std::make_shared<TextWidget>("V  85%", textSize(TextRole::Caption));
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
    auto cp_copy_hex_btn = std::make_shared<ButtonWidget>(fbx::xkit::tr("Copy HEX"), nullptr);
    cp_copy_hex_btn->setFixedSize(0, 28);
    cp_copy_hex_btn->setBackgroundColor(ThemeRole::AccentFill);

    auto cp_copy_rgb_btn = std::make_shared<ButtonWidget>(fbx::xkit::tr("Copy RGB"), nullptr);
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
        auto title = std::make_shared<TextWidget>(ICON_PALETTE "  " + fbx::xkit::tr("Color Picker"), textSize(TextRole::Subtitle));
        title->setFontWeight(600); // SemiBold
        title->setColor(ThemeRole::Text);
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

// What the colour picker does once the XBus is up: its display, and the two Copy
// buttons. (Moved out of main()'s XBus connect handler as it was, but for hsv_to_rgb:
// a function now, where the handlers kept a reference to a local of that handler.)
void wireColorPicker(const ColorPickerWidgets& cpk, XBusClient& xbus) {
    auto cp_h = cpk.h; auto cp_s = cpk.s; auto cp_v = cpk.v; auto cp_recent = cpk.recent; auto update_cp = cpk.update;
    auto cp_swatch = cpk.swatch; auto cp_hex_lbl = cpk.hex_lbl; auto cp_rgb_lbl = cpk.rgb_lbl;
    auto cp_h_lbl = cpk.h_lbl; auto cp_s_lbl = cpk.s_lbl; auto cp_v_lbl = cpk.v_lbl; auto cp_recent_row = cpk.recent_row;
    auto cp_copy_hex_btn = cpk.copy_hex_btn; auto cp_copy_rgb_btn = cpk.copy_rgb_btn;

    *update_cp = [=]() {
        float r = 0, g = 0, b = 0;
        hsv_to_rgb(*cp_h, *cp_s, *cp_v, r, g, b);

        // Swatch background
        cp_swatch->setBackgroundColor({r, g, b, 1.0f});

        // Hex label
        uint8_t ri = static_cast<uint8_t>(r * 255.0f + 0.5f);
        uint8_t gi = static_cast<uint8_t>(g * 255.0f + 0.5f);
        uint8_t bi = static_cast<uint8_t>(b * 255.0f + 0.5f);
        char hex[8];
        std::snprintf(hex, sizeof(hex), "#%02X%02X%02X", ri, gi, bi);
        cp_hex_lbl->setText(hex);

        // RGB label
        char rgb_buf[32];
        std::snprintf(rgb_buf, sizeof(rgb_buf), "rgb(%d, %d, %d)", ri, gi, bi);
        cp_rgb_lbl->setText(rgb_buf);

        // Slider labels
        char hlbl[12], slbl[12], vlbl[12];
        std::snprintf(hlbl, sizeof(hlbl), "H %3d", static_cast<int>(*cp_h));
        std::snprintf(slbl, sizeof(slbl), "S %3d%%", static_cast<int>(*cp_s * 100));
        std::snprintf(vlbl, sizeof(vlbl), "V %3d%%", static_cast<int>(*cp_v * 100));
        cp_h_lbl->setText(hlbl);
        cp_s_lbl->setText(slbl);
        cp_v_lbl->setText(vlbl);
    };

    // Initialise display with default values
    (*update_cp)();

    // Copy HEX to clipboard
    cp_copy_hex_btn->onClick([cp_h, cp_s, cp_v, cp_recent, cp_recent_row,
                              &xbus]() {
        float r = 0, g = 0, b = 0;
        hsv_to_rgb(*cp_h, *cp_s, *cp_v, r, g, b);
        uint8_t ri = static_cast<uint8_t>(r * 255.0f + 0.5f);
        uint8_t gi = static_cast<uint8_t>(g * 255.0f + 0.5f);
        uint8_t bi = static_cast<uint8_t>(b * 255.0f + 0.5f);
        char hex[8];
        std::snprintf(hex, sizeof(hex), "#%02X%02X%02X", ri, gi, bi);

        // Write to clipboard
        xbus.Call("com.freebsdx.Clipboard", 0x01,
                  {reinterpret_cast<const uint8_t*>(hex), std::strlen(hex) + 1},
                  [](const XBusMessage&){});

        // Add to recent
        std::array<float,3> col = {r, g, b};
        auto it = std::find(cp_recent->begin(), cp_recent->end(), col);
        if (it != cp_recent->end()) cp_recent->erase(it);
        cp_recent->insert(cp_recent->begin(), col);
        if (cp_recent->size() > 8) cp_recent->resize(8);

        // Rebuild recent swatches
        cp_recent_row->clearChildren();
        for (const auto& c : *cp_recent) {
            auto sw = std::make_shared<FlexRow>();
            sw->setFixedSize(24, 24);
            sw->setBackgroundColor({c[0], c[1], c[2], 1.0f});
            cp_recent_row->addChild(sw);
        }
    });

    // Copy RGB to clipboard
    cp_copy_rgb_btn->onClick([cp_h, cp_s, cp_v, &xbus]() {
        float r = 0, g = 0, b = 0;
        hsv_to_rgb(*cp_h, *cp_s, *cp_v, r, g, b);
        uint8_t ri = static_cast<uint8_t>(r * 255.0f + 0.5f);
        uint8_t gi = static_cast<uint8_t>(g * 255.0f + 0.5f);
        uint8_t bi = static_cast<uint8_t>(b * 255.0f + 0.5f);
        char rgb_buf[32];
        std::snprintf(rgb_buf, sizeof(rgb_buf), "rgb(%d, %d, %d)", ri, gi, bi);

        xbus.Call("com.freebsdx.Clipboard", 0x01,
                  {reinterpret_cast<const uint8_t*>(rgb_buf), std::strlen(rgb_buf) + 1},
                  [](const XBusMessage&){});
    });
}
