// The on-screen keyboard (the taskbar's ⌨): its keys go to the compositor as
// VirtualKeyboard InjectKey; Shift, Caps and the symbols rebuild its rows. (Moved out
// of main.cc as it was.)
#include "shell_panels.h"
#include "shared/icons.h"
#include <utility>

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
        auto sp = [](int w=4){ return std::make_shared<Spacer>(w,1); };
        // A key: what's on it and what it types, by Shift or !@#, and a letter by Caps Lock too
        // (which leaves the rest alone, as on any keyboard). Shift holds for one key.
        struct Key { const char* lo; const char* hi; uint32_t kc; };
        const auto key = [&](std::vector<std::shared_ptr<Widget>>& row, const Key& k, int wide) {
            const bool letter = k.lo[0] >= 'a' && k.lo[0] <= 'z', shifted = letter ? vkb_shift != vkb_caps : vkb_shift || vkb_sym;
            auto card = std::make_shared<FlexColumn>(std::vector<std::shared_ptr<Widget>>{
                std::make_shared<TextWidget>(shifted ? k.hi : k.lo, textSize(TextRole::Subtitle))
            });
            card->setBackgroundColor(ThemeRole::SurfaceRaised);
            card->setMainAxisAlignment(MainAxisAlignment::Center);
            card->setCrossAxisAlignment(CrossAxisAlignment::Center);
            card->setFixedSize(wide, 50);
            row.push_back(std::make_shared<ButtonWidget>(card, [vkb_send, rebuild_vkb, kc = k.kc, shifted]() {
                vkb_send(kc, shifted ? MOD_SHIFT : 0u);
                if (std::exchange(vkb_shift, false)) (*rebuild_vkb)();
            }));
            row.push_back(sp());
        };

        // ── Row 1: numbers + Backspace ───────────────────────────────────────
        static const Key num_keys[] = {
            {"`","~",K_GRAVE},{"1","!",K_1},{"2","@",K_2},{"3","#",K_3},{"4","$",K_4},
            {"5","%",K_5},{"6","^",K_6},{"7","&",K_7},{"8","*",K_8},{"9","(",K_9},
            {"0",")",K_0},{"-","_",K_MINUS},{"=","+",K_EQUAL}
        };
        std::vector<std::shared_ptr<Widget>> row1;
        for (const Key& k : num_keys) key(row1, k, 68);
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
        static const Key qrow[] = {
            {"q","Q",K_Q},{"w","W",K_W},{"e","E",K_E},{"r","R",K_R},{"t","T",K_T},
            {"y","Y",K_Y},{"u","U",K_U},{"i","I",K_I},{"o","O",K_O},{"p","P",K_P},
            {"[","{",K_LBRACK},{"]","}",K_RBRACK},{"\\","|",K_BACKSLASH}
        };
        std::vector<std::shared_ptr<Widget>> row2;
        for (const Key& k : qrow) key(row2, k, 70);
        vkb_rows_col->addChild(std::make_shared<FlexRow>(row2));
        vkb_rows_col->addChild(std::make_shared<Spacer>(1, 4));

        // ── Row 3: ASDF + Caps Lock + Enter ──────────────────────────────────
        static const Key arow[] = {
            {"a","A",K_A},{"s","S",K_S},{"d","D",K_D},{"f","F",K_F},{"g","G",K_G},
            {"h","H",K_H},{"j","J",K_J},{"k","K",K_K},{"l","L",K_L},{";",":",K_SEMI},{"'","\"",K_APOS}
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
        for (const Key& k : arow) key(row3, k, 70);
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
        static const Key zrow[] = {
            {"z","Z",K_Z},{"x","X",K_X},{"c","C",K_C},{"v","V",K_V},{"b","B",K_B},
            {"n","N",K_N},{"m","M",K_M},{",","<",K_COMMA},{".",">",K_DOT},{"/","?",K_SLASH}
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
        for (const Key& k : zrow) key(row4, k, 70);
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
