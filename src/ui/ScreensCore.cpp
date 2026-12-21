#include "App.h"
#include "ui/UiChrome.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace clara {

void App::renderSleepScreen(const SystemInfo& sys) {
  canvas_.fillRect(0, 0, Canvas::WIDTH, Canvas::HEIGHT, color::WHITE);

  int cardX = 64;
  int cardY = 180;
  int cardW = Canvas::WIDTH - 128;
  int cardH = Canvas::HEIGHT - 360;
  canvas_.fillRoundedRect(cardX + 6, cardY + 8, cardW, cardH, 28, color::BORDER_LIGHT);
  canvas_.fillRoundedRect(cardX, cardY, cardW, cardH, 28, color::SURFACE);
  canvas_.drawRoundedRect(cardX, cardY, cardW, cardH, 28, color::BLACK, 3);

  canvas_.fillCircle(Canvas::WIDTH / 2, cardY + 170, 74, color::WHITE);
  canvas_.drawCircle(Canvas::WIDTH / 2, cardY + 170, 74, color::BLACK, 3);
  canvas_.drawSparkle(Canvas::WIDTH / 2, cardY + 170, 44, color::BLACK);

  fonts_.drawText(canvas_, cardX + 40, cardY + 286, "CLARA AIOS",
                  {FontStyle::SansBold, 40, color::BLACK, TextAlign::Center, cardW - 80});
  fonts_.drawText(canvas_, cardX + 40, cardY + 356, "Sleeping",
                  {FontStyle::SansRegular, 28, color::INK_MUTED, TextAlign::Center, cardW - 80});

  canvas_.drawLine(cardX + 90, cardY + 436, cardX + cardW - 90, cardY + 436, color::BORDER_MED, 2);

  if (BookEntry* b = library_.findById(activeBookId_)) {
    fonts_.drawText(canvas_, cardX + 48, cardY + 474, "CURRENTLY READING",
                    {FontStyle::SansBold, 21, color::INK_MUTED, TextAlign::Center, cardW - 96});
    fonts_.drawWrappedText(canvas_, cardX + 56, cardY + 520, cardW - 112, 160, b->title,
                           {FontStyle::SerifBold, 34, color::BLACK, TextAlign::Center, 0, 10});
    int pct = std::clamp(static_cast<int>(std::round(b->progressPct)), 0, 100);
    std::string sub = b->isImageBook
                          ? ("Page " + std::to_string(b->currentPage + 1) + "  •  " + std::to_string(pct) + "%")
                          : (std::to_string(pct) + "% read");
    fonts_.drawText(canvas_, cardX + 48, cardY + 694, sub,
                    {FontStyle::SansRegular, 24, color::INK_BODY, TextAlign::Center, cardW - 96});
  } else {
    fonts_.drawText(canvas_, cardX + 48, cardY + 540, "Low-power E-Ink standby",
                    {FontStyle::SansRegular, 26, color::INK_BODY, TextAlign::Center, cardW - 96});
  }

  std::string sysLine = std::to_string(sys.batteryPct) + "% Battery  •  " + sys.dateStr + "  •  " + sys.timeStr;
  fonts_.drawText(canvas_, cardX + 48, cardY + cardH - 156, sysLine,
                  {FontStyle::SansBold, 24, color::INK_BODY, TextAlign::Center, cardW - 96});
  fonts_.drawText(canvas_, cardX + 48, cardY + cardH - 94, "Press Power button to wake",
                  {FontStyle::SansRegular, 23, color::INK_MUTED, TextAlign::Center, cardW - 96});
}

void App::renderWorkspace(const SystemInfo& sys) {
  ui::drawStatusBar(canvas_, fonts_, hits_, "CLARA AIOS  •  Workspace", sys, false);

  // Sub-status pill + Page 1/2 switcher
  std::string llmStatus = (store_.config().aiMode == "gemini")
                              ? ("Gemini: " + store_.config().geminiModel + "  •  " +
                                 std::to_string(sys.batteryPct) + "%")
                              : ("Local RAG (Offline)  •  " + std::to_string(sys.batteryPct) + "%");
  canvas_.fillRoundedRect(32, 100, 680, 64, 16, color::SURFACE);
  canvas_.drawRoundedRect(32, 100, 680, 64, 16, color::BORDER_LIGHT, 2);
  int llmY = 100 + (64 - fonts_.lineHeight(FontStyle::SansBold, 24)) / 2;
  fonts_.drawText(canvas_, 54, llmY, llmStatus,
                  {FontStyle::SansBold, 24, color::INK_BODY, TextAlign::Left, 630});
  hits_.add("ws:llm_banner", {32, 100, 680, 64});

  ui::drawButton(canvas_, fonts_, hits_, "ws:page:0", 732, 100, 146, 64, "Core", wsPage_ == 0, IconKind::Workspace, false, 23, 14);
  ui::drawButton(canvas_, fonts_, hits_, "ws:page:1", 892, 100, 148, 64, "Tools", wsPage_ == 1, IconKind::Gear, false, 23, 14);

  struct TileDef {
    const char* id;
    const char* title;
    std::string sub;
    IconKind icon;
  };

  TileDef coreTiles[8] = {
      {"tile:library", "Library & Manga", std::to_string(library_.books().size()) + " Books • EPUB/CBZ", IconKind::Book},
      {"tile:copilot", "AI Copilot",
       store_.config().aiMode == "gemini" ? "Gemini Cloud Active" : "Local RAG Chat", IconKind::Sparkle},
      {"tile:graph", "Knowledge Graph", std::to_string(store_.graphNodes().size()) + " Concepts", IconKind::Graph},
      {"tile:notebook", "Notebook", "Markdown (" + std::to_string(store_.notes().size()) + ")", IconKind::Notebook},
      {"tile:browser", "Web Browser", "E-Ink Reader Mode", IconKind::Globe},
      {"tile:transfer", "Wi-Fi Transfer", "PC/Phone & Cloud", IconKind::Upload},
      {"tile:flashcards", "Flashcards",
       "Active Recall (" + std::to_string(store_.flashcards().size()) + ")", IconKind::Brain},
      {"tile:settings", "Daemon Controls", "AI & System Setup", IconKind::Gear},
  };

  TileDef toolTiles[5] = {
      {"tile:audio", "Audio & Pods", std::to_string(store_.transcripts().size()) + " Transcripts", IconKind::Headphones},
#ifdef CLARA_KINDLE
      {"tile:files", "File Workspace", "Browse Kindle Drive", IconKind::Folder},
#else
      {"tile:files", "File Workspace", "Browse Kobo Drive", IconKind::Folder},
#endif
      {"tile:adv", "Advanced Setup", "Wi-Fi, Key, Sleep", IconKind::Gear},
      {"tile:logs", "System Logs", "View clara.log", IconKind::Log},
      {"tile:vibe", "Vibe Studio", "AI App Builder • Lua", IconKind::Sparkle},
  };

  const int count = (wsPage_ == 0) ? 8 : 5;
  const TileDef* tiles = (wsPage_ == 0) ? coreTiles : toolTiles;

  const int marginX = 32;
  const int gapX = 28;
  const int gapY = 22;
  const int startY = 184;
  const int tileW = (Canvas::WIDTH - 2 * marginX - gapX) / 2;  // 490
  const int tileH = 262;

  for (int i = 0; i < count; ++i) {
    int col = i % 2;
    int row = i / 2;
    int x = marginX + col * (tileW + gapX);
    int y = startY + row * (tileH + gapY);

    canvas_.fillRoundedRect(x + 4, y + 5, tileW, tileH, 22, color::BORDER_LIGHT);
    canvas_.fillRoundedRect(x, y, tileW, tileH, 22, color::WHITE);
    canvas_.drawRoundedRect(x, y, tileW, tileH, 22, color::INK_BODY, 2);

    canvas_.fillRoundedRect(x + tileW / 2 - 52, y + 28, 104, 92, 20, color::SURFACE);
    canvas_.drawIcon(tiles[i].icon, x + tileW / 2, y + 74, 58, color::BLACK);

    int titleY = y + 136;
    int subY = titleY + fonts_.lineHeight(FontStyle::SansBold, 31) + 6;
    fonts_.drawText(canvas_, x + 20, titleY, tiles[i].title,
                   {FontStyle::SansBold, 31, color::BLACK, TextAlign::Center, tileW - 40});
    fonts_.drawText(canvas_, x + 20, subY, tiles[i].sub,
                   {FontStyle::SansRegular, 24, color::INK_MUTED, TextAlign::Center, tileW - 40});
    hits_.add(tiles[i].id, {x, y, tileW, tileH});
  }

  ui::drawBottomDock(canvas_, fonts_, hits_, ScreenId::Workspace);
}

