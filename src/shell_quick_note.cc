// The quick note (Super+N): a title, a body, a colour, saved through NotesService.
// (Moved out of main.cc as it was, but for its colour pills, now a shared array.)
#include "shell_panels.h"
#include "xkit/toast.h"
#include "xkit/text_call.h"
#include "shared/personal_data.h"
#include "shared/icons.h"
#include <array>
#include <cstring>
#include <functional>
#include <optional>
#include <utility>

QuickNoteWidgets buildQuickNote() {
    // ── Quick Note Scratchpad overlay (Super+N) ───────────────────────────────
    // Floating panel: title field, body area, 5 colour pills, Save button.
    // Notes are stored server-side via NotesService.
    static const Color kNotePillColors[] = {
        {0.35f, 0.35f, 0.45f, 1.0f}, // 0=default (slate)
        {0.70f, 0.60f, 0.10f, 1.0f}, // 1=yellow
        {0.15f, 0.55f, 0.20f, 1.0f}, // 2=green
        {0.12f, 0.35f, 0.75f, 1.0f}, // 3=blue
        {0.65f, 0.15f, 0.35f, 1.0f}, // 4=pink
    };

    static const Color kNotePillRing[] = {kTransparent, withAlpha(shellTheme().text, 0.85f)};   // around the chosen one

    auto qn_color_idx = std::make_shared<int>(0); // active color index
    // The card: "New" makes it another, that an answer about the one before isn't for (its note would
    // be written over). One save of it at a time; asked for meanwhile, it's done after, with what was
    // written then: by the time it's its turn, there may be a new card with other words, or none.
    struct Card { uint32_t id = 0; personal::Note last; bool now = false; std::optional<personal::Note> again; };   // id 0: a new note
    auto qn_card = std::make_shared<std::shared_ptr<Card>>(std::make_shared<Card>());

    auto qn_title_field = std::make_shared<TextInputWidget>();
    qn_title_field->setPlaceholder(fbx::xkit::tr("Title"));
    qn_title_field->setFixedSize(340, 32);

    auto qn_body_field = std::make_shared<TextInputWidget>();
    qn_body_field->setPlaceholder(fbx::xkit::tr("Write a note…"));
    qn_body_field->setFixedSize(340, 80);

    // Color pill row
    auto qn_pill_row = std::make_shared<FlexRow>();
    qn_pill_row->setGap(6);
    // (A shared array, kept by the pills' callbacks: taken by reference it would be
    // gone once buildQuickNote() returns.)
    auto qn_pills = std::make_shared<std::array<std::shared_ptr<ButtonWidget>, 5>>();
    for (int ci = 0; ci < 5; ++ci) {
        // inner dot showing the colour
        auto dot = std::make_shared<ContainerWidget>(nullptr);
        dot->setBackgroundColor(kNotePillColors[ci]);
        dot->setFixedSize(20, 20);
        auto pill = std::make_shared<ButtonWidget>(dot,
            [ci, qn_color_idx, qn_pills]() {
                *qn_color_idx = ci;
                for (int j = 0; j < 5; ++j) (*qn_pills)[j]->setBackgroundColor(kNotePillRing[j == ci]);
            });
        static constexpr const char* kNotePillNames[] = {"Grey", "Yellow", "Green", "Blue", "Pink"};
        pill->setAccessibilityLabel(fbx::xkit::trf("{0} note", {fbx::xkit::tr(kNotePillNames[ci])}));
        pill->setBackgroundColor(kNotePillRing[ci == 0]);
        pill->setPadding(3);
        pill->setFixedSize(26, 26);
        (*qn_pills)[ci] = pill;
        qn_pill_row->addChild(pill);
    }

    auto qn_save_btn = std::make_shared<ButtonWidget>(
        std::make_shared<TextWidget>(fbx::xkit::tr("Save"), textSize(TextRole::Body)), [](){});
    qn_save_btn->setBackgroundColor(ThemeRole::AccentFill);
    qn_save_btn->setPadding(8);
    qn_save_btn->setFixedSize(80, 32);

    auto qn_clear_btn = std::make_shared<ButtonWidget>(
        std::make_shared<TextWidget>(fbx::xkit::tr("New"), textSize(TextRole::Body)), [](){});
    qn_clear_btn->setBackgroundColor(ThemeRole::Surface);
    qn_clear_btn->setPadding(8);
    qn_clear_btn->setFixedSize(60, 32);

    auto qn_btn_row = std::make_shared<FlexRow>(std::vector<std::shared_ptr<Widget>>{
        qn_pill_row,
        std::make_shared<Spacer>(1, 1, true),
        qn_clear_btn,
        std::make_shared<Spacer>(4, 1),
        qn_save_btn
    });
    qn_btn_row->setGap(4);

    auto qn_hdr_lbl = std::make_shared<TextWidget>(fbx::xkit::tr("Quick Note"), textSize(TextRole::Subtitle));
    qn_hdr_lbl->setColor(ThemeRole::Text);

    auto qn_close_btn = std::make_shared<ButtonWidget>(
        std::make_shared<TextWidget>(ICON_CLOSE, textSize(TextRole::Body)), [](){});
    qn_close_btn->setBackgroundColor(kTransparent);

    auto qn_hdr_row = std::make_shared<FlexRow>(std::vector<std::shared_ptr<Widget>>{
        qn_hdr_lbl,
        std::make_shared<Spacer>(1, 1, true),
        qn_close_btn
    });

    auto qn_inner = std::make_shared<FlexColumn>(std::vector<std::shared_ptr<Widget>>{
        qn_hdr_row,
        std::make_shared<Spacer>(1, 10),
        qn_title_field,
        std::make_shared<Spacer>(1, 6),
        qn_body_field,
        std::make_shared<Spacer>(1, 10),
        qn_btn_row
    });
    qn_inner->setPadding(16);
    qn_inner->setGap(0);

    auto notes_overlay = std::make_shared<ContainerWidget>(qn_inner);
    notes_overlay->setBackgroundColor(ThemeRole::Background, 0.97f);
    notes_overlay->setFixedSize(372, 240);
    notes_overlay->setVisibility(false);

    // Wire close button
    *qn_close_btn = ButtonWidget(qn_close_btn->child(), [notes_overlay]() {
        notes_overlay->setVisibility(false);
    });

    // Wire clear/new button
    *qn_clear_btn = ButtonWidget(qn_clear_btn->child(),
        [qn_title_field, qn_body_field, qn_color_idx, qn_pills, qn_card]() {
            *qn_card = std::make_shared<Card>();
            qn_title_field->setText("");
            qn_body_field->setText("");
            *qn_color_idx = 0;
            for (int j = 0; j < 5; ++j) (*qn_pills)[j]->setBackgroundColor(kNotePillRing[j == 0]);
        });

    // Wire save button (creates new or updates existing note)
    auto save_card = std::make_shared<std::function<void(std::shared_ptr<Card>, personal::Note)>>();
    *save_card = [me = std::weak_ptr(save_card)](std::shared_ptr<Card> card, personal::Note n) {
            if (card->now) { card->again = std::move(n); return; }
            card->now = true;
            n.id = card->id;
            const auto save = [card, me](const personal::Note& note) {
                callWithText<NotesStatusResponse>("com.freebsdx.Notes", note.id ? NotesOpcode::Update : NotesOpcode::Add, 0u, personal::writeAll<personal::Note>({note}),
                    [card, me, note](const NotesStatusResponse& r, const std::string&) {
                        card->id = r.id_;               // the next save updates it (or, deleted meanwhile, makes a new one)
                        card->last = note;
                        Toast::show(fbx::xkit::tr(r.success_ ? "Note saved" : "The note couldn't be saved"));
                        card->now = false;
                        if (auto next = std::exchange(card->again, std::nullopt))
                            if (const auto f = me.lock()) (*f)(card, std::move(*next));
                    });
            };
            if (!n.id) return save(n);
            // Written on in Notes since? Then that stays, and this is another note.
            callWithText<NotesStatusResponse>("com.freebsdx.Notes", NotesOpcode::Get, NotesIdRequest{n.id, {}}, "",
                [save, card, n](const NotesStatusResponse&, const std::string& text) {
                    personal::Note now = n;
                    const auto records = personal::readRecords(text);
                    const personal::Note there = records.empty() ? personal::Note{} : personal::noteFrom(records[0]);
                    if (there.title != card->last.title || there.body != card->last.body) now.id = 0;
                    now.pinned = now.id && there.pinned;
                    save(now);
                });
        };
    *qn_save_btn = ButtonWidget(qn_save_btn->child(), [save_card, qn_title_field, qn_body_field, qn_color_idx, qn_card] {
        personal::Note n;
        n.color = static_cast<uint8_t>(*qn_color_idx);
        n.title = qn_title_field->text();
        n.body = qn_body_field->text();
        if (g_shell_xbus && !(n.title.empty() && n.body.empty())) (*save_card)(*qn_card, std::move(n));
    });

    return {notes_overlay};
}
