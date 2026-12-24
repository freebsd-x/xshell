// The on-screen keyboard (the taskbar's ⌨): its keys go to the compositor as
// VirtualKeyboard InjectKey; Shift, Caps and the symbols rebuild its rows. (Moved out
// of main.cc as it was.)
#include "shell_panels.h"
#include "shared/icons.h"
#include <cctype>

namespace {

// ── Virtual Keyboard ─────────────────────────────────────────────────────────
// Linux KEY_* codes
static constexpr uint32_t K_GRAVE=41, K_MINUS=12, K_EQUAL=13, K_BACKSPACE=14;
static constexpr uint32_t K_Q=16,K_W=17,K_E=18,K_R=19,K_T=20,K_Y=21,K_U=22,K_I=23,K_O=24,K_P=25;
static constexpr uint32_t K_LBRACK=26,K_RBRACK=27,K_ENTER=28,K_BACKSLASH=43;
static constexpr uint32_t K_A=30,K_S=31,K_D=32,K_F=33,K_G=34,K_H=35,K_J=36,K_K=37,K_L=38;
static constexpr uint32_t K_SEMI=39,K_APOS=40;
static constexpr uint32_t K_Z=44,K_X=45,K_C=46,K_V=47,K_B=48,K_N=49,K_M=50;
static constexpr uint32_t K_COMMA=51,K_DOT=52,K_SLASH=53,K_SPACE=57;
static constexpr uint32_t K_HANGEUL=122;   // 한/영: the input method switches Korean and English
static constexpr uint32_t K_1=2,K_2=3,K_3=4,K_4=5,K_5=6,K_6=7,K_7=8,K_8=9,K_9=10,K_0=11;
// modifier bits (protocol.h: bit0=Shift, bit1=Ctrl, bit2=Alt, bit3=CapsLock)
static constexpr uint32_t MOD_SHIFT = 1u;

// Virtual keyboard layer state (toggle flags)
static bool vkb_shift = false;
static bool vkb_caps  = false;
static bool vkb_sym   = false;

}  // namespace

