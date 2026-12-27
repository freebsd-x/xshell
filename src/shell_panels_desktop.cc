// ── xshell panel builders: everyday desktop: notifications, focus, clipboard, notes, calendar, timers, locale ──
// Definitions of buildXPanel(ctx) functions declared in shell_panels.h (see
// there for ShellContext and the `using namespace` rationale). One of six
// files split by area from the former shell_panels.cc so they compile in
// parallel and each compiler process stays small.
#include "shell_panels.h"
#include "xkit/text_call.h"
#include "xkit/translator.h"
#include "shared/personal_data.h"
#include <format>
#include <cerrno>
#include <cstring>
#include <algorithm>
#include <iterator>
#include <ctime>
#include <thread>
#include "shared/icons.h"

// Media playback controls. Title/artist/progress labels + Prev/Play-Pause/Next
// buttons (in mp_btn_row) posting to com.freebsdx.MediaPlayer; a shared mp_playing
// flag toggles Play↔Pause and the play-button glyph. update_mp_ui (fed by the
// StateChanged broadcast + a reply + timer) refreshes labels + play glyph +
// mp_playing. The Prev/Next buttons stay builder-local (held by mp_btn_row).
// Behaviour identical to the former inline block.
void buildMediaPlaybackPanel(ShellContext& ctx) {
    ctx.mp_title_lbl    = std::make_shared<TextWidget>(tr("Nothing playing"), textSize(TextRole::Body));
    ctx.mp_title_lbl->setColor(ThemeRole::Text);
    ctx.mp_artist_lbl   = std::make_shared<TextWidget>("", textSize(TextRole::Caption));
    ctx.mp_artist_lbl->setColor(ThemeRole::TextSecondary);
    ctx.mp_progress_lbl = std::make_shared<TextWidget>("", textSize(TextRole::Caption));
    ctx.mp_progress_lbl->setColor(ThemeRole::TextSecondary);

    ctx.mp_playing = std::make_shared<bool>(false);

    auto mp_prev_btn = std::make_shared<ButtonWidget>(ICON_SKIP_BACK, []() {
        if (!g_shell_xbus) return;
        g_shell_xbus->Call("com.freebsdx.MediaPlayer",
            static_cast<uint32_t>(MediaPlayerOpcode::Previous), {}, nullptr);
    });
    mp_prev_btn->setFixedSize(40, 32);

    ctx.mp_play_btn = std::make_shared<ButtonWidget>(ICON_PLAY_PAUSE, [mp_playing = ctx.mp_playing]() {
        if (!g_shell_xbus) return;
        auto op = *mp_playing ? MediaPlayerOpcode::Pause : MediaPlayerOpcode::Play;
        g_shell_xbus->Call("com.freebsdx.MediaPlayer",
            static_cast<uint32_t>(op), {}, nullptr);
    });
    ctx.mp_play_btn->setFixedSize(48, 32);
    ctx.mp_play_btn->setBackgroundColor(ThemeRole::SurfaceRaised);

    auto mp_next_btn = std::make_shared<ButtonWidget>(ICON_SKIP_NEXT, []() {
        if (!g_shell_xbus) return;
        g_shell_xbus->Call("com.freebsdx.MediaPlayer",
            static_cast<uint32_t>(MediaPlayerOpcode::Next), {}, nullptr);
    });
    mp_next_btn->setFixedSize(40, 32);

    ctx.mp_btn_row = std::make_shared<FlexRow>(std::vector<std::shared_ptr<Widget>>{
        mp_prev_btn, std::make_shared<Spacer>(6, 1), ctx.mp_play_btn,
        std::make_shared<Spacer>(6, 1), mp_next_btn
    });
    ctx.mp_btn_row->setAlignment(Alignment::Center);

    // Helper called from StateChanged broadcast
    ctx.update_mp_ui = [mp_title_lbl = ctx.mp_title_lbl, mp_artist_lbl = ctx.mp_artist_lbl,
                        mp_progress_lbl = ctx.mp_progress_lbl,
                        mp_play_btn = ctx.mp_play_btn, mp_playing = ctx.mp_playing](const MediaPlayerState& st) {
        *mp_playing = st.is_playing_ != 0;
        if (st.title_[0]) {
            mp_title_lbl->setText(std::string(st.title_));
        } else {
            mp_title_lbl->setText(tr("Nothing playing"));
        }
        mp_artist_lbl->setText(st.artist_[0] ? std::string(st.artist_) : "");
        mp_play_btn->setText(*mp_playing ? ICON_PAUSE : ICON_PLAY);
        if (st.duration_ms_ > 0) {
            int pos_s = static_cast<int>(st.position_ms_ / 1000);
            int dur_s = static_cast<int>(st.duration_ms_ / 1000);
            int pct   = static_cast<int>(st.position_ms_ * 100u / st.duration_ms_);
            mp_progress_lbl->setText(std::format("{:d}:{:02d} / {:d}:{:02d}  ({}%)",
                pos_s / 60, pos_s % 60, dur_s / 60, dur_s % 60, pct));
        } else {
            mp_progress_lbl->setText("");
        }
    };
}