void App::renderMangaReader(const BookEntry& b, const SystemInfo& sys) {
  canvas_.fillRect(0, 0, Canvas::WIDTH, Canvas::HEIGHT, color::WHITE);
  if (ensureMangaPageLoaded(b)) {
    canvas_.drawGrayscaleImage(cachedMangaGray_.data(), cachedMangaW_, cachedMangaH_,
                               {0, 0, Canvas::WIDTH, Canvas::HEIGHT},
                               mangaCrispContrast_, mangaZoom_, mangaPanX_, mangaPanY_);
  } else {
    fonts_.drawText(canvas_, 40, Canvas::HEIGHT / 2 - 24, "Unable to decode manga page.",
                    {FontStyle::SansBold, 30, color::BLACK, TextAlign::Center, Canvas::WIDTH - 80});
  }

  int total = static_cast<int>(b.imageEntries.size());
  int pg = std::clamp(b.currentPage, 0, std::max(0, total - 1));

  // Page turn & HUD touch regions registered FIRST (lowest z-order)
  std::string leftAction = mangaRtl_ ? "manga:next" : "manga:prev";
  std::string rightAction = mangaRtl_ ? "manga:prev" : "manga:next";
  hits_.add(leftAction, {0, 90, Canvas::WIDTH * 30 / 100, Canvas::HEIGHT - 280});
  hits_.add("manga:hud", {Canvas::WIDTH * 30 / 100, 90, Canvas::WIDTH * 40 / 100, Canvas::HEIGHT - 280});
  hits_.add(rightAction, {Canvas::WIDTH * 70 / 100, 90, Canvas::WIDTH * 30 / 100, Canvas::HEIGHT - 280});

  if (!mangaHudVisible_) {
    std::string pgStr = std::to_string(pg + 1) + " / " + std::to_string(total);
    canvas_.fillRoundedRect(Canvas::WIDTH - 166, Canvas::HEIGHT - 64, 144, 44, 14, color::WHITE);
    canvas_.drawRoundedRect(Canvas::WIDTH - 166, Canvas::HEIGHT - 64, 144, 44, 14, color::BORDER_MED, 2);
    fonts_.drawText(canvas_, Canvas::WIDTH - 166, Canvas::HEIGHT - 55, pgStr,
                    {FontStyle::SansBold, 23, color::BLACK, TextAlign::Center, 144});
    return;
  }

  // Floating HUD top & bottom bars
  ui::drawStatusBar(canvas_, fonts_, hits_, b.title, sys, true);

  const int barH = 218;
  const int barY = Canvas::HEIGHT - barH;
  canvas_.fillRect(0, barY, Canvas::WIDTH, barH, color::WHITE);
  canvas_.drawLine(0, barY, Canvas::WIDTH, barY, color::BLACK, 2);

  std::string scrubLabel = "Page " + std::to_string(pg + 1) + " of " + std::to_string(total) +
                           (mangaRtl_ ? "  •  Manga RTL" : "  •  LTR");
  float norm = (total > 1) ? static_cast<float>(pg) / static_cast<float>(total - 1) : 0.0f;
  ui::drawSlider(canvas_, fonts_, hits_, "manga:scrub", 44, barY + 18, Canvas::WIDTH - 88,
                 "Progress", scrubLabel, norm);

  char zBuf[24];
  std::snprintf(zBuf, sizeof(zBuf), "Zoom %.1fx", mangaZoom_);
  int bw = (Canvas::WIDTH - 108) / 4;
  int by = barY + 122;
  ui::drawButton(canvas_, fonts_, hits_, "manga:rtl", 28, by, bw, 76,
                 mangaRtl_ ? "Dir: RTL" : "Dir: LTR", false, IconKind::DividerArrows, false, 24, 14);
  ui::drawButton(canvas_, fonts_, hits_, "manga:contrast", 28 + (bw + 16), by, bw, 76,
                 mangaCrispContrast_ ? "Tone: Crisp" : "Tone: Soft", mangaCrispContrast_, IconKind::Image, false, 24, 14);
  ui::drawButton(canvas_, fonts_, hits_, "manga:zoom", 28 + 2 * (bw + 16), by, bw, 76,
                 zBuf, mangaZoom_ > 1.05f, IconKind::Search, false, 24, 14);
  ui::drawButton(canvas_, fonts_, hits_, "manga:note", 28 + 3 * (bw + 16), by, bw, 76,
                 "✦ Note", true, IconKind::Annotate, false, 24, 14);
}

