#include "App.h"
#include "core/ClockSettings.h"
#include "ui/UiChrome.h"

#include <algorithm>
#include <cctype>
#include <memory>

namespace clara {

namespace {
constexpr int kTimeZonesPerPage = 26;  // two columns
}

void App::renderCommandPalette() {
  canvas_.dimBackdrop(110);

  const int mx = 52;
  const int my = 118;
  const int mw = Canvas::WIDTH - 104;  // 968

  struct ActionDef {
    std::string id;
    IconKind icon;
    std::string label;
  };
  std::vector<ActionDef> actions;
  const BookEntry* book = paletteBook();
  if (book) {
    actions.push_back({"pal:book:open", IconKind::Book, "Open"});
    if (book->shelf() != BookShelf::Files) {
      actions.push_back({"pal:book:read", IconKind::Check, book->isRead() ? "Mark as unread" : "Mark as read"});
    }
    if (book->fileShelf == BookShelf::Files) {
      actions.push_back({"pal:book:shelf", IconKind::Folder, book->keepInBooks ? "Move back to Files" : "Move to Books"});
    }
    actions.push_back({"pal:book:hide", IconKind::Lock, book->hidden ? "Show in Library again" : "Hide from Library"});
  }
  actions.push_back({"pal:act:summarize", IconKind::Sparkle, "Summarize current reading section"});
  actions.push_back({"pal:act:graph", IconKind::Sparkle, "Add concept to Knowledge Graph"});
  actions.push_back({"pal:act:cards", IconKind::Brain, "Generate flashcards & Anki sync"});
  actions.push_back({"pal:act:note", IconKind::Annotate, "Create new Markdown note"});
  if (screen_ != ScreenId::Library) {
    actions.push_back({"pal:act:xref", IconKind::Graph, "Cross-reference page with Second Brain"});
    actions.push_back({"pal:act:lookup", IconKind::Book, "AI terminology & translation lookup"});
    actions.push_back({"pal:act:vibe", IconKind::Sparkle, "Open Vibe Studio (AI App Builder)"});
    actions.push_back({"pal:act:daemon", IconKind::Gear, "Open System Controls & Daemon"});
  }

  const int rows = paletteResultText_.empty() ? static_cast<int>(actions.size()) : 8;
  const int mh = 446 + 96 * rows;

  canvas_.fillRoundedRect(mx + 6, my + 8, mw, mh, 26, color::INK_MUTED);
  canvas_.fillRoundedRect(mx, my, mw, mh, 26, color::WHITE);
  canvas_.drawRoundedRect(mx, my, mw, mh, 26, color::BLACK, 3);
  hits_.add("pal:noop", {mx, my, mw, mh});

  fonts_.drawText(canvas_, mx + 36, my + 32, book ? book->title : "✦ CLARA COMMAND PALETTE",
                  {FontStyle::SansBold, 29, color::BLACK, TextAlign::Left, mw - 130});
  canvas_.drawIcon(IconKind::Close, mx + mw - 54, my + 50, 32, color::BLACK);
  hits_.add("pal:close", {mx + mw - 100, my + 10, 90, 80});

  int barY = my + 98;
  canvas_.fillRoundedRect(mx + 32, barY, mw - 64, 86, 18, color::SURFACE);
  canvas_.drawRoundedRect(mx + 32, barY, mw - 64, 86, 18, color::BLACK, 2);
  canvas_.drawIcon(IconKind::Search, mx + 72, barY + 43, 30, color::INK_MUTED);
  fonts_.drawText(canvas_, mx + 114, barY + 26, "Ask Clara AI, type command, or capture...",
                  {FontStyle::SansRegular, 26, color::INK_MUTED, TextAlign::Left, mw - 200});
  canvas_.drawIcon(IconKind::Mic, mx + mw - 74, barY + 43, 30, color::INK_BODY);
  hits_.add("pal:omni", {mx + 32, barY, mw - 64, 86});

  if (!paletteResultText_.empty()) {
    int resY = barY + 108;
    canvas_.fillRoundedRect(mx + 32, resY, mw - 64, 420, 18, color::SURFACE);
    canvas_.drawRoundedRect(mx + 32, resY, mw - 64, 420, 18, color::BLACK, 2);
    fonts_.drawWrappedText(canvas_, mx + 56, resY + 26, mw - 112, 290, paletteResultText_,
                           {FontStyle::SansRegular, 26, color::BLACK, TextAlign::Left, 0, 10});
    ui::drawButton(canvas_, fonts_, hits_, "pal:clear_res", mx + 56, resY + 322, 260, 72,
                   "Back to Actions", false, IconKind::Back, false, 24, 14);
    ui::drawButton(canvas_, fonts_, hits_, "pal:close", mx + mw - 296, resY + 322, 240, 72,
                   "Done", true, IconKind::Check, false, 24, 14);
  } else {
    fonts_.drawText(canvas_, mx + 36, barY + 112, book ? book->author : "Quick Actions",
                    {FontStyle::SansBold, 25, color::INK_BODY, TextAlign::Left, mw - 72});

    int ay = barY + 150;
    for (const auto& action : actions) {
      canvas_.fillRoundedRect(mx + 32, ay, mw - 64, 86, 16, color::WHITE);
      canvas_.drawRoundedRect(mx + 32, ay, mw - 64, 86, 16, color::BORDER_LIGHT, 2);
      canvas_.drawIcon(action.icon, mx + 76, ay + 43, 32, color::BLACK);
      fonts_.drawText(canvas_, mx + 120, ay + 25, action.label,
                      {FontStyle::SansRegular, 26, color::BLACK, TextAlign::Left, mw - 170});
      hits_.add(action.id, {mx + 32, ay, mw - 64, 86});
      ay += 96;
    }
  }

  int fy = my + mh - 96;
  canvas_.drawLine(mx + 24, fy, mx + mw - 24, fy, color::BORDER_LIGHT, 2);
  fonts_.drawText(canvas_, mx + 36, fy + 30, "Long-press or swipe up to open",
                  {FontStyle::SansRegular, 23, color::INK_MUTED, TextAlign::Left, 580});
  ui::drawButton(canvas_, fonts_, hits_, "pal:close", mx + mw - 190, fy + 16, 156, 66,
                 "Esc  ×", false, IconKind::Close, false, 24, 14);
}

void App::renderQuickSettings(const SystemInfo& sys) {
  canvas_.dimBackdrop(95);

  const int dh = 1318;
  canvas_.fillRoundedRect(24, 16, Canvas::WIDTH - 48, dh, 26, color::WHITE);
  canvas_.drawRoundedRect(24, 16, Canvas::WIDTH - 48, dh, 26, color::BLACK, 3);
  hits_.add("qs:noop", {24, 16, Canvas::WIDTH - 48, dh});

  fonts_.drawText(canvas_, 58, 42, "✦ Quick Settings & Hardware",
                  {FontStyle::SansBold, 28, color::BLACK, TextAlign::Left, 720});
  ui::drawButton(canvas_, fonts_, hits_, "qs:close", Canvas::WIDTH - 192, 28, 136, 62,
                 "Close", false, IconKind::Close, false, 23, 14);

  ui::drawSlider(canvas_, fonts_, hits_, "qs:bright", 64, 114, Canvas::WIDTH - 128,
                 "Frontlight Brightness", std::to_string(sys.frontlightBrightness) + "%",
                 sys.frontlightBrightness / 100.0f);

  ui::drawSlider(canvas_, fonts_, hits_, "qs:warmth", 64, 218, Canvas::WIDTH - 128,
                 "Frontlight Warmth", std::to_string(sys.frontlightWarmth) + "%",
                 sys.frontlightWarmth / 100.0f);

  int row1Y = 332;
  int bw = (Canvas::WIDTH - 148) / 3;
  ui::drawButton(canvas_, fonts_, hits_, "qs:light_toggle", 58, row1Y, bw, 84,
                 sys.frontlightOn ? "Light: ON" : "Light: OFF", sys.frontlightOn, IconKind::Sparkle, false, 23, 16);
  ui::drawButton(canvas_, fonts_, hits_, "qs:wifi", 58 + bw + 16, row1Y, bw, 84,
                 sys.wifiConnected ? "Wi-Fi: ON" : "Wi-Fi: OFF", sys.wifiConnected, IconKind::Wifi, false, 23, 16);
  ui::drawButton(canvas_, fonts_, hits_, "qs:ai_mode", 58 + 2 * (bw + 16), row1Y, bw, 84,
                 store_.config().aiMode == "gemini" ? "AI: Gemini" : "AI: Offline",
                 store_.config().aiMode == "gemini", IconKind::Brain, false, 23, 16);

  int row2Y = 436;
  ui::drawButton(canvas_, fonts_, hits_, "qs:full_refresh", 58, row2Y, bw, 84,
                 "Full E-Ink Flash", false, IconKind::Refresh, false, 23, 16);
  ui::drawButton(canvas_, fonts_, hits_, "qs:sleep", 58 + bw + 16, row2Y, bw, 84,
                 "Sleep Device", false, IconKind::Lock, false, 23, 16);
  ui::drawButton(canvas_, fonts_, hits_, "qs:exit_nickel", 58 + 2 * (bw + 16), row2Y, bw, 84,
#ifdef CLARA_KINDLE
                 "Exit to Kindle",
#else
                 "Exit to Nickel",
#endif
                 true, IconKind::Back, false, 23, 16);

  // Reader & UI text scaling rows
  int row3Y = 548;
  fonts_.drawText(canvas_, 64, row3Y + 20, "Reader Text: " + std::to_string(store_.config().readerFontSize) + " px",
                  {FontStyle::SansBold, 24, color::INK_BODY, TextAlign::Left, 480});
  ui::drawButton(canvas_, fonts_, hits_, "qs:font_dec", Canvas::WIDTH - 340, row3Y + 4, 126, 72, "A-", false, IconKind::Minus, false, 25, 14);
  ui::drawButton(canvas_, fonts_, hits_, "qs:font_inc", Canvas::WIDTH - 196, row3Y + 4, 132, 72, "A+", false, IconKind::Plus, false, 25, 14);

  int row4Y = 640;
  fonts_.drawText(canvas_, 64, row4Y + 20, "UI Text Size: " + std::to_string(store_.config().uiFontScalePct) + "%",
                  {FontStyle::SansBold, 24, color::INK_BODY, TextAlign::Left, 480});
  ui::drawButton(canvas_, fonts_, hits_, "qs:ui_font_dec", Canvas::WIDTH - 340, row4Y + 4, 126, 72, "UI-", false, IconKind::Minus, false, 24, 14);
  ui::drawButton(canvas_, fonts_, hits_, "qs:ui_font_inc", Canvas::WIDTH - 196, row4Y + 4, 132, 72, "UI+", false, IconKind::Plus, false, 24, 14);

  int row5Y = 734;
  int bw2 = (Canvas::WIDTH - 132) / 2;
  ui::drawButton(canvas_, fonts_, hits_, "qs:ui_font_family", 58, row5Y, bw2, 82,
                 "UI Font: " + store_.config().uiFontFamily, false, IconKind::Book, false, 22, 14);
  ui::drawButton(canvas_, fonts_, hits_, "qs:reader_font_family", 58 + bw2 + 16, row5Y, bw2, 82,
                 "Book Font: " + store_.config().readerFontFamily, false, IconKind::Book, false, 22, 14);

  int row6Y = 838;
  ui::drawButton(canvas_, fonts_, hits_, "qs:toggle_ai_ctx", 58, row6Y, Canvas::WIDTH - 116, 82,
                 store_.config().autoContextualizer ? "Book AI Context: ON (Inline)" : "Book AI Context: OFF (On-Demand)",
                 store_.config().autoContextualizer, IconKind::Sparkle, false, 23, 14);

  int row7Y = 942;
  const int sleepMin = store_.config().sleepTimeoutMin;
  ui::drawButton(canvas_, fonts_, hits_, "qs:sleep_timer", 58, row7Y, Canvas::WIDTH - 116, 82,
                 sleepMin > 0 ? "Sleep Timer: " + std::to_string(sleepMin) + " min idle" : "Sleep Timer: Never",
                 sleepMin > 0, IconKind::Lock, false, 23, 14);

  int row8Y = 1046;
  ui::drawButton(canvas_, fonts_, hits_, "qs:time", 58, row8Y, Canvas::WIDTH - 116, 82,
                 "Time & Time Zone: " + timeZoneLabel(), false, IconKind::Gear, false, 23, 14);

  int row9Y = 1150;
  ui::drawButton(canvas_, fonts_, hits_, "qs:dock", 58, row9Y, Canvas::WIDTH - 116, 82,
                 "Customize Bottom Bar", false, IconKind::Gear, false, 23, 14);

  fonts_.drawText(canvas_, 58, 1266, "Swipe up or tap outside to dismiss  •  Hold Power 2s to exit",
                  {FontStyle::SansRegular, 21, color::INK_MUTED, TextAlign::Left, Canvas::WIDTH - 116});
}

std::string App::timeZoneLabel() const {
  const TimeZoneOption* tz = findTimeZone(store_.config().timeZone);
  const std::string offset = currentOffsetLabel(platform_.currentTime());
  const std::string name = tz ? tz->label : "Device default";
  return (offset.empty() || offset == name) ? name : name + " (" + offset + ")";
}

void App::renderTimeSettings() {
  canvas_.dimBackdrop(95);

  const int64_t now = platform_.currentTime();
  const int rightX = Canvas::WIDTH - 58;
  const int dh = 1078;
  canvas_.fillRoundedRect(24, 16, Canvas::WIDTH - 48, dh, 26, color::WHITE);
  canvas_.drawRoundedRect(24, 16, Canvas::WIDTH - 48, dh, 26, color::BLACK, 3);
  hits_.add("time:noop", {24, 16, Canvas::WIDTH - 48, dh});

  fonts_.drawText(canvas_, 58, 42, "Time & Time Zone",
                  {FontStyle::SansBold, 28, color::BLACK, TextAlign::Left, 720});
  ui::drawButton(canvas_, fonts_, hits_, "time:close", Canvas::WIDTH - 192, 28, 136, 62,
                 "Close", false, IconKind::Close, false, 23, 14);

  fonts_.drawText(canvas_, 58, 112, formatClockTime(now),
                  {FontStyle::SansBold, 56, color::BLACK, TextAlign::Left, Canvas::WIDTH - 116});
  fonts_.drawText(canvas_, 58, 206, formatClockDate(now),
                  {FontStyle::SansRegular, 25, color::INK_BODY, TextAlign::Left, Canvas::WIDTH - 116});

  ui::drawButton(canvas_, fonts_, hits_, "time:zone", 58, 266, Canvas::WIDTH - 116, 84,
                 "Time Zone: " + timeZoneLabel(), false, IconKind::Gear, false, 24, 14);
  ui::drawButton(canvas_, fonts_, hits_, "time:sync", 58, 366, Canvas::WIDTH - 116, 84,
                 "Set Clock from Internet", true, IconKind::Wifi, false, 24, 14);

  fonts_.drawText(canvas_, 58, 484, "Or set it by hand",
                  {FontStyle::SansBold, 25, color::INK_BODY, TextAlign::Left, 600});

  struct FieldRow {
    const char* key;
    const char* label;
  };
  static constexpr FieldRow kRows[5] = {
      {"hour", "Hour"}, {"minute", "Minute"}, {"day", "Day"}, {"month", "Month"}, {"year", "Year"}};
  int y = 542;
  for (const auto& row : kRows) {
    fonts_.drawText(canvas_, 64, y + 20, row.label,
                    {FontStyle::SansRegular, 26, color::BLACK, TextAlign::Left, 480});
    const std::string id = std::string("time:step:") + row.key;
    ui::drawButton(canvas_, fonts_, hits_, id + ":-", rightX - 336, y, 160, 84, "-", false, IconKind::Minus, false, 34, 14);
    ui::drawButton(canvas_, fonts_, hits_, id + ":+", rightX - 160, y, 160, 84, "+", false, IconKind::Plus, false, 34, 14);
    y += 98;
  }

  fonts_.drawText(canvas_, 58, 1042, "Changes apply right away",
                  {FontStyle::SansRegular, 21, color::INK_MUTED, TextAlign::Left, Canvas::WIDTH - 116});
}

void App::renderTimeZonePicker() {
  canvas_.dimBackdrop(95);

  const auto& zones = timeZoneOptions();
  const int kRowsPerCol = kTimeZonesPerPage / 2;
  const int kPerPage = kTimeZonesPerPage;
  const int total = static_cast<int>(zones.size()) + 1;  // + "Device default"
  const int pages = (total + kPerPage - 1) / kPerPage;
  timeZonePage_ = std::clamp(timeZonePage_, 0, pages - 1);

  const int dh = 1330;
  canvas_.fillRoundedRect(24, 16, Canvas::WIDTH - 48, dh, 26, color::WHITE);
  canvas_.drawRoundedRect(24, 16, Canvas::WIDTH - 48, dh, 26, color::BLACK, 3);
  hits_.add("tz:noop", {24, 16, Canvas::WIDTH - 48, dh});

  fonts_.drawText(canvas_, 58, 42, "Choose Time Zone",
                  {FontStyle::SansBold, 28, color::BLACK, TextAlign::Left, 720});
  ui::drawButton(canvas_, fonts_, hits_, "tz:back", Canvas::WIDTH - 192, 28, 136, 62,
                 "Back", false, IconKind::Back, false, 23, 14);

  const int colW = (Canvas::WIDTH - 132) / 2;
  const TimeZoneOption* selected = findTimeZone(store_.config().timeZone);
  for (int i = 0; i < kPerPage; ++i) {
    const int idx = timeZonePage_ * kPerPage + i;
    if (idx >= total) break;
    const TimeZoneOption* tz = (idx == 0) ? nullptr : &zones[static_cast<size_t>(idx - 1)];
    const std::string label =
        tz ? standardOffsetLabel(*tz) + (standardOffsetLabel(*tz) == tz->label ? "" : std::string("  ") + tz->label)
           : "Device default";
    ui::drawButton(canvas_, fonts_, hits_, std::string("tz:set:") + (tz ? tz->id : ""),
                   58 + (i / kRowsPerCol) * (colW + 16), 112 + (i % kRowsPerCol) * 84, colW, 74,
                   label, tz == selected, IconKind::Gear, false, 22, 14);
  }

  ui::drawButton(canvas_, fonts_, hits_, "tz:prev", 58, 1226, 220, 78, "Previous", false, IconKind::Back, false, 24, 14);
  fonts_.drawText(canvas_, Canvas::WIDTH / 2 - 200, 1246,
                  "Page " + std::to_string(timeZonePage_ + 1) + " of " + std::to_string(pages),
                  {FontStyle::SansRegular, 24, color::INK_MUTED, TextAlign::Center, 400});
  ui::drawButton(canvas_, fonts_, hits_, "tz:next", Canvas::WIDTH - 278, 1226, 220, 78, "Next", false, IconKind::Back, false, 24, 14);
}

void App::setDeviceClock(int64_t epoch) {
  if (!platform_.setSystemTime(epoch)) {
    showToast("Could not set the clock on this device");
    return;
  }
  platform_.log("[CLOCK] Clock set to " + formatClockDate(epoch) + " " + formatClockTime(epoch));
  platform_.getSystemInfo(true);  // refresh the cached status bar clock
  triggerRedraw(RefreshHint::GrayPartial);
}

void App::selectTimeZone(const std::string& id) {
  store_.config().timeZone = id;
  store_.saveConfig();
  applyTimeZone(id);
  platform_.log("[CLOCK] Time zone: " + timeZoneLabel());
  platform_.getSystemInfo(true);
  overlay_ = OverlayId::TimeSettings;
  triggerRedraw(RefreshHint::GrayPartial);
}

void App::syncClockFromInternet() {
  if (!platform_.getSystemInfo(false).wifiConnected) {
    showToast("Turn on Wi-Fi first");
    return;
  }
  auto epoch = std::make_shared<int64_t>(0);
  auto ok = std::make_shared<bool>(false);
  runAsync("Getting the time...", [this, epoch, ok]() {
    *ok = platform_.fetchNetworkTime(*epoch);
  }, [this, epoch, ok]() {
    if (!*ok) {
      showToast("No time server answered. Try again.");
      return;
    }
    showToast("Clock updated");
    setDeviceClock(*epoch);
  });
}

void App::renderAiHistory() {
  canvas_.dimBackdrop(95);

  const int dw = 720;
  canvas_.fillRoundedRect(0, 0, dw, Canvas::HEIGHT, 0, color::WHITE);
  canvas_.drawLine(dw, 0, dw, Canvas::HEIGHT, color::BLACK, 3);
  hits_.add("hist:noop", {0, 0, dw, Canvas::HEIGHT});

  fonts_.drawText(canvas_, 36, 36, "✦ AI History & Back",
                  {FontStyle::SansBold, 30, color::BLACK, TextAlign::Left, 480});
  ui::drawButton(canvas_, fonts_, hits_, "hist:close", dw - 166, 26, 134, 64,
                 "Close", false, IconKind::Close, false, 24, 14);

  ui::drawButton(canvas_, fonts_, hits_, "hist:back", 36, 114, dw - 72, 80,
                 "< Return to Previous Screen", false, IconKind::Back, false, 25, 16);

  int y = 218;
  for (size_t i = 0; i < std::min<size_t>(7, store_.history().size()); ++i) {
    const auto& h = store_.history()[i];
    if (y + 148 > Canvas::HEIGHT - 40) break;
    canvas_.fillRoundedRect(36, y, dw - 72, 136, 16, color::SURFACE);
    canvas_.drawRoundedRect(36, y, dw - 72, 136, 16, color::BORDER_MED, 1);
    fonts_.drawText(canvas_, 56, y + 18, h.kind + "  •  " + h.timestamp,
                    {FontStyle::SansBold, 21, color::INK_MUTED, TextAlign::Left, dw - 112});
    fonts_.drawText(canvas_, 56, y + 52, h.title,
                    {FontStyle::SansBold, 25, color::BLACK, TextAlign::Left, dw - 112});
    fonts_.drawText(canvas_, 56, y + 90, h.summary,
                    {FontStyle::SansRegular, 22, color::INK_BODY, TextAlign::Left, dw - 112});
    y += 152;
  }
}

void App::renderKeyboard() {
  canvas_.dimBackdrop(90);

  const int topY = 600;
  canvas_.fillRect(0, topY, Canvas::WIDTH, Canvas::HEIGHT - topY, color::WHITE);
  canvas_.drawLine(0, topY, Canvas::WIDTH, topY, color::BLACK, 3);
  hits_.add("kb:noop", {0, topY, Canvas::WIDTH, Canvas::HEIGHT - topY});

  fonts_.drawText(canvas_, 36, topY + 26, kbTitle_,
                  {FontStyle::SansBold, 27, color::BLACK, TextAlign::Left, 760});
  ui::drawButton(canvas_, fonts_, hits_, "kb:cancel", Canvas::WIDTH - 190, topY + 14, 156, 62,
                 "Cancel", false, IconKind::Close, false, 24, 14);

  // Input preview box — tail-scroll when long so user always sees latest characters
  int boxY = topY + 94;
  int boxW = Canvas::WIDTH - 72;
  canvas_.fillRoundedRect(36, boxY, boxW, 88, 16, color::SURFACE);
  canvas_.drawRoundedRect(36, boxY, boxW, 88, 16, color::BLACK, 2);

  std::string disp = kbBuffer_ + "|";
  int maxTextW = boxW - 44;
  if (fonts_.measureText(disp, FontStyle::SansRegular, 30) > maxTextW) {
    size_t cut = 0;
    while (cut + 1 < disp.size() &&
           fonts_.measureText("..." + disp.substr(cut), FontStyle::SansRegular, 30) > maxTextW) {
      ++cut;
    }
    disp = "..." + disp.substr(cut);
  }
  fonts_.drawText(canvas_, 58, boxY + 25, disp,
                  {FontStyle::SansRegular, 30, color::BLACK, TextAlign::Left, 0});

  static const char* kRowsAlpha[3][10] = {
      {"q", "w", "e", "r", "t", "y", "u", "i", "o", "p"},
      {"a", "s", "d", "f", "g", "h", "j", "k", "l", "-"},
      {"z", "x", "c", "v", "b", "n", "m", "/", ".", "?"},
  };
  static const char* kRowsSym[3][10] = {
      {"1", "2", "3", "4", "5", "6", "7", "8", "9", "0"},
      {"@", "#", "$", "_", "&", "-", "+", "(", ")", ":"},
      {"*", "\"", "'", ";", "!", ",", "[", "]", "=", "\\"},
  };

  int ky = boxY + 112;
  int kw = (Canvas::WIDTH - 72 - 9 * 10) / 10;  // 91
  int kh = 98;
  for (int r = 0; r < 3; ++r) {
    for (int c = 0; c < 10; ++c) {
      int kx = 36 + c * (kw + 10);
      std::string lbl = kbSymbols_ ? kRowsSym[r][c] : kRowsAlpha[r][c];
      if (!kbSymbols_ && kbShift_ && lbl.size() == 1 && std::isalpha(static_cast<unsigned char>(lbl[0]))) {
        lbl[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(lbl[0])));
      }
      ui::drawButton(canvas_, fonts_, hits_, "kb:key:" + lbl, kx, ky, kw, kh, lbl, false, IconKind::Sparkle, false, 34, 14);
    }
    ky += kh + 14;
  }