// Fills main()'s vkb_anchor and vkb_panel (the taskbar's ⌨ toggles them, by reference).
void buildVirtualKeyboard(std::shared_ptr<FlexColumn>& vkb_anchor, std::shared_ptr<FlexColumn>& vkb_panel) {

    // XBus send helper — fires a VirtualKeyInput to the compositor
    auto vkb_send = [](uint32_t keycode, uint32_t mods) {
        if (!g_shell_xbus) return;
        VirtualKeyInput vk{};
        vk.keycode_   = keycode;
        vk.modifiers_ = mods;
        g_shell_xbus->Call("com.freebsdx.VirtualKeyboard",
            static_cast<uint32_t>(VirtualKeyboardOpcode::InjectKey),
            {reinterpret_cast<const uint8_t*>(&vk), sizeof(vk)}, nullptr);
    };

    // Container that rows are added into; rebuilt on every Shift/Caps/Sym toggle
    auto vkb_rows_col = std::make_shared<FlexColumn>(std::vector<std::shared_ptr<Widget>>{});

    // rebuild_vkb: shared_ptr<function> so Caps/Shift buttons can re-invoke it
    auto rebuild_vkb = std::make_shared<std::function<void()>>();
    *rebuild_vkb = [vkb_rows_col, vkb_send, rebuild_vkb, &vkb_anchor, &vkb_panel]() mutable {
        vkb_rows_col->clearChildren();
        bool upper = vkb_shift || vkb_caps;
        auto sp = [](int w=4){ return std::make_shared<Spacer>(w,1); };

        // ── Row 1: numbers + Backspace ───────────────────────────────────────
        struct NK { const char* lo; const char* hi; uint32_t kc; };
        static const NK num_keys[] = {
            {"`","~",K_GRAVE},{"1","!",K_1},{"2","@",K_2},{"3","#",K_3},{"4","$",K_4},
            {"5","%",K_5},{"6","^",K_6},{"7","&",K_7},{"8","*",K_8},{"9","(",K_9},
            {"0",")",K_0},{"-","_",K_MINUS},{"=","+",K_EQUAL}
        };
        std::vector<std::shared_ptr<Widget>> row1;
        for (const auto& k : num_keys) {
            std::string lbl = (vkb_sym || upper) ? k.hi : k.lo;
            uint32_t mods = (lbl == std::string(k.lo)) ? 0u : MOD_SHIFT;
            auto card = std::make_shared<FlexColumn>(std::vector<std::shared_ptr<Widget>>{
                std::make_shared<TextWidget>(lbl, textSize(TextRole::Subtitle))
            });
            card->setBackgroundColor(ThemeRole::SurfaceRaised);
            card->setMainAxisAlignment(MainAxisAlignment::Center);
            card->setCrossAxisAlignment(CrossAxisAlignment::Center);
            card->setFixedSize(68, 50);
            row1.push_back(std::make_shared<ButtonWidget>(card,
                [vkb_send, kc=k.kc, mods](){ vkb_send(kc, mods); }));
            row1.push_back(sp());
        }
        // Backspace
        auto bs_card = std::make_shared<FlexColumn>(std::vector<std::shared_ptr<Widget>>{
            std::make_shared<TextWidget>(ICON_BACKSPACE, textSize(TextRole::Subtitle))  // ⌫
        });
        bs_card->setBackgroundColor(ThemeRole::SurfaceRaised);
        bs_card->setMainAxisAlignment(MainAxisAlignment::Center);
        bs_card->setCrossAxisAlignment(CrossAxisAlignment::Center);
        bs_card->setFixedSize(90, 50);
        row1.push_back(std::make_shared<ButtonWidget>(bs_card,
            [vkb_send](){ vkb_send(K_BACKSPACE, 0); }));
        vkb_rows_col->addChild(std::make_shared<FlexRow>(row1));
        vkb_rows_col->addChild(std::make_shared<Spacer>(1, 4));

        // ── Row 2: QWERTY row ────────────────────────────────────────────────
        static const std::pair<const char*, uint32_t> qrow[] = {
            {"q",K_Q},{"w",K_W},{"e",K_E},{"r",K_R},{"t",K_T},
            {"y",K_Y},{"u",K_U},{"i",K_I},{"o",K_O},{"p",K_P},
            {"[",K_LBRACK},{"]",K_RBRACK},{"\\",K_BACKSLASH}
        };
        std::vector<std::shared_ptr<Widget>> row2;
        for (const auto& [ch, kc] : qrow) {
            std::string lbl;
            uint32_t mods2 = 0u;
            if (ch[0] >= 'a' && ch[0] <= 'z') {
                lbl = upper ? std::string(1, static_cast<char>(std::toupper(ch[0]))) : ch;
                mods2 = upper ? MOD_SHIFT : 0u;
            } else { lbl = ch; }
            auto card = std::make_shared<FlexColumn>(std::vector<std::shared_ptr<Widget>>{
                std::make_shared<TextWidget>(lbl, textSize(TextRole::Subtitle))
            });
            card->setBackgroundColor(ThemeRole::SurfaceRaised);
            card->setMainAxisAlignment(MainAxisAlignment::Center);
            card->setCrossAxisAlignment(CrossAxisAlignment::Center);
            card->setFixedSize(70, 50);
            row2.push_back(std::make_shared<ButtonWidget>(card,
                [vkb_send, kc=kc, mods2](){ vkb_send(kc, mods2); }));
            row2.push_back(sp());
        }
        vkb_rows_col->addChild(std::make_shared<FlexRow>(row2));
        vkb_rows_col->addChild(std::make_shared<Spacer>(1, 4));

        // ── Row 3: ASDF + Caps Lock + Enter ──────────────────────────────────
        static const std::pair<const char*, uint32_t> arow[] = {
            {"a",K_A},{"s",K_S},{"d",K_D},{"f",K_F},{"g",K_G},
            {"h",K_H},{"j",K_J},{"k",K_K},{"l",K_L},{";",K_SEMI},{"'",K_APOS}
        };
        std::vector<std::shared_ptr<Widget>> row3;
        // Caps Lock
        auto caps_card = std::make_shared<FlexColumn>(std::vector<std::shared_ptr<Widget>>{
            std::make_shared<TextWidget>(vkb_caps ? ICON_CAPS_LOCK "ON" : ICON_CAPS_LOCK, textSize(TextRole::Body))  // ⇪
        });
        caps_card->setBackgroundColor(vkb_caps
            ? shellTheme().accentSubtle
            : shellTheme().surfaceRaised);
        caps_card->setMainAxisAlignment(MainAxisAlignment::Center);
        caps_card->setCrossAxisAlignment(CrossAxisAlignment::Center);
        caps_card->setFixedSize(90, 50);
        auto rebuild_ref = rebuild_vkb;
        row3.push_back(std::make_shared<ButtonWidget>(caps_card, [rebuild_ref]() {
            vkb_caps = !vkb_caps;
            if (rebuild_ref && *rebuild_ref) (*rebuild_ref)();
        }));
        row3.push_back(sp());
        for (const auto& [ch, kc] : arow) {
            std::string lbl;
            uint32_t mods2 = 0u;
            if (ch[0] >= 'a' && ch[0] <= 'z') {
                lbl = upper ? std::string(1, static_cast<char>(std::toupper(ch[0]))) : ch;
                mods2 = upper ? MOD_SHIFT : 0u;
            } else { lbl = ch; }
            auto card = std::make_shared<FlexColumn>(std::vector<std::shared_ptr<Widget>>{
                std::make_shared<TextWidget>(lbl, textSize(TextRole::Subtitle))
            });
            card->setBackgroundColor(ThemeRole::SurfaceRaised);
            card->setMainAxisAlignment(MainAxisAlignment::Center);
            card->setCrossAxisAlignment(CrossAxisAlignment::Center);
            card->setFixedSize(70, 50);
            row3.push_back(std::make_shared<ButtonWidget>(card,
                [vkb_send, kc=kc, mods2](){ vkb_send(kc, mods2); }));
            row3.push_back(sp());
        }
        // Enter
        auto enter_card = std::make_shared<FlexColumn>(std::vector<std::shared_ptr<Widget>>{
            std::make_shared<TextWidget>(ICON_ENTER, textSize(TextRole::Subtitle))  // ↵
        });
        enter_card->setBackgroundColor(ThemeRole::Surface);
        enter_card->setMainAxisAlignment(MainAxisAlignment::Center);
        enter_card->setCrossAxisAlignment(CrossAxisAlignment::Center);
        enter_card->setFixedSize(100, 50);
        row3.push_back(std::make_shared<ButtonWidget>(enter_card,
            [vkb_send](){ vkb_send(K_ENTER, 0); }));
        vkb_rows_col->addChild(std::make_shared<FlexRow>(row3));
        vkb_rows_col->addChild(std::make_shared<Spacer>(1, 4));

        // ── Row 4: ZXCV + Shift ──────────────────────────────────────────────
        static const std::pair<const char*, uint32_t> zrow[] = {
            {"z",K_Z},{"x",K_X},{"c",K_C},{"v",K_V},{"b",K_B},
            {"n",K_N},{"m",K_M},{",",K_COMMA},{".",K_DOT},{"/",K_SLASH}
        };
        std::vector<std::shared_ptr<Widget>> row4;
        // Left Shift
        auto lshift_card = std::make_shared<FlexColumn>(std::vector<std::shared_ptr<Widget>>{
            std::make_shared<TextWidget>(vkb_shift ? ICON_SHIFT "ON" : ICON_SHIFT, textSize(TextRole::Subtitle))  // ⇧
        });
        lshift_card->setBackgroundColor(vkb_shift
            ? ThemeRole::AccentSubtle
            : ThemeRole::SurfaceRaised);
        lshift_card->setMainAxisAlignment(MainAxisAlignment::Center);
        lshift_card->setCrossAxisAlignment(CrossAxisAlignment::Center);
        lshift_card->setFixedSize(100, 50);
        row4.push_back(std::make_shared<ButtonWidget>(lshift_card, [rebuild_ref]() {
            vkb_shift = !vkb_shift;
            if (rebuild_ref && *rebuild_ref) (*rebuild_ref)();
        }));
        row4.push_back(sp());
        for (const auto& [ch, kc] : zrow) {
            std::string lbl;
            uint32_t mods2 = 0u;
            if (ch[0] >= 'a' && ch[0] <= 'z') {
                lbl = upper ? std::string(1, static_cast<char>(std::toupper(ch[0]))) : ch;
                mods2 = upper ? MOD_SHIFT : 0u;
            } else { lbl = ch; }
            auto card = std::make_shared<FlexColumn>(std::vector<std::shared_ptr<Widget>>{
                std::make_shared<TextWidget>(lbl, textSize(TextRole::Subtitle))
            });
            card->setBackgroundColor(ThemeRole::SurfaceRaised);
            card->setMainAxisAlignment(MainAxisAlignment::Center);
            card->setCrossAxisAlignment(CrossAxisAlignment::Center);
            card->setFixedSize(70, 50);
            row4.push_back(std::make_shared<ButtonWidget>(card,
                [vkb_send, kc=kc, mods2](){ vkb_send(kc, mods2); }));
            row4.push_back(sp());
        }
        vkb_rows_col->addChild(std::make_shared<FlexRow>(row4));
        vkb_rows_col->addChild(std::make_shared<Spacer>(1, 4));

        // ── Row 5: Sym toggle, Space, Hide ───────────────────────────────────
        auto sym_card = std::make_shared<FlexColumn>(std::vector<std::shared_ptr<Widget>>{
            std::make_shared<TextWidget>(vkb_sym ? "ABC" : "!@#", textSize(TextRole::Body))
        });
        sym_card->setBackgroundColor(vkb_sym
            ? shellTheme().accentSubtle
            : shellTheme().surfaceRaised);
        sym_card->setMainAxisAlignment(MainAxisAlignment::Center);
        sym_card->setCrossAxisAlignment(CrossAxisAlignment::Center);
        sym_card->setFixedSize(90, 50);

        auto space_card = std::make_shared<FlexColumn>(std::vector<std::shared_ptr<Widget>>{
            std::make_shared<TextWidget>(fbx::xkit::tr("SPACE"), textSize(TextRole::Body))
        });
        space_card->setBackgroundColor(ThemeRole::SurfaceRaised);
        space_card->setMainAxisAlignment(MainAxisAlignment::Center);
        space_card->setCrossAxisAlignment(CrossAxisAlignment::Center);
        space_card->setFixedSize(520, 50);

        auto hide_card = std::make_shared<FlexColumn>(std::vector<std::shared_ptr<Widget>>{
            std::make_shared<TextWidget>(ICON_KEYBOARD ICON_SMALL_DOWN, textSize(TextRole::Body))  // ⌨▾
        });
        hide_card->setBackgroundColor(ThemeRole::SurfaceRaised);
        hide_card->setMainAxisAlignment(MainAxisAlignment::Center);
        hide_card->setCrossAxisAlignment(CrossAxisAlignment::Center);
        hide_card->setFixedSize(80, 50);

        std::vector<std::shared_ptr<Widget>> row5;
        row5.push_back(std::make_shared<ButtonWidget>(sym_card, [rebuild_ref]() {
            vkb_sym = !vkb_sym;
            if (rebuild_ref && *rebuild_ref) (*rebuild_ref)();
        }));
        row5.push_back(sp(8));
        // 한/영: Korean or English, as the key on a Korean keyboard (in a text field).
        auto lang_card = std::make_shared<FlexColumn>(std::vector<std::shared_ptr<Widget>>{
            std::make_shared<TextWidget>("\uD55C/\uC601", textSize(TextRole::Subtitle))
        });
        lang_card->setBackgroundColor(ThemeRole::SurfaceRaised);
        lang_card->setMainAxisAlignment(MainAxisAlignment::Center);
        lang_card->setCrossAxisAlignment(CrossAxisAlignment::Center);
        lang_card->setFixedSize(90, 50);
        auto lang_key = std::make_shared<ButtonWidget>(lang_card, [vkb_send](){ vkb_send(K_HANGEUL, 0); });
        lang_key->setAccessibilityLabel(fbx::xkit::tr("Korean or English"));
        row5.push_back(lang_key);
        row5.push_back(sp(8));
        row5.push_back(std::make_shared<ButtonWidget>(space_card,
            [vkb_send](){ vkb_send(K_SPACE, 0); }));
        row5.push_back(sp(8));
        // Hide button: dismiss the on-screen keyboard (anchor + panel are
        // captured by reference; assigned below where the panel is built).
        row5.push_back(std::make_shared<ButtonWidget>(hide_card, [&vkb_anchor, &vkb_panel]() {
            if (vkb_anchor) vkb_anchor->setVisibility(false);
            if (vkb_panel)  vkb_panel->setVisibility(false);
        }));
        vkb_rows_col->addChild(std::make_shared<FlexRow>(row5));
    };

    // Populate initial layout
    (*rebuild_vkb)();

    // Build the keyboard panel (fills the forward-declared vkb_panel used by the
    // taskbar ⌨ toggle button created near the top of the shell).
    vkb_panel = std::make_shared<FlexColumn>(std::vector<std::shared_ptr<Widget>>{
        vkb_rows_col
    });
    vkb_panel->setBackgroundColor(ThemeRole::Background, 0.97f);
    vkb_panel->setPadding(10);
    vkb_panel->setFixedSize(1100, 270);
    vkb_panel->setVisibility(false);

    // Bottom-anchoring container: flexible spacer pushes keyboard to the bottom,
    // then a fixed spacer clears the taskbar (48px).
    vkb_anchor = std::make_shared<FlexColumn>(std::vector<std::shared_ptr<Widget>>{
        std::make_shared<Spacer>(1, 1, true),
        vkb_panel,
        std::make_shared<Spacer>(1, 48)
    });
    vkb_anchor->setFixedSize(1100, 10000);
    vkb_anchor->setVisibility(false);
    // vkb_btn (the taskbar ⌨ toggle) is built near the top of the shell and
    // toggles vkb_anchor/vkb_panel by reference now that they're assigned.
}
