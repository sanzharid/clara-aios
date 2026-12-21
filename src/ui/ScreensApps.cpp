#include "App.h"
#include "ui/UiChrome.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

namespace clara {

std::vector<const BookEntry*> App::libraryListing() const {
  std::vector<const BookEntry*> out;
  for (const auto& b : library_.books()) {
    if (b.hidden != (libraryShelf_ == 3)) continue;
    if (!b.hidden && static_cast<int>(b.shelf()) != libraryShelf_) continue;
    if (libraryShelf_ != 2 && libraryStatus_ != 0 && b.isRead() != (libraryStatus_ == 2)) continue;
    out.push_back(&b);
  }
  // Last opened first, then what was started before that was kept track of, then the rest.
  std::stable_sort(out.begin(), out.end(), [](const BookEntry* a, const BookEntry* b) {
    if (a->openOrder != b->openOrder) return a->openOrder > b->openOrder;
    return (a->progressPct > 0.0f) > (b->progressPct > 0.0f);
  });
  return out;
}

namespace {
constexpr int kLibraryPerPage = 4;
}

// Makes one missing cover at a time, so taps are still handled in between, and draws the
// page again once all of them are there.
void App::makeNextCover() {
  if (screen_ != ScreenId::Library || overlay_ != OverlayId::None || needsRedraw_ || asyncBusy_.load()) return;
  const std::vector<const BookEntry*> listing = libraryListing();
  const size_t from = static_cast<size_t>(std::max(0, libraryPage_) * kLibraryPerPage);
  for (size_t i = from; i < std::min(listing.size(), from + kLibraryPerPage); ++i) {
    BookEntry* b = library_.findById(listing[i]->id);
    if (!b || library_.cover(*b)) continue;
    library_.makeCover(*b);
    coversChanged_ = true;
    return;
  }
  if (coversChanged_) {
    coversChanged_ = false;
    triggerRedraw(RefreshHint::GrayPartial);
  }
}

void App::renderLibrary(const SystemInfo& sys) {
  ui::drawStatusBar(canvas_, fonts_, hits_, "Library & Manga", sys, true);

  struct Tab {
    const char* label;
    int w;
  };
  auto drawTabs = [&](const std::string& idPrefix, const std::vector<Tab>& tabs, int y, int h, int selected) {
    int x = 32;
    for (size_t i = 0; i < tabs.size(); ++i) {
      ui::drawButton(canvas_, fonts_, hits_, idPrefix + std::to_string(i), x, y, tabs[i].w, h, tabs[i].label,
                     static_cast<int>(i) == selected, IconKind::Book, false, 24, 14);
      x += tabs[i].w + 14;
    }
  };
  drawTabs("lib:shelf:", {{"Books", 168}, {"Manga", 176}, {"Files", 156}, {"Hidden", 184}}, 102, 68, libraryShelf_);
  ui::drawButton(canvas_, fonts_, hits_, "lib:rescan", Canvas::WIDTH - 246, 102, 214, 68, "Rescan", false, IconKind::Refresh, true, 24, 14);

  const bool filesShelf = libraryShelf_ == 2;
  if (filesShelf) {
    fonts_.drawText(canvas_, 36, 194, "Text, web and picture files. Hold one to move it to Books.",
                    {FontStyle::SansRegular, 23, color::INK_MUTED, TextAlign::Left, Canvas::WIDTH - 72});
  } else {
    drawTabs("lib:status:", {{"All", 116}, {"Unread", 168}, {"Read", 136}}, 184, 62, libraryStatus_);
    fonts_.drawText(canvas_, 508, 198, "Hold a book for more options",
                    {FontStyle::SansRegular, 22, color::INK_MUTED, TextAlign::Left, Canvas::WIDTH - 540});
  }

  const std::vector<const BookEntry*> listing = libraryListing();
  const int perPage = kLibraryPerPage;
  const int totalPages = std::max(1, static_cast<int>((listing.size() + perPage - 1) / perPage));
  libraryPage_ = std::clamp(libraryPage_, 0, totalPages - 1);

  if (listing.empty()) {
    static constexpr const char* kEmpty[4] = {"No books here yet. Add some with Wi-Fi Transfer.", "No manga or comics here yet.",
                                              "No loose files found.", "Nothing is hidden. Hold a book and choose Hide."};
    const std::string msg = libraryShelf_ != 2 && libraryStatus_ != 0
                                ? (libraryStatus_ == 1 ? "Nothing unread here." : "Nothing marked as read here.")
                                : kEmpty[std::clamp(libraryShelf_, 0, 3)];
    fonts_.drawText(canvas_, 60, 620, msg,
                    {FontStyle::SansRegular, 27, color::INK_MUTED, TextAlign::Center, Canvas::WIDTH - 120});
  }

  const int cardH = 218;
  int y = 262;
  for (int i = 0; i < perPage; ++i) {
    size_t idx = static_cast<size_t>(libraryPage_ * perPage + i);
    if (idx >= listing.size()) break;
    BookEntry* entry = library_.findById(listing[idx]->id);
    if (!entry) continue;
    const BookCover* cover = library_.cover(*entry);
    const BookEntry& b = *entry;

    canvas_.fillRoundedRect(32, y, Canvas::WIDTH - 64, cardH, 20, color::WHITE);
    canvas_.drawRoundedRect(32, y, Canvas::WIDTH - 64, cardH, 20, color::BLACK, 2);
    hits_.add("lib:open:" + b.id, {32, y, Canvas::WIDTH - 64, cardH});

    if (cover && !cover->gray.empty()) {
      const int cx = 50 + (BookLibrary::kCoverW - cover->w) / 2, cy = y + (cardH - cover->h) / 2;
      canvas_.drawGrayscaleImage(cover->gray.data(), cover->w, cover->h, {cx, cy, cover->w, cover->h}, false);
      canvas_.drawRect(cx - 1, cy - 1, cover->w + 2, cover->h + 2, color::BORDER_MED, 1);
    } else {
      canvas_.fillRoundedRect(56, y + 22, 112, 174, 12, color::SURFACE);
      canvas_.drawRoundedRect(56, y + 22, 112, 174, 12, color::BORDER_MED, 2);
      canvas_.drawIcon(b.isImageBook ? IconKind::Image : IconKind::Book, 112, y + 92, 52, color::BLACK);
      fonts_.drawText(canvas_, 62, y + 154, b.format == "CBZ" && b.fileShelf == BookShelf::Files ? "ZIP" : b.format,
                      {FontStyle::SansBold, 20, color::INK_MUTED, TextAlign::Center, 100});
    }

    fonts_.drawText(canvas_, 194, y + 22, b.title,
                    {FontStyle::SerifBold, 32, color::BLACK, TextAlign::Left, Canvas::WIDTH - 260});
    fonts_.drawText(canvas_, 194, y + 72, b.author,
                    {FontStyle::SansRegular, 25, color::INK_MUTED, TextAlign::Left, Canvas::WIDTH - 260});

    const int barW = 330;
    const int pct = std::clamp(static_cast<int>(b.progressPct), 0, 100);
    canvas_.fillRoundedRect(194, y + 134, barW, 16, 8, color::SURFACE_ALT);
    canvas_.fillRoundedRect(194, y + 134, std::max(16, (barW * pct) / 100), 16, 8, color::BLACK);
    fonts_.drawText(canvas_, 194, y + 160, b.isRead() ? "Read" : "Progress: " + std::to_string(pct) + "%",
                    {b.isRead() ? FontStyle::SansBold : FontStyle::SansRegular, 22,
                     b.isRead() ? color::BLACK : color::INK_MUTED, TextAlign::Left, barW});

    if (b.shelf() != BookShelf::Files) {
      ui::drawButton(canvas_, fonts_, hits_, "lib:read:" + b.id, 548, y + 124, 258, 74,
                     b.isRead() ? "Mark unread" : "Mark read", false, IconKind::Check, false, 24, 16);
    }
    ui::drawButton(canvas_, fonts_, hits_, "lib:open:" + b.id, Canvas::WIDTH - 252, y + 124, 192, 74,
                   "Open", b.id == activeBookId_, IconKind::Book, false, 25, 16);
    y += cardH + 16;
  }

  if (totalPages > 1) {
    ui::drawButton(canvas_, fonts_, hits_, "lib:prev", 32, 1206, 200, 76, "< Prev", false, IconKind::Back, false, 24, 14);
    fonts_.drawText(canvas_, Canvas::WIDTH / 2, 1228,
                    "Page " + std::to_string(libraryPage_ + 1) + " / " + std::to_string(totalPages),
                    {FontStyle::SansBold, 25, color::BLACK, TextAlign::Center, 0});
    ui::drawButton(canvas_, fonts_, hits_, "lib:next", Canvas::WIDTH - 232, 1206, 200, 76, "Next >", false, IconKind::ChevronRight, false, 24, 14);
  }

  drawDock(ScreenId::Library);
}

void App::renderCopilot(const SystemInfo& sys) {
  ui::drawStatusBar(canvas_, fonts_, hits_, "AI Copilot  •  RAG & Chat", sys, true);

  ui::drawButton(canvas_, fonts_, hits_, "cop:quick:0", 32, 102, 322, 68, "Summarize Ch. 7", false, IconKind::Sparkle, false, 22, 14);
  ui::drawButton(canvas_, fonts_, hits_, "cop:quick:1", 372, 102, 344, 68, "Link Architecture", false, IconKind::Graph, false, 22, 14);
  ui::drawButton(canvas_, fonts_, hits_, "cop:quick:2", 734, 102, 306, 68, "Recall Quiz", false, IconKind::Brain, false, 22, 14);

  int y = 192;
  int maxY = 1170;
  const auto& msgs = store_.chatMessages();
  if (copilotScroll_ >= static_cast<int>(msgs.size())) {
    copilotScroll_ = std::max(0, static_cast<int>(msgs.size()) - 2);
  }
  size_t startIdx = static_cast<size_t>(std::max(0, copilotScroll_));

  for (size_t i = startIdx; i < msgs.size(); ++i) {
    const auto& m = msgs[i];
    int bubbleX = m.fromUser ? 140 : 32;
    int bubbleW = Canvas::WIDTH - 172;
    auto wr = fonts_.drawWrappedText(canvas_, bubbleX + 26, y + 22, bubbleW - 52, 460, m.text,
                                     {FontStyle::SansRegular, 28, color::BLACK, TextAlign::Left, 0, 10}, true);
    int bh = std::max(100, (wr.endY - (y + 22)) + (m.citation.empty() ? 46 : 84));
    if (y + bh > maxY) break;

    canvas_.fillRoundedRect(bubbleX, y, bubbleW, bh, 20, m.fromUser ? color::SURFACE_ALT : color::WHITE);
    canvas_.drawRoundedRect(bubbleX, y, bubbleW, bh, 20, m.fromUser ? color::INK_BODY : color::BLACK, 2);
    fonts_.drawWrappedText(canvas_, bubbleX + 26, y + 22, bubbleW - 52, bh - 46, m.text,
                           {FontStyle::SansRegular, 28, color::BLACK, TextAlign::Left, 0, 10});
    if (!m.citation.empty()) {
      fonts_.drawText(canvas_, bubbleX + 26, y + bh - 44, m.citation,
                      {FontStyle::SansItalic, 21, color::INK_MUTED, TextAlign::Left, bubbleW - 52});
    }
    y += bh + 22;
  }

  int btnY = 1192;
  ui::drawButton(canvas_, fonts_, hits_, "cop:prev", 32, btnY, 110, 90, "<", false, IconKind::Back, false, 26, 16);
  ui::drawButton(canvas_, fonts_, hits_, "cop:next", 154, btnY, 110, 90, ">", false, IconKind::ChevronRight, false, 26, 16);
  ui::drawButton(canvas_, fonts_, hits_, "cop:ask", 280, btnY, 480, 90,
                 "✦ Ask Clara Copilot...", true, IconKind::Sparkle, false, 26, 18);
  ui::drawButton(canvas_, fonts_, hits_, "cop:save_last", 776, btnY, 264, 90,
                 "Save Note", false, IconKind::Notebook, false, 24, 18);

  drawDock(ScreenId::Copilot);
}

void App::renderNotebook(const SystemInfo& sys) {
  ui::drawStatusBar(canvas_, fonts_, hits_, "Notebook  •  Markdown", sys, true);

  ui::drawButton(canvas_, fonts_, hits_, "note:new", 32, 102, 196, 70, "+ New", true, IconKind::Plus, false, 23, 14);
  ui::drawButton(canvas_, fonts_, hits_, "note:append", 242, 102, 204, 70, "Append", false, IconKind::Annotate, false, 23, 14);
  if (!store_.notes().empty()) {
    ui::drawButton(canvas_, fonts_, hits_, "note:delete", 460, 102, 196, 70, "Delete", false, IconKind::Close, false, 23, 14);
  }
  ui::drawButton(canvas_, fonts_, hits_, "note:up", Canvas::WIDTH - 246, 102, 98, 70, "Up", false, IconKind::ChevronUp, false, 22, 14);
  ui::drawButton(canvas_, fonts_, hits_, "note:down", Canvas::WIDTH - 134, 102, 102, 70, "Dn", false, IconKind::ChevronDown, false, 22, 14);

  int listX = 32;
  int listW = 340;
  int viewX = 392;
  int viewW = Canvas::WIDTH - viewX - 32;
  int bodyY = 192;
  int bodyH = 1094;

  canvas_.fillRoundedRect(listX, bodyY, listW, bodyH, 18, color::SURFACE);
  canvas_.drawRoundedRect(listX, bodyY, listW, bodyH, 18, color::BORDER_MED, 2);

  int ny = bodyY + 16;
  for (const auto& n : store_.notes()) {
    bool sel = (n.id == activeNoteId_);
    if (ny + 110 > bodyY + bodyH) break;
    canvas_.fillRoundedRect(listX + 12, ny, listW - 24, 98, 14, sel ? color::BLACK : color::WHITE);
    canvas_.drawRoundedRect(listX + 12, ny, listW - 24, 98, 14, color::BORDER_MED, 1);
    fonts_.drawText(canvas_, listX + 26, ny + 18, n.title,
                    {FontStyle::SansBold, 24, sel ? color::WHITE : color::BLACK, TextAlign::Left, listW - 52});
    fonts_.drawText(canvas_, listX + 26, ny + 56, n.updatedDate + " • " + std::to_string(n.wikiLinks.size()) + " links",
                    {FontStyle::SansRegular, 20, sel ? color::SURFACE_ALT : color::INK_MUTED, TextAlign::Left, listW - 52});
    hits_.add("note:sel:" + n.id, {listX + 12, ny, listW - 24, 98});
    ny += 110;
  }

  canvas_.fillRoundedRect(viewX, bodyY, viewW, bodyH, 18, color::WHITE);
  canvas_.drawRoundedRect(viewX, bodyY, viewW, bodyH, 18, color::BLACK, 2);
  if (NoteItem* n = store_.findNoteById(activeNoteId_)) {
    fonts_.drawText(canvas_, viewX + 28, bodyY + 26, n->title,
                    {FontStyle::SerifBold, 34, color::BLACK, TextAlign::Left, viewW - 56});
    canvas_.drawLine(viewX + 28, bodyY + 80, viewX + viewW - 28, bodyY + 80, color::BORDER_LIGHT, 2);

    auto lines = fonts_.wrapLines(n->body, FontStyle::SansRegular, 27, viewW - 56);
    int step = fonts_.lineHeight(FontStyle::SansRegular, 27) + 10;
    int maxLines = std::max(4, (bodyH - 240) / step);
    if (noteScroll_ > std::max(0, static_cast<int>(lines.size()) - maxLines)) {
      noteScroll_ = std::max(0, static_cast<int>(lines.size()) - maxLines);
    }
    int ty = bodyY + 102;
    for (int i = noteScroll_; i < static_cast<int>(lines.size()) && (ty + step) < bodyY + bodyH - 135; ++i) {
      if (!lines[i].empty()) {
        fonts_.drawText(canvas_, viewX + 28, ty, lines[i],
                        {FontStyle::SansRegular, 27, color::INK_BODY, TextAlign::Left, 0});
      }
      ty += step;
    }

    if (!n->wikiLinks.empty()) {
      fonts_.drawText(canvas_, viewX + 28, bodyY + bodyH - 128, "WikiLinks (tap to jump to Graph):",
                      {FontStyle::SansBold, 22, color::INK_MUTED, TextAlign::Left, viewW - 56});
      int lx = viewX + 28;
      for (size_t i = 0; i < std::min<size_t>(2, n->wikiLinks.size()); ++i) {
        int bw = std::min(310, fonts_.measureText("[[" + n->wikiLinks[i] + "]]", FontStyle::SansBold, 21) + 34);
        if (lx + bw > viewX + viewW - 24) break;
        ui::drawButton(canvas_, fonts_, hits_, "note:link:" + n->wikiLinks[i], lx, bodyY + bodyH - 88, bw, 66,
                       "[[" + n->wikiLinks[i] + "]]", false, IconKind::Graph, false, 21, 14);
        lx += bw + 14;
      }
    }
  } else {
    fonts_.drawWrappedText(canvas_, viewX + 36, bodyY + 320, viewW - 72, 160,
                           "No Markdown notes yet. Tap '+ New' above to create one.",
                           {FontStyle::SansRegular, 26, color::INK_MUTED, TextAlign::Center, 0, 10});
  }

  drawDock(ScreenId::Notebook);
}

void App::renderAudioPods(const SystemInfo& sys) {
  ui::drawStatusBar(canvas_, fonts_, hits_, "Audio & Pods  •  Transcripts", sys, true);

  const auto& trs = store_.transcripts();
  int y = 102;
  for (size_t i = 0; i < std::min<size_t>(2, trs.size()); ++i) {
    bool sel = (i == activeTranscriptIdx_);
    canvas_.fillRoundedRect(32, y, Canvas::WIDTH - 64, 82, 16, sel ? color::BLACK : color::SURFACE);
    fonts_.drawText(canvas_, 56, y + 24, trs[i].title,
                    {FontStyle::SansBold, 25, sel ? color::WHITE : color::BLACK, TextAlign::Left, Canvas::WIDTH - 160});
    hits_.add("audio:sel:" + std::to_string(i), {32, y, Canvas::WIDTH - 64, 82});
    y += 96;
  }

  int boxH = 1170 - y;
  canvas_.fillRoundedRect(32, y + 6, Canvas::WIDTH - 64, boxH, 20, color::WHITE);
  canvas_.drawRoundedRect(32, y + 6, Canvas::WIDTH - 64, boxH, 20, color::BLACK, 2);
  if (activeTranscriptIdx_ < trs.size()) {
    auto lines = fonts_.wrapLines(trs[activeTranscriptIdx_].body, FontStyle::SansRegular, 28, Canvas::WIDTH - 120);
    int step = fonts_.lineHeight(FontStyle::SansRegular, 28) + 10;
    int maxLines = std::max(4, (boxH - 60) / step);
    if (transcriptScroll_ > std::max(0, static_cast<int>(lines.size()) - maxLines)) {
      transcriptScroll_ = std::max(0, static_cast<int>(lines.size()) - maxLines);
    }
    int ty = y + 32;
    for (int i = transcriptScroll_; i < static_cast<int>(lines.size()) && (ty + step) < y + boxH - 20; ++i) {
      if (!lines[i].empty()) {
        fonts_.drawText(canvas_, 58, ty, lines[i],
                        {FontStyle::SansRegular, 28, color::INK_BODY, TextAlign::Left, 0});
      }
      ty += step;
    }
  } else {
    fonts_.drawWrappedText(canvas_, 64, y + 180, Canvas::WIDTH - 128, 220,
#ifdef CLARA_KINDLE
                           "No transcripts found.\nPlace .md/.txt/.srt files in Kindle\\Transcripts\\ or ClaraVault\\transcripts\\.",
#else
                           "No transcripts found.\nPlace .md/.txt/.srt files in Kobo\\Transcripts\\ or ClaraVault\\transcripts\\.",
#endif
                           {FontStyle::SansRegular, 26, color::INK_MUTED, TextAlign::Center, 0, 10});
  }

  int btnY = 1192;
  ui::drawButton(canvas_, fonts_, hits_, "audio:up", 32, btnY, 88, 90, "Up", false, IconKind::ChevronUp, false, 22, 16);
  ui::drawButton(canvas_, fonts_, hits_, "audio:down", 130, btnY, 88, 90, "Dn", false, IconKind::ChevronDown, false, 22, 16);
  ui::drawButton(canvas_, fonts_, hits_, "audio:summarize", 230, btnY, 280, 90,
                 "✦ Summarize", true, IconKind::Sparkle, false, 23, 16);
  ui::drawButton(canvas_, fonts_, hits_, "audio:cards", 522, btnY, 280, 90,
                 "✦ Make Cards", false, IconKind::Brain, false, 23, 16);
  if (!trs.empty()) {
    ui::drawButton(canvas_, fonts_, hits_, "audio:delete", 814, btnY, 226, 90,
                   "Delete", false, IconKind::Close, false, 23, 16);
  }

  drawDock(ScreenId::AudioPods);
}

void App::renderFileWorkspace(const SystemInfo& sys) {
  ui::drawStatusBar(canvas_, fonts_, hits_, "File Workspace  •  Storage", sys, true);

  ui::drawButton(canvas_, fonts_, hits_, "file:up", 32, 102, 180, 70, "Up Dir", false, IconKind::Back, false, 24, 14);
  fonts_.drawText(canvas_, 232, 120, currentDir_,
                  {FontStyle::SansRegular, 23, color::INK_MUTED, TextAlign::Left, Canvas::WIDTH - 264});

  bool allowDeleteInDir = (currentDir_.find(".kobo") == std::string::npos &&
                           currentDir_.find(".adds") == std::string::npos &&
                           currentDir_.find("extensions") == std::string::npos &&
                           currentDir_.find("koreader") == std::string::npos &&
                           currentDir_.find("system") == std::string::npos &&
                           currentDir_.find("mrpackages") == std::string::npos &&
                           currentDir_.find("clara") == std::string::npos);
  int y = 192;
  for (size_t i = static_cast<size_t>(fileScroll_); i < dirEntries_.size(); ++i) {
    if (y + 98 > 1185) break;
    bool isD = dirIsDir_[i];
    bool canDel = (!isD && allowDeleteInDir && dirEntries_[i] != "gemini_api_key.txt");
    canvas_.fillRoundedRect(32, y, Canvas::WIDTH - 64, 88, 16, color::WHITE);
    canvas_.drawRoundedRect(32, y, Canvas::WIDTH - 64, 88, 16, color::BORDER_MED, 2);
    canvas_.drawIcon(isD ? IconKind::Folder : IconKind::Notebook, 80, y + 44, 36, color::BLACK);
    fonts_.drawText(canvas_, 122, y + 27, dirEntries_[i] + (isD ? "/" : ""),
                    {isD ? FontStyle::SansBold : FontStyle::SansRegular, 27, color::BLACK, TextAlign::Left,
                     canDel ? (Canvas::WIDTH - 340) : (Canvas::WIDTH - 176)});
    hits_.add("file:open:" + std::to_string(i), {32, y, Canvas::WIDTH - 64, 88});
    if (canDel) {
      ui::drawButton(canvas_, fonts_, hits_, "file:del:" + std::to_string(i), Canvas::WIDTH - 196, y + 12, 148, 64,
                     "Delete", false, IconKind::Close, false, 22, 12);
    }
    y += 102;
  }

  if (dirEntries_.size() > 9) {
    ui::drawButton(canvas_, fonts_, hits_, "file:prev", 32, 1204, 210, 76, "< Prev", false, IconKind::Back, false, 24, 14);
    ui::drawButton(canvas_, fonts_, hits_, "file:next", Canvas::WIDTH - 242, 1204, 210, 76, "Next >", false, IconKind::ChevronRight, false, 24, 14);
  }

  drawDock(ScreenId::FileWorkspace);
}

void App::renderAdvancedSettings(const SystemInfo& sys) {
  ui::drawStatusBar(canvas_, fonts_, hits_, "Advanced Settings", sys, true);

  int tabW = (Canvas::WIDTH - 84) / 2;
  ui::drawButton(canvas_, fonts_, hits_, "adv:tab:0", 32, 100, tabW, 68, "Display & Data", advTab_ == 0, IconKind::Book, false, 24, 14);
  ui::drawButton(canvas_, fonts_, hits_, "adv:tab:1", 32 + tabW + 20, 100, tabW, 68, "Hardware & AI", advTab_ == 1, IconKind::Gear, false, 24, 14);

  int y = 182;
  auto drawSettingCard = [&](const std::string& id, const std::string& title, const std::string& val,
                             const std::string& btnLbl = "Change", bool filledBtn = false) {
    canvas_.fillRoundedRect(32, y, Canvas::WIDTH - 64, 124, 18, color::WHITE);
    canvas_.drawRoundedRect(32, y, Canvas::WIDTH - 64, 124, 18, color::BLACK, 2);
    fonts_.drawText(canvas_, 56, y + 18, title, {FontStyle::SansBold, 27, color::BLACK, TextAlign::Left, 650});
    fonts_.drawText(canvas_, 56, y + 66, val, {FontStyle::SansRegular, 22, color::INK_MUTED, TextAlign::Left, 650});
    ui::drawButton(canvas_, fonts_, hits_, id, Canvas::WIDTH - 276, y + 24, 220, 76,
                   btnLbl, filledBtn, IconKind::Gear, false, 23, 14);
    y += 138;
  };

  if (advTab_ == 0) {
    drawSettingCard("adv:ui_scale", "UI Text Size",
                    "Current: " + std::to_string(store_.config().uiFontScalePct) + "% (100% - 145%)", "Bigger");
    drawSettingCard("adv:ui_font", "UI Font Family",
#ifdef CLARA_KINDLE
                    "Current: " + store_.config().uiFontFamily + " (+ Kindle /fonts)", "Cycle");
#else
                    "Current: " + store_.config().uiFontFamily + " (+ Kobo /fonts)", "Cycle");
#endif
    drawSettingCard("adv:reader_font", "Book Reading Font",
                    "Current: " + store_.config().readerFontFamily, "Cycle");
    drawSettingCard("adv:ai_ctx", "Inline Book AI Context",
                    store_.config().autoContextualizer ? "ON — AI pill & brackets in book" : "OFF — Tap AI buttons when needed",
                    store_.config().autoContextualizer ? "Turn Off" : "Turn On", store_.config().autoContextualizer);
    drawSettingCard("adv:time", "Time & Time Zone",
                    sys.timeStr + "  •  " + timeZoneLabel(), "Set");
    drawSettingCard("adv:dock", "Bottom Bar", "Or hold any button in the bar to change it", "Edit");
    drawSettingCard("adv:clear_demo", "Clear Generated & Demo Data",
                    "Deletes notes, transcript, graph & cards",
                    confirmClearDemo_ ? "Confirm?" : "Clear", confirmClearDemo_);
#ifdef CLARA_KINDLE
    drawSettingCard("adv:exit_kobo", "Exit Clara AIOS to Kindle Home",
                    "Cleanly restores Kindle Home", "Exit", true);
#else
    drawSettingCard("adv:exit_kobo", "Exit Clara AIOS to Kobo Nickel",
                    "Cleanly restores stock Kobo reader", "Exit", true);
#endif
  } else {
    drawSettingCard("adv:wifi", "Wi-Fi Radio",
                    sys.wifiConnected ? ("Connected: " + sys.wifiSsid + " (" + sys.ipAddr + ")") : "Disconnected");
    std::string keyStat = store_.loadGeminiApiKey().empty() ? "Not configured" : "Configured (stored locally)";
    drawSettingCard("adv:apikey", "Gemini API Key", keyStat);
    std::string ghSub;
    if (otaAvailableRelease_.found) {
      char szBuf[32];
      std::snprintf(szBuf, sizeof(szBuf), "%.1f",
                    static_cast<double>(otaAvailableRelease_.assetSize) / (1024.0 * 1024.0));
      ghSub = "New: " + otaAvailableRelease_.tag + " (" + szBuf + " MB) — tap Install";
    } else if (!otaCheckStatus_.empty()) {
      ghSub = otaCheckStatus_;
    } else {
      ghSub = std::string("GitHub Releases (") + kOtaChannelLabel + ")";
    }
    drawSettingCard("adv:ota_github",
                    std::string("System Update (v") + kClaraVersion + ")",
                    ghSub,
                    otaAvailableRelease_.found ? "Install" : "Check",
                    otaAvailableRelease_.found);
#ifdef CLARA_KINDLE
    std::string otaIp = sys.ipAddr.empty() ? "<kindle-ip>" : sys.ipAddr;
#else
    std::string otaIp = sys.ipAddr.empty() ? "<kobo-ip>" : sys.ipAddr;
#endif
    drawSettingCard("adv:ota_pull", "OTA Update (Wi-Fi)",
                    "Push: http://" + otaIp + ":8080/ota-update", "Pull URL");
    drawSettingCard("adv:refresh_prof", "E-Ink Refresh Profile", "Current: " + store_.config().refreshProfile);
    drawSettingCard("adv:full_refresh", "Force Full Waveform Flash", "Clears any E-Ink ghosting", "Flash");
    drawSettingCard("adv:sleep", "Suspend / Sleep Device", "Turns frontlight off and suspends RAM", "Sleep");
  }