void App::renderReader(const SystemInfo& sys) {
  BookEntry* b = library_.findById(activeBookId_);
  if (!b) {
    ui::drawStatusBar(canvas_, fonts_, hits_, "Reader", sys, true);
    fonts_.drawWrappedText(canvas_, 64, 520, Canvas::WIDTH - 128, 220,
                           "No books loaded yet. Open Library or Wi-Fi Transfer to add EPUB, CBZ, or PDF files.",
                           {FontStyle::SansRegular, 28, color::INK_MUTED, TextAlign::Center, 0, 10});
    ui::drawBottomDock(canvas_, fonts_, hits_, ScreenId::Library);
    return;
  }
  if (b->isImageBook) {
    renderMangaReader(*b, sys);
    return;
  }
  ensureReaderPagination();

  int chIdx = std::clamp(b->currentChapter, 0, static_cast<int>(b->chapters.size()) - 1);
  int pgIdx = std::clamp(b->currentPage, 0, std::max(0, static_cast<int>(cachedPages_.size()) - 1));
  int pct = std::clamp(static_cast<int>(std::round(b->progressPct)), 1, 100);

  // Register page turn margins FIRST (lowest z-order so header, AI pill, and dock always win!)
  hits_.add("reader:prev_page", {0, 90, 150, 1200});
  hits_.add("reader:next_page", {Canvas::WIDTH - 150, 90, 150, 1200});

  // Reader header (84px)
  canvas_.fillRect(0, 0, Canvas::WIDTH, 84, color::WHITE);
  canvas_.drawLine(24, 83, Canvas::WIDTH - 24, 83, color::BORDER_LIGHT, 2);
  canvas_.drawIcon(IconKind::Back, 48, 42, 30, color::BLACK);
  hits_.add("__back", {0, 0, 98, 84});
  canvas_.drawSparkle(106, 42, 14, color::BLACK);
  hits_.add("__palette", {86, 4, 56, 76});
  int hdrY = (84 - fonts_.lineHeight(FontStyle::SansBold, 28)) / 2;
  fonts_.drawText(canvas_, 138, hdrY, "Reader",
                  {FontStyle::SansBold, 28, color::BLACK, TextAlign::Left, 170});

  // Font A- / A+ & Inline AI context quick buttons in header
  ui::drawButton(canvas_, fonts_, hits_, "reader:font_dec", 330, 14, 74, 56, "A-", false, IconKind::Minus, false, 22, 12);
  ui::drawButton(canvas_, fonts_, hits_, "reader:font_inc", 412, 14, 74, 56, "A+", false, IconKind::Plus, false, 22, 12);
  ui::drawButton(canvas_, fonts_, hits_, "reader:toggle_ctx", 498, 14, 126, 56,
                 store_.config().autoContextualizer ? "AI:On" : "AI:Off",
                 store_.config().autoContextualizer, IconKind::Sparkle, false, 22, 12);

  int indLeft = ui::drawSystemIndicators(canvas_, fonts_, Canvas::WIDTH - 24, 42, sys, 22);
  std::string meta = "Ch. " + std::to_string(chIdx == 1 && b->id == "master-emissary" ? 7 : (chIdx + 1)) +
                     " • " + std::to_string(pct) + "%";
  int metaY = (84 - fonts_.lineHeight(FontStyle::SansRegular, 22)) / 2;
  int metaRight = indLeft - 18;
  int metaMaxW = std::max(0, metaRight - 640);
  if (metaMaxW >= 60) {
    fonts_.drawText(canvas_, metaRight - metaMaxW, metaY, meta,
                    {FontStyle::SansRegular, 22, color::INK_MUTED, TextAlign::Right, metaMaxW});
  }
  int qsLeft = std::max(632, indLeft - 16);
  hits_.add("__quick_settings", {qsLeft, 0, Canvas::WIDTH - qsLeft, 84});

  if (splitMode_ == 0) {
    int fontPx = store_.config().readerFontSize;
    int y = 108;
    if (pgIdx == 0) {
      fonts_.drawText(canvas_, 52, y, b->title,
                      {FontStyle::SerifBold, 42, color::BLACK, TextAlign::Center, Canvas::WIDTH - 104});
      y += 56;
      fonts_.drawText(canvas_, 52, y, "by " + b->author,
                      {FontStyle::SerifItalic, 29, color::INK_MUTED, TextAlign::Center, Canvas::WIDTH - 104});
      y += 48;
      canvas_.drawLine(Canvas::WIDTH / 2 - 90, y, Canvas::WIDTH / 2 + 90, y, color::BORDER_MED, 2);
      y += 30;
    } else {
      fonts_.drawText(canvas_, 52, y, b->title + " — " + b->chapters[chIdx].title,
                      {FontStyle::SansBold, 24, color::INK_MUTED, TextAlign::Center, Canvas::WIDTH - 104});
      y += 48;
    }

    const auto& lines = cachedPages_[pgIdx].lines;
    int step = fonts_.lineHeight(FontStyle::SerifRegular, fontPx) + 12;
    int pillInsertAfterLine = std::min<int>(3, std::max<int>(1, static_cast<int>(lines.size()) / 3));
    int bracketStartLine = pillInsertAfterLine + 1;
    int bracketEndLine = std::min<int>(static_cast<int>(lines.size()) - 1, bracketStartLine + 3);
    int badgeLine = bracketEndLine;
    for (int k = bracketStartLine; k <= bracketEndLine && k < static_cast<int>(lines.size()); ++k) {
      if (!lines[k].empty() && 56 + fonts_.measureText(lines[k], FontStyle::SerifRegular, fontPx) + 76 <= Canvas::WIDTH - 52) {
        badgeLine = k;
        break;
      }
    }
    int bracketTopY = 0;
    int bracketBotY = 0;

    for (size_t i = 0; i < lines.size(); ++i) {
      if (y + step > 1280) break;
      if (store_.config().autoContextualizer && static_cast<int>(i) == pillInsertAfterLine) {
        y += 8;
        std::string pillTxt = "✦ AI Context: " +
                              (activeSynthesis_.coreConcept.size() > 28
                                   ? activeSynthesis_.coreConcept.substr(0, 26) + "..."
                                   : activeSynthesis_.coreConcept) +
                              " (2 links)";
        int pillW = std::min(Canvas::WIDTH - 108, fonts_.measureText(pillTxt, FontStyle::SansBold, 24) + 84);
        int pillX = Canvas::WIDTH - 52 - pillW;
        canvas_.fillRoundedRect(pillX, y, pillW, 60, 30, color::SURFACE);
        canvas_.drawRoundedRect(pillX, y, pillW, 60, 30, color::INK_BODY, 2);
        fonts_.drawText(canvas_, pillX + 24, y + 14, pillTxt,
                        {FontStyle::SansBold, 24, color::BLACK, TextAlign::Left, pillW - 64});
        canvas_.drawIcon(IconKind::ArrowUpRight, pillX + pillW - 30, y + 30, 20, color::BLACK);
        hits_.add("reader:pill", {pillX, y, pillW, 60});
        y += 74;
      }

      if (static_cast<int>(i) == bracketStartLine) bracketTopY = y - 4;

      if (!lines[i].empty()) {
        fonts_.drawText(canvas_, 56, y, lines[i],
                        {FontStyle::SerifRegular, fontPx, color::INK_BODY, TextAlign::Left, 0});
        if (store_.config().autoContextualizer && static_cast<int>(i) == badgeLine) {
          int textEndX = 56 + fonts_.measureText(lines[i], FontStyle::SerifRegular, fontPx);
          if (textEndX + 74 <= Canvas::WIDTH - 52) {
            int badgeX = textEndX + 12;
            int badgeY = y + 4;
            canvas_.fillRoundedRect(badgeX, badgeY, 54, 34, 9, color::SURFACE_ALT);
            canvas_.drawRoundedRect(badgeX, badgeY, 54, 34, 9, color::BORDER_MED, 1);
            fonts_.drawText(canvas_, badgeX + 8, badgeY + 5, "✦1",
                            {FontStyle::SansBold, 20, color::BLACK, TextAlign::Left, 0});
          }
        }
      }
      if (static_cast<int>(i) == bracketEndLine) bracketBotY = y + step - 6;
      y += step;
    }

    if (store_.config().autoContextualizer && bracketTopY > 0 && bracketBotY > bracketTopY) {
      int lx = 36;
      int rx = Canvas::WIDTH - 36;
      canvas_.drawLine(lx, bracketTopY, lx, bracketBotY, color::BLACK, 3);
      canvas_.drawLine(lx, bracketTopY, lx + 16, bracketTopY, color::BLACK, 3);
      canvas_.drawLine(lx, bracketBotY, lx + 16, bracketBotY, color::BLACK, 3);
      canvas_.drawLine(rx, bracketTopY, rx, bracketBotY, color::BLACK, 3);
      canvas_.drawLine(rx - 16, bracketTopY, rx, bracketTopY, color::BLACK, 3);
      canvas_.drawLine(rx - 16, bracketBotY, rx, bracketBotY, color::BLACK, 3);
    }

    // Contextual bottom dock (large 94px buttons)
    const int dockY = 1308;
    canvas_.fillRect(0, dockY - 10, Canvas::WIDTH, Canvas::HEIGHT - dockY + 10, color::WHITE);
    canvas_.drawLine(28, dockY - 10, Canvas::WIDTH - 28, dockY - 10, color::BORDER_LIGHT, 2);
    ui::drawButton(canvas_, fonts_, hits_, "reader:ask", 32, dockY + 8, 464, 94,
                   "✦ Ask Clara AI", false, IconKind::Sparkle, false, 26, 47);
    ui::drawButton(canvas_, fonts_, hits_, "reader:annotate", 514, dockY + 8, 240, 94,
                   "Annotate", false, IconKind::Annotate, true, 25, 47);
    ui::drawButton(canvas_, fonts_, hits_, "reader:synthesize", 772, dockY + 8, 268, 94,
                   "✦ Synthesize", true, IconKind::Sparkle, false, 25, 47);
  } else {
    // SPLIT-SCREEN AI SYNTHESIS & CITATION (52% / 48%)
    int dividerY = (splitMode_ == 1) ? 752 : 450;
    int splitFont = std::max(28, store_.config().readerFontSize - 6);

    fonts_.drawText(canvas_, 52, 98, b->title + " — " + b->chapters[chIdx].title,
                    {FontStyle::SansBold, 23, color::INK_MUTED, TextAlign::Center, Canvas::WIDTH - 104});
    int y = 144;
    const auto& lines = cachedPages_[pgIdx].lines;
    int step = fonts_.lineHeight(FontStyle::SerifRegular, splitFont) + 10;
    int hlStart = 1;
    int hlEnd = std::min<int>(static_cast<int>(lines.size()) - 1, 4);
    int splitBadgeLine = hlEnd;
    for (int k = hlStart; k <= hlEnd && k < static_cast<int>(lines.size()); ++k) {
      if (!lines[k].empty() && 56 + fonts_.measureText(lines[k], FontStyle::SerifRegular, splitFont) + 74 <= Canvas::WIDTH - 52) {
        splitBadgeLine = k;
        break;
      }
    }
    for (size_t i = 0; i < lines.size(); ++i) {
      if (y + step > dividerY - 14) break;
      if (static_cast<int>(i) >= hlStart && static_cast<int>(i) <= hlEnd && !lines[i].empty()) {
        canvas_.fillRect(48, y - 2, Canvas::WIDTH - 96, step - 2, color::SURFACE);
        canvas_.drawLine(52, y + step - 8, Canvas::WIDTH - 60, y + step - 8, color::INK_MUTED, 2);
      }
      if (!lines[i].empty()) {
        fonts_.drawText(canvas_, 54, y, lines[i],
                        {FontStyle::SerifRegular, splitFont, color::INK_BODY, TextAlign::Left, 0});
      }
      if (static_cast<int>(i) == splitBadgeLine) {
        int textEndX = 54 + fonts_.measureText(lines[i], FontStyle::SerifRegular, splitFont);
        if (textEndX + 70 <= Canvas::WIDTH - 52) {
          int bx = textEndX + 12;
          int by = y + 2;
          canvas_.fillRoundedRect(bx, by, 54, 34, 9, color::BLACK);
          fonts_.drawText(canvas_, bx + 8, by + 5, "✦1",
                          {FontStyle::SansBold, 20, color::WHITE, TextAlign::Left, 0});
        }
      }
      y += step;
    }

    // Divider handle [ ↕ ]
    canvas_.drawLine(28, dividerY + 24, Canvas::WIDTH - 28, dividerY + 24, color::INK_BODY, 2);
    canvas_.fillRoundedRect(Canvas::WIDTH / 2 - 58, dividerY, 116, 48, 16, color::WHITE);
    canvas_.drawRoundedRect(Canvas::WIDTH / 2 - 58, dividerY, 116, 48, 16, color::BLACK, 2);
    canvas_.drawIcon(IconKind::DividerArrows, Canvas::WIDTH / 2, dividerY + 24, 30, color::BLACK);
    hits_.add("reader:divider", {Canvas::WIDTH / 2 - 100, dividerY - 10, 200, 72});

    // Bottom AI SYNTHESIS & CITATIONS card
    int cardX = 32;
    int cardY = dividerY + 62;
    int cardW = Canvas::WIDTH - 64;
    int cardH = Canvas::HEIGHT - cardY - 24;
    canvas_.fillRoundedRect(cardX, cardY, cardW, cardH, 22, color::SURFACE);
    canvas_.drawRoundedRect(cardX, cardY, cardW, cardH, 22, color::BLACK, 2);

    int cy = cardY + 28;
    fonts_.drawText(canvas_, cardX + 32, cy, "✦ AI SYNTHESIS & CITATIONS",
                    {FontStyle::SansBold, 28, color::BLACK, TextAlign::Left, cardW - 64});
    cy += 56;

    auto drawBullet = [&](const std::string& label, const std::string& val) {
      std::string full = "•  " + label + " " + val;
      auto wr = fonts_.drawWrappedText(canvas_, cardX + 32, cy, cardW - 64, 150, full,
                                       {FontStyle::SansRegular, 26, color::INK_BODY, TextAlign::Left, 0, 8});
      cy = wr.endY + 14;
    };

    drawBullet("Core Concept:", activeSynthesis_.coreConcept);
    drawBullet("Citation [✦1]:", activeSynthesis_.citationLabel);
    std::string relStr = activeSynthesis_.relatedNotes.empty()
                             ? "Connected to \"Cognitive Architecture\" (+3 links)"
                             : activeSynthesis_.relatedNotes.front();
    int relY = cy;
    drawBullet("Related Notes:", relStr + "  ↗");
    hits_.add("reader:open_note", {cardX + 24, relY - 4, cardW - 48, 64});

    if (deepenedSynthesis_ && !activeSynthesis_.detailText.empty()) {
      canvas_.drawLine(cardX + 32, cy, cardX + cardW - 32, cy, color::BORDER_LIGHT, 2);
      cy += 16;
      fonts_.drawWrappedText(canvas_, cardX + 32, cy, cardW - 64, cardY + cardH - 126 - cy,
                             activeSynthesis_.detailText,
                             {FontStyle::SansRegular, 24, color::INK_BODY, TextAlign::Left, 0, 8});
    }

    int btnY = cardY + cardH - 108;
    int btnGap = 16;
    int b1W = 360;
    int b2W = 240;
    int b3W = cardW - 64 - b1W - b2W - 2 * btnGap;
    ui::drawButton(canvas_, fonts_, hits_, "reader:deepen", cardX + 32, btnY, b1W, 84,
                   "✦ Deepen Synthesis", false, IconKind::Sparkle, false, 24, 16);
    ui::drawButton(canvas_, fonts_, hits_, "reader:cite", cardX + 32 + b1W + btnGap, btnY, b2W, 84,
                   "✦ Cite", false, IconKind::Cite, false, 24, 16);
    ui::drawButton(canvas_, fonts_, hits_, "reader:save_notes",
                   cardX + 32 + b1W + b2W + 2 * btnGap, btnY, b3W, 84,
                   "Save to Notes", true, IconKind::Notebook, false, 24, 16);
  }
}