void buildNotifBadgePanel(ShellContext& ctx) {
    ctx.notif_badge_lbl = std::make_shared<TextWidget>("", textSize(TextRole::Caption));
    ctx.notif_badge_lbl->setColor(ThemeRole::OnDanger);
    ctx.notif_badge_box = std::make_shared<ContainerWidget>(ctx.notif_badge_lbl);
    ctx.notif_badge_box->setBackgroundColor(ThemeRole::DangerFill);
    ctx.notif_badge_box->setPadding(3);
    ctx.notif_badge_box->setVisibility(false);
    auto notif_bell_row = std::make_shared<FlexRow>(std::vector<std::shared_ptr<Widget>>{
        std::make_shared<TextWidget>(ICON_BELL, textSize(TextRole::Subtitle)), ctx.notif_badge_box
    });
    // Callback wired after action_center is created (see below)
    ctx.notif_tbar_btn = std::make_shared<ButtonWidget>(notif_bell_row, [](){});
    ctx.notif_tbar_btn->setPadding(6);
    ctx.notif_tbar_btn->setBackgroundColor(kTransparent);
}

void buildSystemTrayPanel(ShellContext& ctx) {
    ctx.tray_row = std::make_shared<FlexRow>(std::vector<std::shared_ptr<Widget>>{});

    // Paged loader for tray entries
    ctx.load_tray = std::make_shared<std::function<void(uint32_t)>>();
    *ctx.load_tray = [tray_row = ctx.tray_row, load_tray = ctx.load_tray,
                      asked = std::make_shared<uint32_t>(0)](uint32_t page) {   // (two apps' icons at once: the last asked fills it)
        if (!g_shell_xbus) return;
        if (page == 0) ++*asked;
        TrayPageRequest req{};
        req.page_ = page;
        g_shell_xbus->Call("com.freebsdx.Tray",
            static_cast<uint32_t>(TrayOpcode::ListEntries),
            {reinterpret_cast<const uint8_t*>(&req), sizeof(req)},
            [tray_row, load_tray, page, asked, mine = *asked](const XBusMessage& resp) {
                if (mine != *asked) return;
                TrayEntryPage pg{};
                std::memcpy(&pg, resp.payload_, sizeof(pg));

                if (page == 0) tray_row->clearChildren();

                if (pg.valid_) {
                    uint32_t    id        = pg.entry_.id_;
                    std::string icon_text = pg.entry_.icon_text_[0]
                        ? std::string(pg.entry_.icon_text_)
                        : ICON_RING_DOT;
                    std::string tooltip   = pg.entry_.tooltip_;

                    auto icon_lbl = std::make_shared<TextWidget>(icon_text, textSize(TextRole::Subtitle));
                    icon_lbl->setColor(ThemeRole::Text);

                    auto btn = std::make_shared<ButtonWidget>(icon_lbl, [id]() {
                        if (!g_shell_xbus) return;
                        TrayIdRequest cr{};
                        cr.id_ = id;
                        g_shell_xbus->Call("com.freebsdx.Tray",
                            static_cast<uint32_t>(TrayOpcode::Click),
                            {reinterpret_cast<const uint8_t*>(&cr), sizeof(cr)}, nullptr);
                    });
                    btn->setPadding(4);
                    tray_row->addChild(btn);
                    tray_row->addChild(std::make_shared<Spacer>(4, 1));

                    if (pg.has_more_) {
                        auto fn = load_tray;
                        if (fn && *fn) (*fn)(page + 1);
                    }
                }
            });
    };
}

// Quick Notes mini-grid (action center). Pure move out of main(): builds the
// header row + result column and the rebuild callback that renders up to 4 note
// cards. Behaviour is identical to the former inline block.
void loadNotesMini(const std::shared_ptr<std::function<void(const std::vector<NoteEntry>&)>>& show) {
    callWithText<NotesStatusResponse>("com.freebsdx.Notes", NotesOpcode::ListAll, 0u, "", [show](const NotesStatusResponse& r, const std::string& text) {
        if (!r.success_) return;                          // (what's shown stays)
        std::vector<NoteEntry> some;
        for (const auto& f : personal::readRecords(text)) {
            if (some.size() == 4) break;                  // (what the panel has room for)
            const personal::Note n = personal::noteFrom(f);
            NoteEntry& e = some.emplace_back();
            e = {};
            e.id_ = n.id;
            e.color_ = n.color;
            personal::put(e.title_, n.title);
            personal::put(e.body_, n.body);
        }
        if (*show) (*show)(some);
    });
}

