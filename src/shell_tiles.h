// The shapes most quick-settings tiles share (moved out of main.cc as they were).
#pragma once
#include "shell_panels.h"
#include "xkit/translator.h"

// ── Data-driven "switch tile" (main() decomposition — prototype) ─────────────
// A large family of quick-settings tiles share one exact shape: a SwitchWidget
// bound to a service's SetState (payload = a Request with a uint32 enabled_), a
// transient "Saved ✓" status label, a detail line derived from the broadcast
// State, and an update_X_ui(State) the dispatcher calls. Capture that shape once
// so each tile is a few lines (State/Request types, service, opcode, detail
// formatter) instead of the ~22-line inline block. Type-safe: State/Request are
// template params, so the returned updater keeps the exact typed signature the
// existing dispatcher calls — downstream code is untouched (alias trick, as with
// the panel builders).
template <class State>
struct SwitchTileHandles {
    std::shared_ptr<SwitchWidget>     sw;
    std::shared_ptr<TextWidget>       detail_lbl;
    std::shared_ptr<TextWidget>       status_lbl;
    std::function<void(const State&)> update;
};

// The other large tile family: a "state-label toggle" — a SwitchWidget plus one
// status label that shows on/off text (and on/off colours) reflecting the live
// state, with NO transient "Saved ✓" (the Call passes a null callback). Both the
// onChanged handler and the update_X_ui share the same text/colour logic. The
// single uint32 request field is addressed by pointer-to-member so this covers
// both `enabled_`-style and differently-named fields (e.g. ScrollDir's natural_).
// Pass equal on/off colours for tiles that only change the text.
template <class State>
struct ToggleTileHandles {
    std::shared_ptr<SwitchWidget>     sw;
    std::shared_ptr<TextWidget>       status_lbl;
    std::function<void(const State&)> update;
};

template <class State, class Request>
static ToggleTileHandles<State>
buildToggleTile(const char* service, uint32_t set_opcode, bool initial,
                uint32_t Request::* field, std::function<bool(const State&)> get,
                const char* on_text, Color on_color,
                const char* off_text, Color off_color) {
    ToggleTileHandles<State> h;
    h.sw = std::make_shared<SwitchWidget>(initial);
    h.status_lbl = std::make_shared<TextWidget>(fbx::xkit::tr(initial ? on_text : off_text), textSize(TextRole::Caption));
    h.status_lbl->setColor(initial ? on_color : off_color);

    auto status_lbl = h.status_lbl;
    auto apply = [status_lbl, on_text, on_color, off_text, off_color](bool on) {
        status_lbl->setText(fbx::xkit::tr(on ? on_text : off_text));
        status_lbl->setColor(on ? on_color : off_color);
    };

    std::string svc = service;
    h.sw->setOnChanged([apply, svc, set_opcode, field](bool on) {
        apply(on);
        if (!g_shell_xbus) return;
        Request req{};
        req.*field = on ? 1u : 0u;
        g_shell_xbus->Call(svc.c_str(), set_opcode,
            {reinterpret_cast<const uint8_t*>(&req), sizeof(req)}, nullptr);
    });

    auto sw = h.sw;
    h.update = [sw, apply, get](const State& st) {
        bool on = get(st);
        sw->setValue(on);
        apply(on);
    };
    return h;
}

// The compound "switch + slider" family: a SwitchWidget plus one SliderWidget
// driving a Request with TWO uint32 fields (enabled_ + a value, both addressed
// by pointer-to-member so oddly-named fields work), a value label formatted from
// the slider position, a transient "Saved ✓" status, and — for tiles that show
// one — an info line derived from State. Both controls funnel through one send().
// This is buildSwitchTile's shape with an extra-controls hook: the slider + its
// value formatter + an optional info formatter. Pass info_fmt = nullptr for tiles
// with no info line (e.g. Mono Audio, Stage Manager) — then info_lbl stays null.
template <class State>
struct SliderTileHandles {
    std::shared_ptr<SwitchWidget>     sw;
    std::shared_ptr<SliderWidget>     slider;
    std::shared_ptr<TextWidget>       value_lbl;
    std::shared_ptr<TextWidget>       status_lbl;
    std::shared_ptr<TextWidget>       info_lbl;   // null when info_fmt == nullptr
    std::function<void(const State&)> update;
};