void App::renderKnowledgeGraph(const SystemInfo& sys) {
  std::string rightInfo = std::to_string(store_.graphNodes().size()) + " Nodes  •  Graph View";
  canvas_.fillRect(0, 0, Canvas::WIDTH, 84, color::WHITE);
  canvas_.drawLine(24, 83, Canvas::WIDTH - 24, 83, color::BORDER_LIGHT, 2);
  canvas_.drawSparkle(44, 42, 14, color::BLACK);
  hits_.add("__palette", {16, 4, 60, 76});
  fonts_.drawText(canvas_, 76, 22, "Knowledge Brain",
                  {FontStyle::SansBold, 29, color::BLACK, TextAlign::Left, 400});
  fonts_.drawText(canvas_, Canvas::WIDTH - 32, 26, rightInfo,
                  {FontStyle::SansRegular, 24, color::INK_MUTED, TextAlign::Right, 0});
  hits_.add("__quick_settings", {Canvas::WIDTH - 440, 0, 440, 84});
  (void)sys;

  const int topY = 86;
  const int drawerH = graphDrawerOpen_ ? 360 : 88;
  const int dockY = Canvas::HEIGHT - 136;
  const int drawerY = dockY - drawerH;
  const int canvasH = drawerY - topY;

  canvas_.pushClip({0, topY, Canvas::WIDTH, canvasH});
  canvas_.fillRect(0, topY, Canvas::WIDTH, canvasH, color::SURFACE);
  for (int gy = topY + 28; gy < drawerY; gy += 48) {
    for (int gx = 28; gx < Canvas::WIDTH; gx += 48) {
      canvas_.setPixel(gx, gy, color::BORDER_MED);
    }
  }

  const int cx = Canvas::WIDTH / 2 + static_cast<int>(graphPanX_);
  const int cy = topY + canvasH / 2 + static_cast<int>(graphPanY_);

  auto nodeScreenPos = [&](const GraphNode& n, int& sx, int& sy) {
    sx = cx + static_cast<int>(n.x * graphZoom_);
    sy = cy + static_cast<int>(n.y * graphZoom_);
  };
  auto findNode = [&](const std::string& id) -> int {
    for (size_t i = 0; i < store_.graphNodes().size(); ++i) {
      if (store_.graphNodes()[i].id == id) return static_cast<int>(i);
    }
    return -1;
  };

  const auto& nodes = store_.graphNodes();
  std::string selId = (selectedNodeIdx_ >= 0 && selectedNodeIdx_ < static_cast<int>(nodes.size()))
                          ? nodes[selectedNodeIdx_].id
                          : "";
  for (const auto& e : store_.graphEdges()) {
    int i1 = findNode(e.fromId);
    int i2 = findNode(e.toId);
    if (i1 < 0 || i2 < 0) continue;
    int x1, y1, x2, y2;
    nodeScreenPos(nodes[i1], x1, y1);
    nodeScreenPos(nodes[i2], x2, y2);
    bool hl = (e.fromId == selId || e.toId == selId);
    canvas_.drawLine(x1, y1, x2, y2, hl ? color::BLACK : color::BORDER_MED, hl ? 3 : 2);
  }

  for (size_t i = 0; i < nodes.size(); ++i) {
    int nx, ny;
    nodeScreenPos(nodes[i], nx, ny);
    bool selected = (static_cast<int>(i) == selectedNodeIdx_);
    int r = static_cast<int>((nodes[i].primary || selected ? 48 : 38) * std::min(1.15f, graphZoom_));

    uint8_t fillC = selected ? color::BORDER_LIGHT : (nodes[i].primary ? color::SURFACE_ALT : color::WHITE);
    canvas_.fillCircle(nx, ny, r, fillC);
    canvas_.drawCircle(nx, ny, r, selected ? color::BLACK : color::INK_BODY, selected ? 4 : 2);
    if (selected) canvas_.drawCircle(nx, ny, r + 6, color::BLACK, 2);

    int labelW = 260;
    int labelY = (nodes[i].y < -150.0f) ? (ny - r - 66) : (ny + r + (selected ? 22 : 14));
    // White pill halo so connecting edges never cut through text
    FontStyle lstyle = selected ? FontStyle::SansBold : FontStyle::SansRegular;
    int pillW = std::min(labelW, fonts_.measureText(nodes[i].title, lstyle, 23) + 22);
    int pillH = fonts_.lineHeight(lstyle, 23) + 10;
    canvas_.fillRoundedRect(nx - pillW / 2, labelY - 2, pillW, pillH, 8, color::SURFACE);
    fonts_.drawWrappedText(canvas_, nx - labelW / 2, labelY, labelW, 64, nodes[i].title,
                           {lstyle, 23, color::BLACK, TextAlign::Center, 0, 2});
    hits_.add("graph:node:" + std::to_string(i), {nx - r - 20, ny - r - 20, 2 * r + 40, 2 * r + 40});
  }

  if (nodes.empty()) {
    fonts_.drawWrappedText(canvas_, 80, topY + canvasH / 2 - 40, Canvas::WIDTH - 160, 120,
                           "Knowledge Graph is empty. Tap '+ Capture' to add a concept.",
                           {FontStyle::SansRegular, 26, color::INK_MUTED, TextAlign::Center, 0, 8});
  }

  ui::drawButton(canvas_, fonts_, hits_, "graph:capture", 28, topY + 20, 224, 72,
                 "+ Capture", false, IconKind::Plus, false, 25, 16);
  if (!nodes.empty() && selectedNodeIdx_ >= 0) {
    ui::drawButton(canvas_, fonts_, hits_, "graph:delete_node", 268, topY + 20, 174, 72,
                   "Delete", false, IconKind::Close, false, 24, 16);
  }

  canvas_.fillRoundedRect(Canvas::WIDTH - 104, topY + 20, 76, 152, 16, color::WHITE);
  canvas_.drawRoundedRect(Canvas::WIDTH - 104, topY + 20, 76, 152, 16, color::INK_BODY, 2);
  canvas_.drawLine(Canvas::WIDTH - 104, topY + 96, Canvas::WIDTH - 28, topY + 96, color::BORDER_LIGHT, 2);
  canvas_.drawIcon(IconKind::Plus, Canvas::WIDTH - 66, topY + 58, 30, color::BLACK);
  canvas_.drawIcon(IconKind::Minus, Canvas::WIDTH - 66, topY + 134, 30, color::BLACK);
  hits_.add("graph:zoom_in", {Canvas::WIDTH - 104, topY + 20, 76, 76});
  hits_.add("graph:zoom_out", {Canvas::WIDTH - 104, topY + 96, 76, 76});

  canvas_.popClip();

  // Collapsible BACKLINK DRAWER with Prev/Next citation paging
  canvas_.fillRect(0, drawerY, Canvas::WIDTH, drawerH, color::WHITE);
  canvas_.drawLine(0, drawerY, Canvas::WIDTH, drawerY, color::BLACK, 2);

  std::vector<GraphCitation> cits;
  if (selectedNodeIdx_ >= 0 && selectedNodeIdx_ < static_cast<int>(nodes.size())) {
    cits = nodes[selectedNodeIdx_].citations;
  }
  std::string drawerTitle = "BACKLINK DRAWER (" + std::to_string(cits.size()) + " citations)";
  fonts_.drawText(canvas_, 32, drawerY + 26, drawerTitle,
                  {FontStyle::SansBold, 26, color::BLACK, TextAlign::Left, 640});
  canvas_.drawIcon(graphDrawerOpen_ ? IconKind::ChevronDown : IconKind::ChevronUp,
                   Canvas::WIDTH - 56, drawerY + 44, 28, color::BLACK);
  hits_.add("graph:toggle_drawer", {0, drawerY, Canvas::WIDTH - 260, 86});

  if (graphDrawerOpen_) {
    if (cits.size() > 2) {
      ui::drawButton(canvas_, fonts_, hits_, "graph:cit_prev", Canvas::WIDTH - 260, drawerY + 14, 92, 56, "<", false, IconKind::Back, false, 24, 12);
      ui::drawButton(canvas_, fonts_, hits_, "graph:cit_next", Canvas::WIDTH - 156, drawerY + 14, 92, 56, ">", false, IconKind::ChevronRight, false, 24, 12);
    }

    int cardW = (Canvas::WIDTH - 88) / 2;
    int cardH = 236;
    int cardY = drawerY + 94;
    size_t startCit = static_cast<size_t>(graphCitPage_ * 2);
    if (startCit >= cits.size()) startCit = 0;

    for (size_t i = 0; i < 2 && (startCit + i) < cits.size(); ++i) {
      const auto& c = cits[startCit + i];
      int cx0 = 32 + static_cast<int>(i) * (cardW + 24);
      canvas_.fillRoundedRect(cx0, cardY, cardW, cardH, 18, color::SURFACE);
      canvas_.drawRoundedRect(cx0, cardY, cardW, cardH, 18, color::BORDER_MED, 2);
      fonts_.drawWrappedText(canvas_, cx0 + 24, cardY + 24, cardW - 48, 136, "•  " + c.label,
                             {FontStyle::SansBold, 25, color::INK_BODY, TextAlign::Left, 0, 8});
      std::string kindTag = (c.kind == "book") ? "Open Book Chapter ↗"
                            : (c.kind == "note") ? "Open Markdown Note ↗"
                                                 : "Open Transcript ↗";
      fonts_.drawText(canvas_, cx0 + 24, cardY + cardH - 48, kindTag,
                      {FontStyle::SansRegular, 22, color::INK_MUTED, TextAlign::Left, cardW - 48});
      hits_.add("graph:cit:" + std::to_string(startCit + i), {cx0, cardY, cardW, cardH});
    }
    if (cits.empty()) {
      fonts_.drawText(canvas_, 36, drawerY + 130, "No citations linked yet. Tap '+ Capture' to add.",
                      {FontStyle::SansRegular, 25, color::INK_MUTED, TextAlign::Left, Canvas::WIDTH - 72});
    }
  }

  ui::drawBottomDock(canvas_, fonts_, hits_, ScreenId::KnowledgeGraph);
}