  drawDock(ScreenId::DaemonConsole);
}

void App::renderLogConsole(const SystemInfo& sys) {
  ui::drawStatusBar(canvas_, fonts_, hits_, "Log Console  •  clara.log", sys, true);

  std::vector<std::string> lines;
  std::ifstream ifs(platform_.logFilePath());
  std::string line;
  while (std::getline(ifs, line)) lines.push_back(line);
  if (lines.empty()) {
    lines = {
        "[CLARA] Clara AIOS v4.3 booted (1072x1448 @ 300 PPI)",
        "[CLARA] Local RAG Indexer ready",
        "[CLARA] Knowledge Graph loaded",
        "[CLARA] Books & EPUB/CBZ/PDF scanner ready",
    };
  }

  canvas_.fillRoundedRect(32, 104, Canvas::WIDTH - 64, 1068, 18, color::SURFACE);
  canvas_.drawRoundedRect(32, 104, Canvas::WIDTH - 64, 1068, 18, color::BLACK, 2);

  int step = std::max(42, fonts_.lineHeight(FontStyle::SansRegular, 23) + 10);
  int visibleRows = std::max(4, 1000 / step);
  int maxStart = std::max(0, static_cast<int>(lines.size()) - visibleRows);
  if (logScroll_ > maxStart) logScroll_ = maxStart;

  int y = 130;
  for (size_t i = static_cast<size_t>(logScroll_); i < lines.size(); ++i) {
    if (y > 1130) break;
    fonts_.drawText(canvas_, 54, y, lines[i], {FontStyle::SansRegular, 23, color::INK_BODY, TextAlign::Left, Canvas::WIDTH - 108});
    y += step;
  }

  ui::drawButton(canvas_, fonts_, hits_, "log:up", 32, 1192, 240, 88, "Scroll Up", false, IconKind::ChevronUp, false, 24, 16);
  ui::drawButton(canvas_, fonts_, hits_, "log:down", 292, 1192, 240, 88, "Scroll Down", false, IconKind::ChevronDown, false, 24, 16);

  drawDock(ScreenId::DaemonConsole);
}