  // Bottom control row + URL convenience keys
  if (kbUrlMode_) {
    ui::drawButton(canvas_, fonts_, hits_, "kb:shift", 36, ky, 134, 98,
                   kbShift_ ? "SHIFT" : "shift", kbShift_, IconKind::Sparkle, false, 22, 14);
    ui::drawButton(canvas_, fonts_, hits_, "kb:sym", 180, ky, 114, 98,
                   kbSymbols_ ? "ABC" : "123", false, IconKind::Sparkle, false, 24, 14);
    ui::drawButton(canvas_, fonts_, hits_, "kb:key:.com", 304, ky, 130, 98,
                   ".com", false, IconKind::Sparkle, false, 25, 14);
    ui::drawButton(canvas_, fonts_, hits_, "kb:space", 444, ky, 246, 98,
                   "Space", false, IconKind::Sparkle, false, 24, 14);
  } else {
    ui::drawButton(canvas_, fonts_, hits_, "kb:shift", 36, ky, 150, 98,
                   kbShift_ ? "SHIFT" : "shift", kbShift_, IconKind::Sparkle, false, 24, 14);
    ui::drawButton(canvas_, fonts_, hits_, "kb:sym", 198, ky, 130, 98,
                   kbSymbols_ ? "ABC" : "123", false, IconKind::Sparkle, false, 25, 14);
    ui::drawButton(canvas_, fonts_, hits_, "kb:space", 340, ky, 352, 98,
                   "Space", false, IconKind::Sparkle, false, 25, 14);
  }
  ui::drawButton(canvas_, fonts_, hits_, "kb:bksp", 704, ky, 156, 98,
                 "DEL", false, IconKind::Back, false, 25, 14);
  ui::drawButton(canvas_, fonts_, hits_, "kb:done", 872, ky, 164, 98,
                 "Done", true, IconKind::Check, false, 27, 14);
}