void App::renderFlashcards(const SystemInfo& sys) {
  const auto& cards = store_.flashcards();
  if (cardIdx_ >= cards.size() && !cards.empty()) cardIdx_ = 0;

  std::string title = "ACTIVE RECALL  •  " +
                      (cards.empty() ? "0 / 0" : std::to_string(cardIdx_ + 1) + " of " + std::to_string(cards.size()));
  ui::drawStatusBar(canvas_, fonts_, hits_, title, sys, true);

  ui::drawButton(canvas_, fonts_, hits_, "fc:new_card", 36, 102, 260, 70, "+ New Card", false, IconKind::Plus, false, 24, 14);
  ui::drawButton(canvas_, fonts_, hits_, "fc:export", 316, 102, 300, 70, "Export Anki TSV", false, IconKind::Folder, false, 24, 14);
  if (!cards.empty()) {
    ui::drawButton(canvas_, fonts_, hits_, "fc:delete", Canvas::WIDTH - 236, 102, 200, 70, "Delete", false, IconKind::Close, false, 24, 14);
  }

  if (cards.empty()) {
    canvas_.fillRoundedRect(36, 192, Canvas::WIDTH - 72, 958, 24, color::WHITE);
    canvas_.drawRoundedRect(36, 192, Canvas::WIDTH - 72, 958, 24, color::BLACK, 2);
    fonts_.drawWrappedText(canvas_, 88, 600, Canvas::WIDTH - 176, 160,
                           "No flashcards yet. Tap '+ New Card' or generate cards from a book.",
                           {FontStyle::SansRegular, 28, color::INK_MUTED, TextAlign::Center, 0, 10});
  } else if (!cards.empty()) {
    const auto& card = cards[cardIdx_];
    int cx = 36;
    int cy = 192;
    int cw = Canvas::WIDTH - 72;
    int ch = 958;

    canvas_.fillRoundedRect(cx + 4, cy + 5, cw, ch, 24, color::BORDER_LIGHT);
    canvas_.fillRoundedRect(cx, cy, cw, ch, 24, color::WHITE);
    canvas_.drawRoundedRect(cx, cy, cw, ch, 24, color::BLACK, 2);

    canvas_.fillRoundedRect(cx + 32, cy + 32, cw - 64, 72, 14, color::SURFACE);
    fonts_.drawText(canvas_, cx + 56, cy + 50, card.topic,
                    {FontStyle::SansBold, 26, color::BLACK, TextAlign::Left, cw - 112});

    auto qr = fonts_.drawWrappedText(canvas_, cx + 40, cy + 138, cw - 80, 320, card.question,
                                     {FontStyle::SerifRegular, 38, color::BLACK, TextAlign::Left, 0, 14});
    int ansY = std::max(cy + 400, qr.endY + 34);
    int ansH = (cy + ch - 36) - ansY;

    if (cardAnswerVisible_) {
      canvas_.fillRoundedRect(cx + 32, ansY, cw - 64, ansH, 18, color::SURFACE);
      canvas_.drawRoundedRect(cx + 32, ansY, cw - 64, ansH, 18, color::INK_BODY, 2);
      fonts_.drawText(canvas_, cx + 56, ansY + 26, "✦ AI SYNTHESIS ANSWER:",
                      {FontStyle::SansBold, 27, color::BLACK, TextAlign::Left, cw - 112});
      auto ar = fonts_.drawWrappedText(canvas_, cx + 56, ansY + 78, cw - 112, ansH - 180, card.answer,
                                       {FontStyle::SansRegular, 32, color::INK_BODY, TextAlign::Left, 0, 12});
      int ctxY = std::max(ansY + ansH - 104, ar.endY + 22);
      fonts_.drawWrappedText(canvas_, cx + 56, ctxY, cw - 112, 92, "Context: " + card.context,
                             {FontStyle::SansItalic, 24, color::INK_MUTED, TextAlign::Left, 0, 8});
      hits_.add("fc:toggle_answer", {cx + 32, ansY, cw - 64, ansH});
    } else {
      ui::drawButton(canvas_, fonts_, hits_, "fc:toggle_answer", cx + 32, ansY + 36, cw - 64, 108,
                     "✦ Tap to Reveal AI Synthesis Answer", false, IconKind::Sparkle, false, 28, 18);
    }
  }

  int rateY = 1178;
  int gap = 16;
  int bw = (Canvas::WIDTH - 72 - 3 * gap) / 4;
  ui::drawButton(canvas_, fonts_, hits_, "fc:rate:0", 36, rateY, bw, 100, "Again (1m)", false, IconKind::Sparkle, false, 24, 16);
  ui::drawButton(canvas_, fonts_, hits_, "fc:rate:1", 36 + (bw + gap), rateY, bw, 100, "Hard (10m)", false, IconKind::Sparkle, false, 24, 16);
  ui::drawButton(canvas_, fonts_, hits_, "fc:rate:2", 36 + 2 * (bw + gap), rateY, bw, 100, "Good (+2d)", true, IconKind::Sparkle, false, 24, 16);
  ui::drawButton(canvas_, fonts_, hits_, "fc:rate:3", 36 + 3 * (bw + gap), rateY, bw, 100, "Easy (+4d)", false, IconKind::Sparkle, false, 24, 16);

  ui::drawBottomDock(canvas_, fonts_, hits_, ScreenId::Flashcards);
}