template <class State, class Request>
static SliderTileHandles<State>
buildSliderTile(const char* service, uint32_t set_opcode, bool initial_on,
                uint32_t Request::* en_field, uint32_t Request::* val_field,
                float smin, float smax, float sinit,
                std::function<std::string(uint32_t)> value_fmt,
                std::function<bool(const State&)> get_on,
                std::function<uint32_t(const State&)> get_val,
                std::function<std::string(const State&)> info_fmt) {
    SliderTileHandles<State> h;
    h.sw = std::make_shared<SwitchWidget>(initial_on);
    h.slider = std::make_shared<SliderWidget>(sinit, smin, smax);
    h.slider->setFixedSize(140, 18);
    h.value_lbl = std::make_shared<TextWidget>(value_fmt(static_cast<uint32_t>(sinit)), 11.0f);
    h.value_lbl->setColor(ThemeRole::TextSecondary);
    h.status_lbl = std::make_shared<TextWidget>("", textSize(TextRole::Caption));
    h.status_lbl->setColor(ThemeRole::Success);
    if (info_fmt) {
        h.info_lbl = std::make_shared<TextWidget>("", textSize(TextRole::Caption));
        h.info_lbl->setColor(ThemeRole::TextSecondary);
    }

    auto        sw         = h.sw;
    auto        slider     = h.slider;
    auto        value_lbl  = h.value_lbl;
    auto        status_lbl = h.status_lbl;
    std::string svc        = service;
    auto send = [sw, status_lbl, svc, set_opcode, en_field, val_field](uint32_t val) {
        if (!g_shell_xbus) return;
        Request req{};
        req.*en_field  = sw->value() ? 1u : 0u;
        req.*val_field = val;
        g_shell_xbus->Call(svc.c_str(), set_opcode,
            {reinterpret_cast<const uint8_t*>(&req), sizeof(req)},
            [status_lbl](const XBusMessage&) { status_lbl->setText("Saved " ICON_CHECK); });
    };
    h.sw->setOnChanged([send, slider](bool) { send(static_cast<uint32_t>(slider->value())); });
    h.slider->setOnChanged([value_lbl, value_fmt, send](float v) {
        uint32_t iv = static_cast<uint32_t>(v);
        value_lbl->setText(value_fmt(iv));
        send(iv);
    });

    auto info_lbl = h.info_lbl;
    h.update = [sw, slider, value_lbl, info_lbl, value_fmt, get_on, get_val, info_fmt]
               (const State& st) {
        sw->setValue(get_on(st));
        uint32_t v = get_val(st);
        slider->setValue(static_cast<float>(v));
        value_lbl->setText(value_fmt(v));
        if (info_lbl && info_fmt) info_lbl->setText(info_fmt(st));
    };
    return h;
}

// The compound "switch + mode-button row" family: a SwitchWidget plus a row of
// mutually-exclusive option buttons (a selected index) driving a Request with an
// enabled_ field + an index field (both pointer-to-member). Buttons highlight via
// the shared hl() convention (dim/hi when on, all-off when the switch is off), a
// transient "Saved ✓" status, and — for tiles that show one — a detail label with
// per-tile update logic (e.g. Spatial Audio's conditional device name). Pass
// detail_initial = nullptr (and detail_update = nullptr) for tiles with no detail
// line (e.g. Do Not Disturb). `Request` may be any packed struct (Spatial Audio
// sends a SpatialAudioConfig). req_extra, if given, sets any constant/extra
// request fields before the Call (e.g. Live Captions' fixed font_size_).
template <class State>
struct ButtonRowTileHandles {
    std::shared_ptr<SwitchWidget>                               sw;
    std::shared_ptr<std::vector<std::shared_ptr<ButtonWidget>>> btns;
    std::shared_ptr<TextWidget>                                 status_lbl;
    std::shared_ptr<TextWidget>                                 detail_lbl;  // null w/o detail
    std::function<void(const State&)>                           update;
};
