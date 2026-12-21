#include "App.h"
#include "ui/UiChrome.h"

#include <algorithm>
#include <string>

namespace clara {

void App::renderVibeStudio(const SystemInfo& sys) {
  ui::drawStatusBar(canvas_, fonts_, hits_, "Vibe Studio  •  AI App Builder", sys, true);

  const int pad = 32;
  const int cardW = Canvas::WIDTH - pad * 2;

  // Hero Create Card (Swiss high-contrast card)
  const int heroY = 104;
  const int heroH = 228;
  canvas_.fillRoundedRect(pad + 4, heroY + 5, cardW, heroH, 22, color::BORDER_LIGHT);
  canvas_.fillRoundedRect(pad, heroY, cardW, heroH, 22, color::BLACK);
  canvas_.drawRoundedRect(pad, heroY, cardW, heroH, 22, color::BLACK, 3);

  canvas_.drawSparkle(pad + 48, heroY + 52, 22, color::WHITE);
  fonts_.drawText(canvas_, pad + 82, heroY + 32, "BUILD ANY E-INK APP WITH GEMINI",
                  {FontStyle::SansBold, 28, color::WHITE, TextAlign::Left, cardW - 110});
  fonts_.drawText(canvas_, pad + 32, heroY + 84,
                  "Swiss/Braun Lua 5.4 apps · Auto-finds free APIs · Live refine",
                  {FontStyle::SansRegular, 22, color::BORDER_LIGHT, TextAlign::Left, cardW - 64});

  ui::drawButton(canvas_, fonts_, hits_, "vibe:new", pad + 32, heroY + 134, 410, 70,
                 "Vibe Code New App", false, IconKind::Sparkle, true, 24, 16);

  std::string studioUrl = sys.ipAddr.empty()
                              ? "Wi-Fi off  •  :8080/studio"
                              : ("Phone/PC: http://" + sys.ipAddr + ":8080/studio");
  canvas_.fillRoundedRect(pad + 462, heroY + 134, cardW - 494, 70, 14, color::INK_BODY);
  canvas_.drawRoundedRect(pad + 462, heroY + 134, cardW - 494, 70, 14, color::BORDER_MED, 1);
  fonts_.drawText(canvas_, pad + 478, heroY + 154, studioUrl,
                  {FontStyle::SansRegular, 20, color::WHITE, TextAlign::Center, cardW - 526});

  // Quick-Start Idea Chips
  const int ideaY = heroY + heroH + 22;
  fonts_.drawText(canvas_, pad + 4, ideaY, "QUICK-START IDEAS",
                  {FontStyle::SansBold, 19, color::INK_MUTED, TextAlign::Left, 400});
  struct IdeaChip {
    const char* id;
    const char* label;
  };
  static constexpr IdeaChip kIdeas[4] = {
      {"vibe:idea:radar", "Flight Radar"},
      {"vibe:idea:weather", "Local Weather"},
      {"vibe:idea:clock", "World Clock"},
      {"vibe:idea:pomo", "Pomodoro"},
  };
  int cw = (cardW - 3 * 14) / 4;
  for (int i = 0; i < 4; ++i) {
    ui::drawButton(canvas_, fonts_, hits_, kIdeas[i].id, pad + i * (cw + 14), ideaY + 34, cw, 64,
                   kIdeas[i].label, false, IconKind::Sparkle, false, 21, 32);
  }

  // Installed Apps Grid
  int gridTop = ideaY + 124;
  if (!lastVibeError_.empty()) {
    const int errH = 92;
    canvas_.fillRoundedRect(pad, gridTop, cardW, errH, 16, color::SURFACE);
    canvas_.drawRoundedRect(pad, gridTop, cardW, errH, 16, color::BLACK, 2);
    fonts_.drawText(canvas_, pad + 20, gridTop + 14, "LAST BUILD ERROR",
                    {FontStyle::SansBold, 15, color::BLACK, TextAlign::Left, cardW - 140});
    fonts_.drawText(canvas_, pad + 20, gridTop + 40, lastVibeError_,
                    {FontStyle::SansRegular, 20, color::INK_BODY, TextAlign::Left, cardW - 120});
    ui::drawButton(canvas_, fonts_, hits_, "vibe:clear_err", pad + cardW - 84, gridTop + 20, 64, 52,
                   "", false, IconKind::Close, true, 20, 12);
    gridTop += errH + 20;
  }
  fonts_.drawText(canvas_, pad + 4, gridTop,
                  "INSTALLED APPS (" + std::to_string(vibeApps_.size()) + ")",
                  {FontStyle::SansBold, 19, color::INK_MUTED, TextAlign::Left, 400});

  const int gapX = 24;
  const int gapY = 22;
  const int appW = (cardW - gapX) / 2;
  const int appH = 264;
  const int startY = gridTop + 34;

  if (vibeApps_.empty()) {
    canvas_.fillRoundedRect(pad, startY, cardW, 200, 20, color::SURFACE);
    canvas_.drawRoundedRect(pad, startY, cardW, 200, 20, color::BORDER_MED, 2);
    fonts_.drawText(canvas_, pad + 24, startY + 76, "No apps yet. Tap 'Vibe Code New App' to build your first.",
                    {FontStyle::SansRegular, 24, color::INK_MUTED, TextAlign::Center, cardW - 48});
  } else {
    const int total = static_cast<int>(vibeApps_.size());
    const int perPage = 4;
    const int pages = (total + perPage - 1) / perPage;
    vibePage_ = std::clamp(vibePage_, 0, pages - 1);
    for (int i = 0; i < perPage && vibePage_ * perPage + i < total; ++i) {
      const auto& a = vibeApps_[static_cast<size_t>(vibePage_ * perPage + i)];
      int col = i % 2;
      int row = i / 2;
      int x = pad + col * (appW + gapX);
      int y = startY + row * (appH + gapY);

      canvas_.fillRoundedRect(x + 3, y + 4, appW, appH, 20, color::BORDER_LIGHT);
      canvas_.fillRoundedRect(x, y, appW, appH, 20, color::WHITE);
      canvas_.drawRoundedRect(x, y, appW, appH, 20, color::BLACK, 2);

      // Top status badge
      std::string badgeTxt = a.missingRequired ? "SETUP NEEDED" : (a.refreshSec > 0 ? "LIVE SYNC" : "READY");
      int bW = 148;
      canvas_.fillRoundedRect(x + 22, y + 20, bW, 30, 15, a.missingRequired ? color::SURFACE_ALT : color::BLACK);
      fonts_.drawText(canvas_, x + 26, y + 25, badgeTxt,
                      {FontStyle::SansBold, 14, a.missingRequired ? color::BLACK : color::WHITE,
                       TextAlign::Center, bW - 8});

      if (a.refreshSec > 0) {
        fonts_.drawText(canvas_, x + appW - 102, y + 25, std::to_string(a.refreshSec) + "s",
                        {FontStyle::SansRegular, 17, color::INK_MUTED, TextAlign::Right, 80});
      }

      fonts_.drawText(canvas_, x + 22, y + 68, a.name,
                      {FontStyle::SansBold, 28, color::BLACK, TextAlign::Left, appW - 44});
      fonts_.drawWrappedText(canvas_, x + 22, y + 112, appW - 44, 62, a.subtitle,
                             {FontStyle::SansRegular, 20, color::INK_MUTED, TextAlign::Left, 0, 6});

      // Action buttons
      int by = y + appH - 76;
      ui::drawButton(canvas_, fonts_, hits_, "vibe:open:" + a.id, x + 20, by, 196, 56,
                     "Open", true, IconKind::Sparkle, false, 22, 12);
      ui::drawButton(canvas_, fonts_, hits_, "vibe:setup:" + a.id, x + 228, by, 134, 56,
                     "Setup", false, IconKind::Gear, false, 20, 12);
      ui::drawButton(canvas_, fonts_, hits_, "vibe:del:" + a.id, x + 374, by, appW - 394, 56,
                     "Del", false, IconKind::Close, false, 20, 12);
    }
    if (pages > 1) {
      const int py = startY + 2 * (appH + gapY);
      ui::drawButton(canvas_, fonts_, hits_, "vibe:prev_page", pad, py, 220, 76, "Previous", false, IconKind::Back, false, 24, 14);
      fonts_.drawText(canvas_, Canvas::WIDTH / 2 - 200, py + 20,
                      "Page " + std::to_string(vibePage_ + 1) + " of " + std::to_string(pages),
                      {FontStyle::SansRegular, 24, color::INK_MUTED, TextAlign::Center, 400});
      ui::drawButton(canvas_, fonts_, hits_, "vibe:next_page", pad + cardW - 220, py, 220, 76, "Next", false, IconKind::Back, false, 24, 14);
    }
  }

  drawDock(ScreenId::VibeStudio);
}

void App::renderVibeAppRun(const SystemInfo& sys) {
  std::string title = vibeRuntime_.manifest().name.empty() ? "Vibe App" : vibeRuntime_.manifest().name;
  ui::drawStatusBar(canvas_, fonts_, hits_, title, sys, true);

  if (asyncBusy_.load()) {
    // Do not touch lua_State* while fetch() is running on worker thread
    canvas_.fillRect(0, 84, Canvas::WIDTH, 1228, color::SURFACE);
    canvas_.fillRoundedRect(120, 560, Canvas::WIDTH - 240, 180, 22, color::WHITE);
    canvas_.drawRoundedRect(120, 560, Canvas::WIDTH - 240, 180, 22, color::BLACK, 3);
    fonts_.drawText(canvas_, 150, 622, "Syncing live telemetry...",
                    {FontStyle::SansBold, 28, color::BLACK, TextAlign::Center, Canvas::WIDTH - 300});
  } else if (!vibeRuntime_.lastError().empty()) {
    int pad = 48;
    canvas_.fillRoundedRect(pad, 260, Canvas::WIDTH - pad * 2, 420, 22, color::SURFACE);
    canvas_.drawRoundedRect(pad, 260, Canvas::WIDTH - pad * 2, 420, 22, color::BLACK, 3);
    fonts_.drawText(canvas_, pad + 32, 304, "App Script Error",
                    {FontStyle::SansBold, 32, color::BLACK, TextAlign::Left, Canvas::WIDTH - pad * 2 - 64});
    fonts_.drawWrappedText(canvas_, pad + 32, 368, Canvas::WIDTH - pad * 2 - 64, 180,
                           vibeRuntime_.lastError(),
                           {FontStyle::SansRegular, 22, color::INK_BODY, TextAlign::Left, 0, 8});
    ui::drawButton(canvas_, fonts_, hits_, "vibe:autofix", pad + 32, 576, 360, 74,
                   "Auto-Fix with Gemini", true, IconKind::Sparkle, true, 23, 14);
    ui::drawButton(canvas_, fonts_, hits_, "vibe:setup", pad + 412, 576, 220, 74,
                   "Setup", false, IconKind::Gear, false, 23, 14);
  } else {
    bool ok = vibeRuntime_.runRender(canvas_, fonts_, hits_);
    if (!ok) {
      int pad = 48;
      canvas_.fillRoundedRect(pad, 260, Canvas::WIDTH - pad * 2, 420, 22, color::SURFACE);
      canvas_.drawRoundedRect(pad, 260, Canvas::WIDTH - pad * 2, 420, 22, color::BLACK, 3);
      fonts_.drawText(canvas_, pad + 32, 304, "Render Error",
                      {FontStyle::SansBold, 32, color::BLACK, TextAlign::Left, Canvas::WIDTH - pad * 2 - 64});
      fonts_.drawWrappedText(canvas_, pad + 32, 368, Canvas::WIDTH - pad * 2 - 64, 180,
                             vibeRuntime_.lastError(),
                             {FontStyle::SansRegular, 22, color::INK_BODY, TextAlign::Left, 0, 8});
      ui::drawButton(canvas_, fonts_, hits_, "vibe:autofix", pad + 32, 576, 360, 74,
                     "Auto-Fix with Gemini", true, IconKind::Sparkle, true, 23, 14);
    }
  }

  // Dedicated bottom Vibe App control bar (y=1312..1448)
  const int barY = 1312;
  const int barH = Canvas::HEIGHT - barY;
  canvas_.fillRect(0, barY, Canvas::WIDTH, barH, color::WHITE);
  canvas_.drawLine(24, barY, Canvas::WIDTH - 24, barY, color::BORDER_LIGHT, 2);

  int gap = 14;
  int pad = 24;
  int bw = (Canvas::WIDTH - pad * 2 - gap * 4) / 5;
  int by = barY + 26;
  int bh = 84;
  ui::drawButton(canvas_, fonts_, hits_, "vibe:back", pad + (bw + gap) * 0, by, bw, bh,
                 "Apps", false, IconKind::Back, true, 22, 16);
  ui::drawButton(canvas_, fonts_, hits_, "vibe:refresh", pad + (bw + gap) * 1, by, bw, bh,
                 "Sync", false, IconKind::Refresh, true, 22, 16);
  ui::drawButton(canvas_, fonts_, hits_, "vibe:setup", pad + (bw + gap) * 2, by, bw, bh,
                 "Setup", false, IconKind::Gear, true, 22, 16);
  ui::drawButton(canvas_, fonts_, hits_, "vibe:refine", pad + (bw + gap) * 3, by, bw, bh,
                 "Refine", true, IconKind::Sparkle, true, 22, 16);
  ui::drawButton(canvas_, fonts_, hits_, "dock:workspace", pad + (bw + gap) * 4, by, bw, bh,
                 "Home", false, IconKind::Workspace, true, 22, 16);
}

void App::renderVibeAppSetup(const SystemInfo& sys) {
  ui::drawStatusBar(canvas_, fonts_, hits_, "Setup  •  " + setupManifest_.name, sys, true);

  const int pad = 32;
  const int cardW = Canvas::WIDTH - pad * 2;

  fonts_.drawText(canvas_, pad + 4, 108,
                  setupManifest_.subtitle.empty() ? "Configure app settings & API keys" : setupManifest_.subtitle,
                  {FontStyle::SansRegular, 24, color::INK_MUTED, TextAlign::Left, cardW});

  int y = 160;
  if (setupManifest_.fields.empty()) {
    canvas_.fillRoundedRect(pad, y, cardW, 130, 18, color::SURFACE);
    canvas_.drawRoundedRect(pad, y, cardW, 130, 18, color::BORDER_MED, 2);
    fonts_.drawText(canvas_, pad + 24, y + 48, "No configuration required — ready to launch!",
                    {FontStyle::SansRegular, 24, color::BLACK, TextAlign::Center, cardW - 48});
    y += 156;
  } else {
    for (size_t i = 0; i < setupManifest_.fields.size(); ++i) {
      const auto& f = setupManifest_.fields[i];
      if (y + 122 > 1060) break;
      bool isSecret = (f.type == "secret");
      std::string curVal = isSecret ? setupSecretsDraft_[f.key] : setupConfigDraft_[f.key];
      if (curVal.empty() && !isSecret) curVal = f.defaultVal;
      bool missingReq = f.required && curVal.empty();

      std::string displayVal;
      if (isSecret) {
        if (curVal.empty()) displayVal = f.placeholder.empty() ? "(not set)" : f.placeholder;
        else if (curVal.size() > 4) displayVal = "••••••••" + curVal.substr(curVal.size() - 4);
        else displayVal = "••••";
      } else {
        displayVal = curVal.empty() ? (f.placeholder.empty() ? "(not set)" : f.placeholder) : curVal;
      }

      canvas_.fillRoundedRect(pad, y, cardW, 118, 18, color::WHITE);
      canvas_.drawRoundedRect(pad, y, cardW, 118, 18, missingReq ? color::BLACK : color::BORDER_MED, missingReq ? 3 : 2);

      fonts_.drawText(canvas_, pad + 24, y + 18, f.label,
                      {FontStyle::SansBold, 25, color::BLACK, TextAlign::Left, cardW - 310});
      if (f.required) {
        canvas_.fillRoundedRect(pad + cardW - 328, y + 18, 112, 30, 15, missingReq ? color::BLACK : color::SURFACE_ALT);
        fonts_.drawText(canvas_, pad + cardW - 322, y + 23, missingReq ? "REQUIRED" : "SET",
                        {FontStyle::SansBold, 13, missingReq ? color::WHITE : color::INK_BODY,
                         TextAlign::Center, 100});
      }

      fonts_.drawText(canvas_, pad + 24, y + 64, displayVal,
                      {FontStyle::SansRegular, 22, curVal.empty() ? color::INK_MUTED : color::INK_BODY,
                       TextAlign::Left, cardW - 240});

      std::string btnLabel = (f.type == "choice" && !f.options.empty()) ? "Cycle" : "Edit";
      ui::drawButton(canvas_, fonts_, hits_, "vibe:field:" + std::to_string(i),
                     pad + cardW - 196, y + 24, 172, 70, btnLabel, false, IconKind::Gear, false, 23, 14);
      y += 136;
    }
  }

  // Companion Web UI Tip Card
  int tipY = std::max(y + 16, 1050);
  if (tipY + 120 < 1260) {
    canvas_.fillRoundedRect(pad, tipY, cardW, 112, 18, color::SURFACE);
    canvas_.drawRoundedRect(pad, tipY, cardW, 112, 18, color::BORDER_LIGHT, 2);
    std::string url = sys.ipAddr.empty() ? "http://<device-ip>:8080/studio"
                                         : ("http://" + sys.ipAddr + ":8080/studio");
    fonts_.drawText(canvas_, pad + 24, tipY + 20, "TIP: Paste API keys or addresses from your phone/PC",
                    {FontStyle::SansBold, 20, color::BLACK, TextAlign::Left, cardW - 48});
    fonts_.drawText(canvas_, pad + 24, tipY + 58, url,
                    {FontStyle::SansRegular, 23, color::INK_BODY, TextAlign::Left, cardW - 48});
  }

  // Bottom CTA bar
  const int ctaY = 1204;
  ui::drawButton(canvas_, fonts_, hits_, "vibe:setup_cancel", pad, ctaY, 240, 86,
                 "Cancel", false, IconKind::Back, false, 24, 16);
  ui::drawButton(canvas_, fonts_, hits_, "vibe:setup_skip", pad + 260, ctaY, 260, 86,
                 "Preview Demo", false, IconKind::Sparkle, false, 23, 16);
  ui::drawButton(canvas_, fonts_, hits_, "vibe:setup_save", pad + 540, ctaY, cardW - 540, 86,
                 "Save & Launch App", true, IconKind::Check, false, 25, 16);
}

}  // namespace clara