void App::openCommandPalette(const std::string& bookId) {
  paletteResultText_.clear();
  paletteBookId_ = bookId;
  overlay_ = OverlayId::CommandPalette;
  triggerRedraw(RefreshHint::GrayPartial);
}

BookEntry* App::paletteBook() {
  return screen_ == ScreenId::Library && !paletteBookId_.empty() ? library_.findById(paletteBookId_) : nullptr;
}

void App::setBookRead(BookEntry& b, bool read) {
  b.setRead(read);
  library_.saveProgress();
  showToast(read ? "Marked as read" : "Marked as unread");
  triggerRedraw(RefreshHint::GrayPartial);
}

void App::runPaletteBookAction(const std::string& action) {
  BookEntry* b = paletteBook();
  overlay_ = OverlayId::None;
  triggerRedraw(RefreshHint::GrayPartial);
  if (!b) return;
  if (action == "open") {
    openBook(b->id);
  } else if (action == "read") {
    setBookRead(*b, !b->isRead());
  } else if (action == "hide") {
    b->hidden = !b->hidden;
    library_.saveProgress();
    showToast(b->hidden ? "Hidden. Find it under Hidden." : "Back in the Library");
  } else if (action == "shelf") {
    b->keepInBooks = !b->keepInBooks;
    library_.saveProgress();
    showToast(b->keepInBooks ? "Moved to Books" : "Moved to Files");
  }
}

