#include "ui/UiChrome.h"

#include <algorithm>

namespace clara::ui {

void drawStatusBar(Canvas& canvas, const FontEngine& fonts, UiRegistry& hits,
                   const std::string& leftTitle, const SystemInfo& sys,
                   bool showBack) {
  canvas.fillRect(0, 0, Canvas::WIDTH, 84, color::WHITE);
  canvas.drawLine(24, 83, Canvas::WIDTH - 24, 83, color::BORDER_LIGHT, 2);

  int lx = 30;
  if (showBack) {
    canvas.drawIcon(IconKind::Back, lx + 20, 42, 30, color::BLACK);
    hits.add("__back", {0, 0, 100, 84});
    lx += 54;
  }

  canvas.drawSparkle(lx + 14, 42, 14, color::BLACK);
  hits.add("__palette", {lx - 6, 4, 60, 76});
  lx += 42;

  int titleY = (84 - fonts.lineHeight(FontStyle::SansBold, 29)) / 2;
  int rightY = (84 - fonts.lineHeight(FontStyle::SansRegular, 25)) / 2;
  fonts.drawText(canvas, lx, titleY, leftTitle,
                 {FontStyle::SansBold, 29, color::BLACK, TextAlign::Left, 450});

  int indLeft = drawSystemIndicators(canvas, fonts, Canvas::WIDTH - 32, 42, sys, 25);
  int qsLeft = std::max(lx + 200, indLeft - 24);
  hits.add("__quick_settings", {qsLeft, 0, Canvas::WIDTH - qsLeft, 84});
}

int drawSystemIndicators(Canvas& canvas, const FontEngine& fonts, int rightX, int centerY,
                         const SystemInfo& sys, int fontSize) {
  int x = rightX;

  // Clock
  const int timeLh = fonts.lineHeight(FontStyle::SansBold, fontSize);
  const int timeW = fonts.measureText(sys.timeStr, FontStyle::SansBold, fontSize);
  fonts.drawText(canvas, x - timeW, centerY - timeLh / 2, sys.timeStr,
                 {FontStyle::SansBold, fontSize, color::BLACK, TextAlign::Left, 0});
  x -= timeW + 26;

  // Battery icon: outline + nub, filled in proportion to the charge.
  const int bw = 40;
  const int bh = 22;
  const int nubW = 4;
  const int bx = x - nubW - bw;
  const int by = centerY - bh / 2;
  canvas.drawRect(bx, by, bw, bh, color::BLACK, 2);
  canvas.fillRect(bx + bw, centerY - 5, nubW, 10, color::BLACK);
  const int pct = std::clamp(sys.batteryPct, 0, 100);
  const int innerW = bw - 8;
  int fillW = (innerW * pct + 50) / 100;
  if (pct > 0) fillW = std::max(2, fillW);
  if (fillW > 0) canvas.fillRect(bx + 4, by + 4, fillW, bh - 8, color::BLACK);
  x = bx - 8;

  // Battery percentage
  const int pctSize = std::max(16, fontSize - 2);
  const std::string pctStr = std::to_string(pct) + "%";
  const int pctLh = fonts.lineHeight(FontStyle::SansRegular, pctSize);
  const int pctW = fonts.measureText(pctStr, FontStyle::SansRegular, pctSize);
  fonts.drawText(canvas, x - pctW, centerY - pctLh / 2, pctStr,
                 {FontStyle::SansRegular, pctSize, color::BLACK, TextAlign::Left, 0});
  x -= pctW;

  // Charging bolt, left of the percentage.
  if (sys.charging) {
    x -= 6;
    const int bt = centerY - 11;
    canvas.drawLine(x - 2, bt, x - 10, centerY + 1, color::BLACK, 2);
    canvas.drawLine(x - 10, centerY + 1, x - 2, centerY + 1, color::BLACK, 2);
    canvas.drawLine(x - 2, centerY + 1, x - 10, centerY + 11, color::BLACK, 2);
    x -= 12;
  }
  x -= 26;

  // Wi-Fi signal: four rising bars. Unknown strength while connected shows
  // all bars; offline shows empty bars with a slash through them.
  const int barW = 6;
  const int barGap = 3;
  const int barsW = 4 * barW + 3 * barGap;
  const int baseY = centerY + 11;
  const int wx = x - barsW;
  int bars = 0;
  if (sys.wifiConnected) bars = (sys.wifiBars < 0) ? 4 : std::clamp(sys.wifiBars, 0, 4);
  for (int i = 0; i < 4; ++i) {
    const int h = 7 + i * 5;
    const int bxi = wx + i * (barW + barGap);
    if (sys.wifiConnected && i < bars) {
      canvas.fillRect(bxi, baseY - h, barW, h, color::BLACK);
    } else {
      canvas.drawRect(bxi, baseY - h, barW, h, color::BORDER_MED, 1);
    }
  }
  if (!sys.wifiConnected) {
    canvas.drawLine(wx - 2, baseY - 22, wx + barsW + 2, baseY + 1, color::BLACK, 2);
  }
  return wx;
}

void drawBottomDock(Canvas& canvas, const FontEngine& fonts, UiRegistry& hits,
                    ScreenId activeScreen) {
  const int dockH = 136;
  const int dockY = Canvas::HEIGHT - dockH;
  canvas.fillRect(0, dockY, Canvas::WIDTH, dockH, color::WHITE);
  canvas.drawLine(24, dockY, Canvas::WIDTH - 24, dockY, color::BORDER_LIGHT, 2);

  struct DockTab {
    const char* id;
    const char* label;
    IconKind icon;
    ScreenId screen;
  };
  static constexpr DockTab kTabs[5] = {
      {"dock:library", "Library", IconKind::Book, ScreenId::Library},
      {"dock:copilot", "AI Copilot", IconKind::Sparkle, ScreenId::Copilot},
      {"dock:knowledge", "Knowledge", IconKind::Graph, ScreenId::KnowledgeGraph},
      {"dock:workspace", "Workspace", IconKind::Workspace, ScreenId::Workspace},
      {"dock:controls", "Controls", IconKind::Gear, ScreenId::DaemonConsole},
  };

  int tabW = (Canvas::WIDTH - 48) / 5;
  for (int i = 0; i < 5; ++i) {
    int tx = 24 + i * tabW;
    bool active = (activeScreen == kTabs[i].screen);
    if (active) {
      canvas.fillRoundedRect(tx + 10, dockY + 10, tabW - 20, 114, 18, color::SURFACE);
      canvas.fillRect(tx + tabW / 2 - 28, dockY + 2, 56, 5, color::BLACK);
    }
    canvas.drawIcon(kTabs[i].icon, tx + tabW / 2, dockY + 42, 42,
                    active ? color::BLACK : color::INK_MUTED, active);
    fonts.drawText(canvas, tx + 5, dockY + 82, kTabs[i].label,
                   {active ? FontStyle::SansBold : FontStyle::SansRegular, 23,
                    active ? color::BLACK : color::INK_MUTED, TextAlign::Center, tabW - 10});
    hits.add(kTabs[i].id, {tx, dockY, tabW, dockH});
  }
}

void drawButton(Canvas& canvas, const FontEngine& fonts, UiRegistry& hits,
                const std::string& id, int x, int y, int w, int h,
                const std::string& label, bool filled,
                IconKind icon, bool withIcon,
                int fontSize, int radius) {
  uint8_t bg = filled ? color::BLACK : color::WHITE;
  uint8_t fg = filled ? color::WHITE : color::BLACK;
  canvas.fillRoundedRect(x, y, w, h, radius, bg);
  canvas.drawRoundedRect(x, y, w, h, radius, filled ? color::BLACK : color::BORDER_MED, 2);

  FontStyle st = filled ? FontStyle::SansBold : FontStyle::SansRegular;
  int th = fonts.lineHeight(st, fontSize);
  int iconGap = (withIcon && !label.empty()) ? 34 : 0;
  if (withIcon && label.empty()) {
    canvas.drawIcon(icon, x + w / 2, y + h / 2, std::min(30, h / 2), fg);
    hits.add(id, {x, y, w, h});
    return;
  }

  int maxTextW = std::max(24, w - 24 - iconGap);
  std::string fit = fonts.truncateWithEllipsis(label, st, fontSize, maxTextW);
  int tw = fonts.measureText(fit, st, fontSize);

  int totalW = tw + iconGap;
  int startX = x + std::max(10, (w - totalW) / 2);
  if (withIcon) {
    canvas.drawIcon(icon, startX + 12, y + h / 2, 24, fg);
    startX += iconGap;
  }
  fonts.drawText(canvas, startX, y + (h - th) / 2, fit, {st, fontSize, fg, TextAlign::Left, 0});
  hits.add(id, {x, y, w, h});
}

void drawCheckbox(Canvas& canvas, const FontEngine& fonts, UiRegistry& hits,
                  const std::string& id, int x, int y, int w, int h,
                  const std::string& label, bool checked) {
  int boxSz = 42;
  int bx = x + 4;
  int by = y + (h - boxSz) / 2;
  if (checked) {
    canvas.fillRoundedRect(bx, by, boxSz, boxSz, 9, color::BLACK);
    canvas.drawIcon(IconKind::Check, bx + boxSz / 2, by + boxSz / 2, 28, color::WHITE);
  } else {
    canvas.fillRoundedRect(bx, by, boxSz, boxSz, 9, color::WHITE);
    canvas.drawRoundedRect(bx, by, boxSz, boxSz, 9, color::INK_BODY, 2);
  }
  int th = fonts.lineHeight(FontStyle::SansRegular, 26);
  fonts.drawText(canvas, bx + boxSz + 18, y + (h - th) / 2, label,
                 {FontStyle::SansRegular, 26, color::INK_BODY, TextAlign::Left, w - boxSz - 28});
  hits.add(id, {x, y, w, h});
}

void drawSlider(Canvas& canvas, const FontEngine& fonts, UiRegistry& hits,
                const std::string& id, int x, int y, int w,
                const std::string& label, const std::string& valueStr,
                float norm01) {
  float t = std::clamp(norm01, 0.0f, 1.0f);
  fonts.drawText(canvas, x, y, label + ": " + valueStr,
                 {FontStyle::SansBold, 25, color::INK_BODY, TextAlign::Left, w});

  int trackY = y + std::max(44, fonts.lineHeight(FontStyle::SansBold, 25) + 12);
  int trackH = 14;
  canvas.fillRoundedRect(x, trackY, w, trackH, 7, color::SURFACE_ALT);
  canvas.drawRoundedRect(x, trackY, w, trackH, 7, color::BORDER_MED, 1);
  int fillW = std::max(14, static_cast<int>(w * t));
  canvas.fillRoundedRect(x, trackY, fillW, trackH, 7, color::INK_MUTED);

  int knobX = x + static_cast<int>(w * t);
  int knobY = trackY + trackH / 2;
  canvas.fillCircle(knobX, knobY, 20, color::WHITE);
  canvas.drawCircle(knobX, knobY, 20, color::BLACK, 3);
  canvas.fillCircle(knobX, knobY, 7, color::BLACK);

  hits.add(id, {x - 20, y + 20, w + 40, 74});
}

void drawToast(Canvas& canvas, const FontEngine& fonts, const std::string& msg) {
  if (msg.empty()) return;
  int th = fonts.lineHeight(FontStyle::SansBold, 25);
  int pillH = std::max(68, th + 26);
  int tw = std::min(Canvas::WIDTH - 80, fonts.measureText(msg, FontStyle::SansBold, 25) + 68);
  int x = (Canvas::WIDTH - tw) / 2;
  int y = Canvas::HEIGHT - 304;
  canvas.fillRoundedRect(x, y, tw, pillH, pillH / 2, color::BLACK);
  fonts.drawText(canvas, x + 34, y + (pillH - th) / 2, msg,
                 {FontStyle::SansBold, 25, color::WHITE, TextAlign::Center, tw - 68});
}

void drawBusyBanner(Canvas& canvas, const FontEngine& fonts, const std::string& msg) {
  canvas.dimBackdrop(75);
  int th = fonts.lineHeight(FontStyle::SansBold, 28);
  int bh = std::max(160, th + fonts.lineHeight(FontStyle::SansRegular, 22) + 84);
  int bw = 720;
  int bx = (Canvas::WIDTH - bw) / 2;
  int by = (Canvas::HEIGHT - bh) / 2;
  canvas.fillRoundedRect(bx + 4, by + 6, bw, bh, 22, color::INK_MUTED);
  canvas.fillRoundedRect(bx, by, bw, bh, 22, color::WHITE);
  canvas.drawRoundedRect(bx, by, bw, bh, 22, color::BLACK, 3);
  canvas.drawSparkle(bx + 62, by + bh / 2, 20, color::BLACK);
  std::string txt = msg.empty() ? "Working..." : msg;
  fonts.drawText(canvas, bx + 104, by + 36, txt,
                 {FontStyle::SansBold, 28, color::BLACK, TextAlign::Left, bw - 136});
  fonts.drawText(canvas, bx + 104, by + 36 + th + 12, "Please wait...",
                 {FontStyle::SansRegular, 22, color::INK_MUTED, TextAlign::Left, bw - 136});
}

}  // namespace clara::ui