void App::renderTransfer(const SystemInfo& sys) {
  ui::drawStatusBar(canvas_, fonts_, hits_, "Wi-Fi Transfer  •  Cloud", sys, true);

  const int cardX = 32;
  const int cardW = Canvas::WIDTH - 64;

  // Top card: Wi-Fi File Drop Server + QR Code
  canvas_.fillRoundedRect(cardX, 102, cardW, 504, 20, color::WHITE);
  canvas_.drawRoundedRect(cardX, 102, cardW, 504, 20, color::BLACK, 2);

  fonts_.drawText(canvas_, cardX + 28, 126, "PC & PHONE WI-FI FILE DROP",
                  {FontStyle::SansBold, 26, color::BLACK, TextAlign::Left, 620});
  ui::drawButton(canvas_, fonts_, hits_, "xfer:toggle", cardX + cardW - 236, 114, 210, 66,
                 fileDrop_.isRunning() ? "Server: ON" : "Server: OFF",
                 fileDrop_.isRunning(), IconKind::Wifi, false, 24, 14);

  std::string ip = sys.ipAddr.empty() ? "192.168.1.42" : sys.ipAddr;
  std::string dropUrl = "http://" + ip + ":" + std::to_string(fileDrop_.port());

  canvas_.drawQrCode(cardX + cardW - 304, 204, 276, dropUrl);

  fonts_.drawText(canvas_, cardX + 28, 204, "Open on PC or phone browser:",
                  {FontStyle::SansRegular, 24, color::INK_MUTED, TextAlign::Left, cardW - 350});
  canvas_.fillRoundedRect(cardX + 28, 246, cardW - 360, 68, 14, color::SURFACE);
  fonts_.drawText(canvas_, cardX + 46, 263, dropUrl,
                  {FontStyle::SansBold, 27, color::BLACK, TextAlign::Left, cardW - 392});

  fonts_.drawWrappedText(canvas_, cardX + 28, 336, cardW - 360, 140,
                         "Upload books/manga, push web URLs, download ClaraVault, or install OTA updates.",
                         {FontStyle::SansRegular, 23, color::INK_BODY, TextAlign::Left, 0, 8});

  auto uploads = fileDrop_.recentUploads();
  std::string recUrl = fileDrop_.peekReceivedUrl();
  if (!recUrl.empty()) {
    ui::drawButton(canvas_, fonts_, hits_, "xfer:open_url", cardX + 28, 504, cardW - 360, 76,
                   "Open Link: " + recUrl, true, IconKind::Globe, false, 22, 14);
  } else {
    std::string upLine = uploads.empty() ? "No files received this session yet." : ("Latest: " + uploads.front());
    fonts_.drawText(canvas_, cardX + 28, 526, upLine,
                    {FontStyle::SansBold, 23, color::INK_MUTED, TextAlign::Left, cardW - 360});
  }

  // Bottom card: Cloud OPDS & Direct URL
  canvas_.fillRoundedRect(cardX, 624, cardW, 666, 20, color::WHITE);
  canvas_.drawRoundedRect(cardX, 624, cardW, 666, 20, color::BLACK, 2);
  fonts_.drawText(canvas_, cardX + 28, 648, "CLOUD E-BOOK CATALOGS (OPDS & URL)",
                  {FontStyle::SansBold, 25, color::BLACK, TextAlign::Left, cardW - 56});

  int bw = (cardW - 84) / 3;
  ui::drawButton(canvas_, fonts_, hits_, "xfer:opds:standard", cardX + 24, 696, bw, 76,
                 "Standard Ebooks", false, IconKind::Book, false, 23, 14);
  ui::drawButton(canvas_, fonts_, hits_, "xfer:opds:gutenberg", cardX + 24 + bw + 18, 696, bw, 76,
                 "Gutenberg Top", false, IconKind::Book, false, 23, 14);
  ui::drawButton(canvas_, fonts_, hits_, "xfer:direct_url", cardX + 24 + 2 * (bw + 18), 696, bw, 76,
                 "Direct URL...", true, IconKind::Upload, false, 23, 14);

  fonts_.drawText(canvas_, cardX + 28, 790, opdsStatus_,
                  {FontStyle::SansRegular, 23, color::INK_MUTED, TextAlign::Left, cardW - 56});

  int ey = 834;
  for (int i = 0; i < 3; ++i) {
    size_t idx = static_cast<size_t>(opdsScroll_ + i);
    if (idx >= opdsEntries_.size()) break;
    const auto& e = opdsEntries_[idx];
    canvas_.fillRoundedRect(cardX + 24, ey, cardW - 48, 126, 16, color::SURFACE);
    canvas_.drawRoundedRect(cardX + 24, ey, cardW - 48, 126, 16, color::BORDER_MED, 1);
    fonts_.drawText(canvas_, cardX + 44, ey + 20, e.title,
                    {FontStyle::SerifBold, 28, color::BLACK, TextAlign::Left, cardW - 300});
    fonts_.drawText(canvas_, cardX + 44, ey + 68, e.author + "  •  " + e.format,
                    {FontStyle::SansRegular, 23, color::INK_MUTED, TextAlign::Left, cardW - 300});
    ui::drawButton(canvas_, fonts_, hits_, "xfer:dl:" + std::to_string(idx), cardX + cardW - 236, ey + 24, 192, 78,
                   "Download", true, IconKind::Upload, false, 23, 14);
    ey += 138;
  }

  if (opdsEntries_.size() > 3) {
    ui::drawButton(canvas_, fonts_, hits_, "xfer:opds_prev", cardX + 24, 1212, 180, 62, "< Prev", false, IconKind::Back, false, 22, 12);
    ui::drawButton(canvas_, fonts_, hits_, "xfer:opds_next", cardX + cardW - 204, 1212, 180, 62, "Next >", false, IconKind::ChevronRight, false, 22, 12);
  }

  drawDock(ScreenId::Workspace);
}