void App::runPaletteAction(const std::string& actionId) {
  std::string passage = currentReadingPassage();
  BookEntry* held = paletteBook();
  BookEntry* b = held ? held : library_.findById(activeBookId_);
  const std::string bookId = b ? b->id : activeBookId_;
  int chIdx = b ? b->currentChapter : 0;
  std::string sourceRef = b ? (b->title + " (Ch. " + std::to_string(chIdx + 1) + ")") : "Clara Reader";

  if (actionId == "pal:act:summarize") {
    // Only a text page in the reader has the split view. Anywhere else the answer
    // belongs on the screen it was asked from, not in whichever book was open last.
    const bool inBook = screen_ == ScreenId::Reader && b && !b->isImageBook;
    const BookEntry* source = screen_ == ScreenId::Reader ? b : held;
    if (inBook) overlay_ = OverlayId::None;
    auto res = std::make_shared<SynthesisResult>();
    runAsync("✦ Summarizing this page...", [this, source, chIdx, passage, res]() {
      *res = ai_.synthesizePassage(source, chIdx, passage, true, true);
    }, [this, res, inBook]() {
      if (!inBook) {
        paletteResultText_ = res->detailText;
        return;
      }
      activeSynthesis_ = *res;
      hasSynthesis_ = true;
      deepenedSynthesis_ = true;
      splitMode_ = 1;
      navigateTo(ScreenId::Reader);
    });
  } else if (actionId == "pal:act:graph") {
    overlay_ = OverlayId::None;
    openKeyboard("Concept name to add to Graph", "", [this, sourceRef, bookId](const std::string& conceptName) {
      if (conceptName.empty()) return;
      store_.addOrConnectNode(conceptName, "Gestalt Perception", {sourceRef, "book", bookId, 0});
      showToast("Captured '" + conceptName + "' to Graph");
    });
  } else if (actionId == "pal:act:cards") {
    auto added = std::make_shared<int>(0);
    runAsync("✦ Generating flashcards...", [this, passage, sourceRef, added]() {
      *added = ai_.generateFlashcardsFromPassage(passage, sourceRef);
    }, [this, added]() {
      paletteResultText_ = "Generated " + std::to_string(*added) +
                           " spaced-repetition flashcard(s) and exported updated Anki deck to ClaraVault/anki_export.tsv.";
    });
  } else if (actionId == "pal:act:note") {
    overlay_ = OverlayId::None;
    openKeyboard("Create new Markdown note title", "", [this](const std::string& title) {
      if (title.empty()) return;
      activeNoteId_ = store_.createOrUpdateNote("", title, "## Capture\n\nLinked to [[Gestalt Perception]].", false);
      navigateTo(ScreenId::Notebook);
    });
  } else if (actionId == "pal:act:xref") {
    auto reply = std::make_shared<std::string>();
    auto cit = std::make_shared<std::string>();
    runAsync("✦ Cross-referencing Second Brain...", [this, passage, reply, cit]() {
      bool cloud = false;
      *reply = ai_.chatQuery("Cross-reference current page with Second Brain", passage, *cit, cloud);
    }, [this, reply, cit]() {
      paletteResultText_ = *reply + "\n\n[" + *cit + "]";
    });
  } else if (actionId == "pal:act:lookup") {
    auto terms = std::make_shared<std::string>();
    runAsync("✦ Looking up terminology...", [this, passage, terms]() {
      *terms = ai_.lookupTerms(passage);
    }, [this, terms]() {
      paletteResultText_ = *terms;
    });
  } else if (actionId == "pal:act:vibe") {
    overlay_ = OverlayId::None;
    navigateTo(ScreenId::VibeStudio);
  } else if (actionId == "pal:act:daemon") {
    overlay_ = OverlayId::None;
    navigateTo(ScreenId::DaemonConsole);
  }
}

