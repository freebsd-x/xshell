// ── xshell panel builders: system administration: services, jobs, logs, packages, jails, VMs, security ──
// Definitions of buildXPanel(ctx) functions declared in shell_panels.h (see
// there for ShellContext and the `using namespace` rationale). One of six
// files split by area from the former shell_panels.cc so they compile in
// parallel and each compiler process stays small.
#include "shell_panels.h"
#include "xshell/shell_sandbox.h"
#include "xkit/application.h"
#include <format>
#include <cerrno>
#include <cstring>
#include <algorithm>
#include <iterator>
#include <ctime>
#include <thread>
#include "shared/icons.h"

// A sentence in lines of up to about 48 characters (a TextWidget is one line).
static void addLines(FlexColumn& to, const std::string& text, float size, Color color) {
    to.clearChildren();
    std::string line;
    const auto flush = [&] {
        if (line.empty()) return;
        auto t = std::make_shared<TextWidget>(std::exchange(line, {}), size);
        t->setColor(color);
        to.addChild(t);
    };
    for (size_t at = 0; at < text.size();) {
        const size_t end = std::min(text.find(' ', at), text.size());
        if (!line.empty() && line.size() + 1 + (end - at) > 48) flush();
        if (!line.empty()) line += ' ';
        line.append(text, at, end - at);
        at = end + 1;
    }
    flush();
}

// Taskbar "Updates" button.
void buildUpdatesButtonPanel(ShellContext& ctx) {
    // Shows "⬆N" badge when N pkg updates are available; hidden when up-to-date.
    auto upd_count = std::make_shared<uint32_t>(0);
    auto upd_badge_lbl = std::make_shared<TextWidget>("", textSize(TextRole::Caption));
    upd_badge_lbl->setColor(ThemeRole::OnAccent);
    auto upd_badge_box = std::make_shared<ContainerWidget>(upd_badge_lbl);
    upd_badge_box->setBackgroundColor(ThemeRole::AccentFill);
    upd_badge_box->setPadding(3);
    upd_badge_box->setVisibility(false);
    auto upd_icon_row = std::make_shared<FlexRow>(std::vector<std::shared_ptr<Widget>>{
        std::make_shared<TextWidget>(ICON_UPGRADE, textSize(TextRole::Subtitle)), upd_badge_box
    });
    // Callback wired after apps list is populated (forward-declare first)
    ctx.updates_btn = std::make_shared<ButtonWidget>(upd_icon_row, [](){});
    ctx.updates_btn->setPadding(6);
    ctx.updates_btn->setBackgroundColor(kTransparent);
    ctx.updates_btn->setVisibility(false); // hidden until first check

    ctx.update_upd_btn = [upd_count, upd_badge_lbl, upd_badge_box, updates_btn = ctx.updates_btn](uint32_t n) {
        *upd_count = n;
        if (n == 0) {
            updates_btn->setVisibility(false);
        } else {
            upd_badge_lbl->setText(std::to_string(n));
            updates_btn->setAccessibilityLabel(tr("Updates") + ", " + std::to_string(n));
            upd_badge_box->setVisibility(true);
            updates_btn->setVisibility(true);
        }
    };

    // Pressed, it does what the notice does: a Terminal on the update (shell_broadcast.cc writes
    // what it runs, each time there are any).
    {
        *ctx.updates_btn = ButtonWidget(ctx.updates_btn->child(), [] {
            if (!fbx::xshell::sandbox::readState("pkg-upgrade.sh").empty())
                launchApp("com.freebsdx.terminal", fbx::xshell::sandbox::statePath("pkg-upgrade.sh"));
        });
        ctx.updates_btn->setPadding(6);
        ctx.updates_btn->setBackgroundColor(kTransparent); // reassignment reset styling
    }
}