void App::renderDaemonConsole(const SystemInfo& sys) {
  ui::drawStatusBar(canvas_, fonts_, hits_, "CLARA AIOS  •  Controls", sys, false);

  const int cardX = 32;
  const int cardW = Canvas::WIDTH - 64;

  // 1. AI AGENT & LLM STATUS
  canvas_.fillRoundedRect(cardX, 102, cardW, 248, 20, color::WHITE);
  canvas_.drawRoundedRect(cardX, 102, cardW, 248, 20, color::BLACK, 2);
  fonts_.drawText(canvas_, cardX + 28, 122, "✦ AI AGENT & LLM STATUS: ACTIVE",
                  {FontStyle::SansBold, 27, color::BLACK, TextAlign::Left, cardW - 56});

  std::string modelStr = (store_.config().aiMode == "gemini")
                             ? ("Model: " + store_.config().geminiModel + " (Cloud)")
                             : "Model: Local RAG (Offline)";
  canvas_.fillRoundedRect(cardX + 24, 174, cardW - 48, 66, 14, color::SURFACE);
  fonts_.drawText(canvas_, cardX + 44, 190, modelStr,
                  {FontStyle::SansBold, 26, color::INK_BODY, TextAlign::Left, cardW - 250});
  fonts_.drawText(canvas_, cardX + cardW - 86, 190, "Switch",
                  {FontStyle::SansBold, 25, color::BLACK, TextAlign::Right, 0});
  canvas_.drawIcon(IconKind::Refresh, cardX + cardW - 56, 207, 24, color::BLACK);
  hits_.add("daemon:cycle_model", {cardX + 24, 174, cardW - 48, 66});

  float ramRatio = std::clamp(static_cast<float>(sys.ramUsedMb) / std::max(1, sys.ramTotalMb), 0.0f, 1.0f);
  std::string ramStr = "RAM: " + std::to_string(sys.ramUsedMb) + " / " + std::to_string(sys.ramTotalMb) + " MB";
  fonts_.drawText(canvas_, cardX + 28, 258, ramStr,
                  {FontStyle::SansRegular, 24, color::INK_MUTED, TextAlign::Left, cardW - 56});
  canvas_.fillRoundedRect(cardX + 28, 302, cardW - 56, 24, 12, color::SURFACE_ALT);
  canvas_.fillRoundedRect(cardX + 28, 302, std::max(28, static_cast<int>((cardW - 56) * ramRatio)), 24, 12, color::INK_BODY);

  // 2. DAEMON SERVICES & GAUGES
  canvas_.fillRoundedRect(cardX, 368, cardW, 256, 20, color::WHITE);
  canvas_.drawRoundedRect(cardX, 368, cardW, 256, 20, color::BLACK, 2);
  fonts_.drawText(canvas_, cardX + 28, 388, "DAEMON SERVICES & GAUGES",
                  {FontStyle::SansBold, 26, color::BLACK, TextAlign::Left, cardW - 56});

  int subW = (cardW - 84) / 3;
  int subY = 436;
  int subH = 168;
  char storBuf[64];
  std::snprintf(storBuf, sizeof(storBuf), "%.1f / %.0f GB", sys.storageUsedGb, sys.storageTotalGb);

  canvas_.fillRoundedRect(cardX + 24, subY, subW, subH, 16, color::SURFACE);
  canvas_.drawIcon(IconKind::Folder, cardX + 52, subY + 38, 32, color::BLACK);
  fonts_.drawText(canvas_, cardX + 80, subY + 22, "Storage", {FontStyle::SansBold, 25, color::BLACK, TextAlign::Left, 0});
  fonts_.drawText(canvas_, cardX + 40, subY + 74, storBuf, {FontStyle::SansRegular, 25, color::INK_BODY, TextAlign::Left, subW - 50});
  fonts_.drawText(canvas_, cardX + 40, subY + 118,
                  "Notes: " + std::to_string(store_.notes().size()) + " • Cards: " + std::to_string(store_.flashcards().size()),
                  {FontStyle::SansRegular, 21, color::INK_MUTED, TextAlign::Left, subW - 50});

  int c2x = cardX + 24 + subW + 18;
  canvas_.fillRoundedRect(c2x, subY, subW, subH, 16, color::SURFACE);
  canvas_.drawIcon(IconKind::Refresh, c2x + 30, subY + 38, 30, color::BLACK);
  fonts_.drawText(canvas_, c2x + 56, subY + 22, "Sync Queue", {FontStyle::SansBold, 25, color::BLACK, TextAlign::Left, 0});
  fonts_.drawText(canvas_, c2x + 20, subY + 74,
                  std::to_string(store_.pendingSyncCount()) + " pending",
                  {FontStyle::SansRegular, 25, color::INK_BODY, TextAlign::Left, subW - 32});
  fonts_.drawText(canvas_, c2x + 20, subY + 118, "Tap to sync Vault",
                  {FontStyle::SansBold, 22, color::INK_MUTED, TextAlign::Left, subW - 32});
  hits_.add("daemon:sync", {c2x, subY, subW, subH});

  int c3x = c2x + subW + 18;
  canvas_.fillRoundedRect(c3x, subY, subW, subH, 16, color::SURFACE);
  canvas_.drawIcon(IconKind::Battery, c3x + 30, subY + 38, 32, color::BLACK);
  fonts_.drawText(canvas_, c3x + 58, subY + 22, "Battery", {FontStyle::SansBold, 25, color::BLACK, TextAlign::Left, 0});
  fonts_.drawText(canvas_, c3x + 20, subY + 74, std::to_string(sys.batteryPct) + "% Left",
                  {FontStyle::SansRegular, 25, color::INK_BODY, TextAlign::Left, subW - 32});
  fonts_.drawText(canvas_, c3x + 20, subY + 118,
                  store_.config().ecoEinkThrottle ? "Eco E-Ink: ON" : "Eco E-Ink: OFF",
                  {FontStyle::SansRegular, 22, color::INK_MUTED, TextAlign::Left, subW - 32});
  hits_.add("daemon:eco", {c3x, subY, subW, subH});

  // 3. PLUGIN TOGGLES & SETTINGS
  canvas_.fillRoundedRect(cardX, 642, cardW, 520, 20, color::WHITE);
  canvas_.drawRoundedRect(cardX, 642, cardW, 520, 20, color::BLACK, 2);
  fonts_.drawText(canvas_, cardX + 28, 666, "PLUGIN TOGGLES & SETTINGS",
                  {FontStyle::SansBold, 26, color::BLACK, TextAlign::Left, cardW - 56});

  int colW = (cardW - 84) / 2;
  ui::drawCheckbox(canvas_, fonts_, hits_, "daemon:chk_rag", cardX + 28, 720, colW, 82,
                   "Local RAG Indexer", store_.config().localRagEnabled);
  ui::drawCheckbox(canvas_, fonts_, hits_, "daemon:chk_audio", cardX + 56 + colW, 720, colW, 82,
                   "Audio Transcriber", store_.config().audioTranscriber);
  ui::drawCheckbox(canvas_, fonts_, hits_, "daemon:chk_ctx", cardX + 28, 814, colW, 82,
                   "Book AI Context", store_.config().autoContextualizer);
  ui::drawCheckbox(canvas_, fonts_, hits_, "daemon:chk_cloud", cardX + 56 + colW, 814, colW, 82,
                   "Cloud Gemini Sync", store_.config().cloudSyncEnabled);

  canvas_.drawLine(cardX + 28, 922, cardX + cardW - 28, 922, color::BORDER_LIGHT, 2);

  char tempBuf[32];
  std::snprintf(tempBuf, sizeof(tempBuf), "%.1f", store_.config().temperature);
  ui::drawSlider(canvas_, fonts_, hits_, "daemon:temp", cardX + 32, 954, colW - 12,
                 "Temperature", tempBuf, store_.config().temperature);

  float ctxNorm = 0.66f;
  if (store_.config().contextWindow <= 1024) ctxNorm = 0.0f;
  else if (store_.config().contextWindow <= 2048) ctxNorm = 0.33f;
  else if (store_.config().contextWindow <= 4096) ctxNorm = 0.66f;
  else ctxNorm = 1.0f;
  ui::drawSlider(canvas_, fonts_, hits_, "daemon:ctx", cardX + 56 + colW, 954, colW - 12,
                 "Context Window", std::to_string(store_.config().contextWindow), ctxNorm);

  int btnY = 1188;
  int bw = (cardW - 36) / 3;
  ui::drawButton(canvas_, fonts_, hits_, "daemon:refresh", cardX, btnY, bw, 92,
                 "Refresh Agent", false, IconKind::Refresh, true, 24, 16);
  ui::drawButton(canvas_, fonts_, hits_, "daemon:logs", cardX + bw + 18, btnY, bw, 92,
                 "Log Console", false, IconKind::Log, true, 24, 16);
  ui::drawButton(canvas_, fonts_, hits_, "daemon:adv", cardX + 2 * (bw + 18), btnY, bw, 92,
                 "Advanced Setup", false, IconKind::Gear, true, 24, 16);

  ui::drawBottomDock(canvas_, fonts_, hits_, ScreenId::DaemonConsole);
}

}  // namespace clara