bool App::handleOverlayHit(const std::string& id, int x, int y) {
  if (id.empty()) return false;

  if (overlay_ == OverlayId::CommandPalette) {
    if (id == "pal:close") {
      overlay_ = OverlayId::None;
      triggerRedraw(RefreshHint::GrayPartial);
      return true;
    }
    if (id == "pal:clear_res") {
      paletteResultText_.clear();
      triggerRedraw(RefreshHint::GrayPartial);
      return true;
    }
    if (id == "pal:omni") {
      openKeyboard("Ask Clara AI or capture concept", "", [this](const std::string& q) {
        if (q.empty()) return;
        std::string passage = currentReadingPassage();
        auto reply = std::make_shared<std::string>();
        auto cit = std::make_shared<std::string>();
        runAsync("✦ Asking Clara AI...", [this, q, passage, reply, cit]() {
          bool cloud = false;
          *reply = ai_.chatQuery(q, passage, *cit, cloud);
        }, [this, q, reply, cit]() {
          store_.chatMessages().push_back({true, q, ""});
          store_.chatMessages().push_back({false, *reply, *cit});
          copilotScroll_ = std::max(0, static_cast<int>(store_.chatMessages().size()) - 2);
          navigateTo(ScreenId::Copilot);
        });
      });
      return true;
    }
    if (id.rfind("pal:book:", 0) == 0) {
      runPaletteBookAction(id.substr(9));
      return true;
    }
    if (id.rfind("pal:act:", 0) == 0) {
      runPaletteAction(id);
      return true;
    }
    return true;
  }

  if (overlay_ == OverlayId::QuickSettings) {
    SystemInfo sys = platform_.getSystemInfo(false);
    if (id == "qs:close") {
      overlay_ = OverlayId::None;
      triggerRedraw(RefreshHint::GrayPartial);
      return true;
    }
    if (id == "qs:bright") {
      int pct = std::clamp(((x - 64) * 100) / std::max(1, Canvas::WIDTH - 128), 0, 100);
      platform_.setFrontlight(pct, sys.frontlightWarmth, pct > 0);
      triggerRedraw(RefreshHint::FastPartial);
      return true;
    }
    if (id == "qs:warmth") {
      int pct = std::clamp(((x - 64) * 100) / std::max(1, Canvas::WIDTH - 128), 0, 100);
      platform_.setFrontlight(sys.frontlightBrightness, pct, sys.frontlightOn);
      triggerRedraw(RefreshHint::FastPartial);
      return true;
    }
    if (id == "qs:light_toggle") {
      platform_.setFrontlight(sys.frontlightBrightness, sys.frontlightWarmth, !sys.frontlightOn);
      triggerRedraw(RefreshHint::FastPartial);
      return true;
    }
    if (id == "qs:wifi") {
      platform_.setWifiEnabled(!sys.wifiConnected);
      showToast(!sys.wifiConnected ? "Enabling Wi-Fi..." : "Disabling Wi-Fi...");
      return true;
    }
    if (id == "qs:ai_mode") {
      store_.cycleModelOrEngine();
      triggerRedraw(RefreshHint::FastPartial);
      return true;
    }
    if (id == "qs:font_dec") {
      stepReaderFontSize(-1);
      return true;
    }
    if (id == "qs:font_inc") {
      stepReaderFontSize(1);
      return true;
    }
    if (id == "qs:ui_font_dec") {
      stepUiFontScale(-1);
      return true;
    }
    if (id == "qs:ui_font_inc") {
      stepUiFontScale(1);
      return true;
    }
    if (id == "qs:ui_font_family") {
      cycleUiFontFamily();
      return true;
    }
    if (id == "qs:reader_font_family") {
      cycleReaderFontFamily();
      return true;
    }
    if (id == "qs:toggle_ai_ctx") {
      toggleBookAiContext();
      return true;
    }
    if (id == "qs:full_refresh") {
      overlay_ = OverlayId::None;
      triggerRedraw(RefreshHint::FullFlash);
      return true;
    }
    if (id == "qs:sleep_timer") {
      cycleSleepTimeout();
      triggerRedraw(RefreshHint::FastPartial);
      return true;
    }
    if (id == "qs:time") {
      overlay_ = OverlayId::TimeSettings;
      triggerRedraw(RefreshHint::GrayPartial);
      return true;
    }
    if (id == "qs:dock") {
      openDockEditor(0);
      return true;
    }
    if (id == "qs:sleep") {
      enterSleepMode();
      return true;
    }
    if (id == "qs:exit_nickel") {
      exitRequested_ = true;
      return true;
    }
    (void)y;
    return true;
  }

  if (overlay_ == OverlayId::TimeSettings) {
    if (id == "time:close") {
      overlay_ = OverlayId::None;
      triggerRedraw(RefreshHint::GrayPartial);
    } else if (id == "time:zone") {
      // Open on the page that shows the current choice.
      const auto& zones = timeZoneOptions();
      const TimeZoneOption* tz = findTimeZone(store_.config().timeZone);
      timeZonePage_ = tz ? static_cast<int>(tz - zones.data() + 1) / kTimeZonesPerPage : 0;
      overlay_ = OverlayId::TimeZonePicker;
      triggerRedraw(RefreshHint::GrayPartial);
    } else if (id == "time:sync") {
      syncClockFromInternet();
    } else if (id.rfind("time:step:", 0) == 0) {
      const std::string field = id.substr(10, id.size() - 12);
      const ClockField f = field == "hour"     ? ClockField::Hour
                           : field == "minute" ? ClockField::Minute
                           : field == "day"    ? ClockField::Day
                           : field == "month"  ? ClockField::Month
                                               : ClockField::Year;
      setDeviceClock(stepClockField(platform_.currentTime(), f, id.back() == '+' ? 1 : -1));
    }
    return true;
  }

  if (overlay_ == OverlayId::TimeZonePicker) {
    if (id == "tz:back") {
      overlay_ = OverlayId::TimeSettings;
      triggerRedraw(RefreshHint::GrayPartial);
    } else if (id == "tz:prev" || id == "tz:next") {
      timeZonePage_ += (id == "tz:next") ? 1 : -1;  // clamped when drawn
      triggerRedraw(RefreshHint::GrayPartial);
    } else if (id.rfind("tz:set:", 0) == 0) {
      selectTimeZone(id.substr(7));
    }
    return true;
  }

  if (overlay_ == OverlayId::DockEditor) return handleDockEditorHit(id);

  if (overlay_ == OverlayId::AiHistory) {
    if (id == "hist:close") {
      overlay_ = OverlayId::None;
      triggerRedraw(RefreshHint::GrayPartial);
      return true;
    }
    if (id == "hist:back") {
      overlay_ = OverlayId::None;
      handleHit("__back", x, y);
      return true;
    }
    return true;
  }

  if (overlay_ == OverlayId::Keyboard) {
    if (id == "kb:cancel") {
      overlay_ = OverlayId::None;
      triggerRedraw(RefreshHint::GrayPartial);
      return true;
    }
    if (id == "kb:done") {
      auto cb = kbOnSubmit_;
      std::string result = kbBuffer_;
      overlay_ = OverlayId::None;
      if (cb) cb(result);
      triggerRedraw(RefreshHint::GrayPartial);
      return true;
    }
    if (id == "kb:shift") {
      kbShift_ = !kbShift_;
      triggerRedraw(RefreshHint::FastPartial);
      return true;
    }
    if (id == "kb:sym") {
      kbSymbols_ = !kbSymbols_;
      triggerRedraw(RefreshHint::FastPartial);
      return true;
    }
    if (id == "kb:space") {
      kbBuffer_.push_back(' ');
      triggerRedraw(RefreshHint::FastPartial);
      return true;
    }
    if (id == "kb:bksp") {
      if (!kbBuffer_.empty()) kbBuffer_.pop_back();
      triggerRedraw(RefreshHint::FastPartial);
      return true;
    }
    if (id.rfind("kb:key:", 0) == 0) {
      kbBuffer_ += id.substr(7);
      if (kbShift_ && !kbSymbols_) kbShift_ = false;
      triggerRedraw(RefreshHint::FastPartial);
      return true;
    }
    return true;
  }

  return false;
}

}  // namespace clara