void App::renderBrowser(const SystemInfo& sys) {
  ui::drawStatusBar(canvas_, fonts_, hits_, "Web Browser  •  Reader", sys, true);

  const auto& pg = browser_.currentPage();

  // Browser toolbar (76px tall)
  ui::drawButton(canvas_, fonts_, hits_, "web:back", 28, 102, 82, 76, "", false, IconKind::Back, true, 24, 14);
  ui::drawButton(canvas_, fonts_, hits_, "web:reload", 122, 102, 82, 76, "", false, IconKind::Refresh, true, 24, 14);

  canvas_.fillRoundedRect(216, 102, 490, 76, 14, color::SURFACE);
  canvas_.drawRoundedRect(216, 102, 490, 76, 14, color::BORDER_MED, 2);
  fonts_.drawText(canvas_, 236, 123, pg.url,
                  {FontStyle::SansRegular, 24, color::INK_BODY, TextAlign::Left, 450});
  hits_.add("web:addr", {216, 102, 490, 76});

  ui::drawButton(canvas_, fonts_, hits_, "web:links", 718, 102, 184, 76,
                 "Links (" + std::to_string(pg.links.size()) + ")", browserLinksOpen_, IconKind::Graph, false, 23, 14);
  ui::drawButton(canvas_, fonts_, hits_, "web:synth", 914, 102, 130, 76,
                 "✦ AI", true, IconKind::Sparkle, false, 24, 14);

  if (browserLinksOpen_) {
    canvas_.fillRoundedRect(28, 198, Canvas::WIDTH - 56, 984, 20, color::WHITE);
    canvas_.drawRoundedRect(28, 198, Canvas::WIDTH - 56, 984, 20, color::BLACK, 2);
    fonts_.drawText(canvas_, 56, 224, "PAGE LINKS (" + std::to_string(pg.links.size()) + " extracted)",
                    {FontStyle::SansBold, 26, color::BLACK, TextAlign::Left, 640});
    int ly = 282;
    for (int i = 0; i < 5; ++i) {
      size_t idx = static_cast<size_t>(browserLinksScroll_ + i);
      if (idx >= pg.links.size()) break;
      const auto& l = pg.links[idx];
      canvas_.fillRoundedRect(52, ly, Canvas::WIDTH - 104, 148, 16, color::SURFACE);
      canvas_.drawRoundedRect(52, ly, Canvas::WIDTH - 104, 148, 16, color::BORDER_MED, 1);
      fonts_.drawText(canvas_, 76, ly + 20, "[" + std::to_string(idx + 1) + "]  " + l.label,
                      {FontStyle::SansBold, 26, color::BLACK, TextAlign::Left, Canvas::WIDTH - 156});
      fonts_.drawText(canvas_, 76, ly + 64, l.url,
                      {FontStyle::SansRegular, 21, color::INK_MUTED, TextAlign::Left, Canvas::WIDTH - 156});
      fonts_.drawText(canvas_, 76, ly + 102, "Tap to open in Reader Mode ↗",
                      {FontStyle::SansItalic, 21, color::INK_BODY, TextAlign::Left, Canvas::WIDTH - 156});
      hits_.add("web:open_link:" + std::to_string(idx), {52, ly, Canvas::WIDTH - 104, 148});
      ly += 162;
    }
    if (pg.links.size() > 5) {
      ui::drawButton(canvas_, fonts_, hits_, "web:links_up", 52, 1104, 190, 64, "Up", false, IconKind::ChevronUp, false, 22, 12);
      ui::drawButton(canvas_, fonts_, hits_, "web:links_down", Canvas::WIDTH - 242, 1104, 190, 64, "Down", false, IconKind::ChevronDown, false, 22, 12);
    }
  } else {
    int y = 200;
    fonts_.drawText(canvas_, 48, y, pg.title,
                    {FontStyle::SerifBold, 36, color::BLACK, TextAlign::Left, Canvas::WIDTH - 96});
    y += 56;
    canvas_.drawLine(48, y, Canvas::WIDTH - 48, y, color::BORDER_LIGHT, 2);
    y += 26;

    int contentMaxY = (pg.url == "clara://start") ? 740 : 1168;
    auto pages = browser_.paginate(fonts_, Canvas::WIDTH - 96, contentMaxY - y);
    if (browserPage_ >= static_cast<int>(pages.size())) browserPage_ = std::max(0, static_cast<int>(pages.size()) - 1);
    int step = fonts_.lineHeight(FontStyle::SerifRegular, 28) + 12;
    for (const auto& line : pages[browserPage_]) {
      if (y + step > contentMaxY) break;
      if (!line.empty()) {
        fonts_.drawText(canvas_, 48, y, line,
                        {FontStyle::SerifRegular, 28, color::INK_BODY, TextAlign::Left, 0});
      }
      y += step;
    }

    if (pg.url == "clara://start") {
      int by = 758;
      fonts_.drawText(canvas_, 48, by, "QUICK E-INK BOOKMARKS",
                      {FontStyle::SansBold, 24, color::INK_MUTED, TextAlign::Left, 450});
      by += 44;
      int bw = (Canvas::WIDTH - 120) / 2;
      for (size_t i = 0; i < std::min<size_t>(6, pg.links.size()); ++i) {
        int col = static_cast<int>(i % 2);
        int row = static_cast<int>(i / 2);
        int bx = 48 + col * (bw + 24);
        int bby = by + row * 108;
        ui::drawButton(canvas_, fonts_, hits_, "web:open_link:" + std::to_string(i), bx, bby, bw, 90,
                       pg.links[i].label, false, IconKind::Globe, false, 24, 16);
      }
    }

    int barY = 1192;
    ui::drawButton(canvas_, fonts_, hits_, "web:prev", 32, barY, 176, 86, "< Prev", false, IconKind::Back, false, 24, 14);
    fonts_.drawText(canvas_, 218, barY + 26,
                    "Page " + std::to_string(browserPage_ + 1) + "/" + std::to_string(pages.size()),
                    {FontStyle::SansBold, 23, color::BLACK, TextAlign::Center, 190});
    ui::drawButton(canvas_, fonts_, hits_, "web:save", 418, barY, 224, 86, "Save Article", false, IconKind::Notebook, false, 24, 14);
    ui::drawButton(canvas_, fonts_, hits_, "web:synth", 658, barY, 196, 86, "✦ Synthesize", true, IconKind::Sparkle, false, 24, 14);
    ui::drawButton(canvas_, fonts_, hits_, "web:next", 870, barY, 170, 86, "Next >", false, IconKind::ChevronRight, false, 24, 14);
  }

  drawDock(ScreenId::Workspace);
}

}  // namespace clara
