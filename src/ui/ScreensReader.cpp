// The book reader: page, menu, text settings, contents and the AI split view.
#include "App.h"
#include "ui/UiChrome.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace clara {

namespace {

constexpr int kTextTop = 92;
constexpr int kTextBottom = Canvas::HEIGHT - 84;
constexpr int kPillBand = 82;       // room for the inline AI context pill
constexpr int kMenuTop = 1016;      // top edge of the menu at the bottom of the page
constexpr int kTextPanelTop = 838;
constexpr int kContentsRows = 11;
constexpr int kScrubX = 196;
constexpr int kScrubW = Canvas::WIDTH - 2 * kScrubX;

int splitDividerY(int splitMode) { return splitMode == 1 ? 752 : 450; }
constexpr int kSplitTextTop = 144;

int percentLabel(float pct) { return std::clamp(static_cast<int>(pct + 0.5f), 0, 100); }

std::string plainRange(const std::string& text, uint32_t start, uint32_t end) {
  std::string out;
  end = std::min<uint32_t>(end, static_cast<uint32_t>(text.size()));
  for (uint32_t i = start; i < end; ++i) {
    if (text.compare(i, 3, kImageChar) == 0) {
      i += 2;
      continue;
    }
    const char c = text[i] == '\n' ? ' ' : text[i];
    if (c != ' ' || (!out.empty() && out.back() != ' ')) out.push_back(c);
  }
  while (!out.empty() && out.back() == ' ') out.pop_back();
  return out;
}

// First words of a page, cut at a character boundary.
std::string snippetOf(const std::string& text) {
  if (text.size() <= 90) return text;
  size_t cut = text.rfind(' ', 90);
  if (cut == std::string::npos || cut < 40) {
    cut = 90;
    while (cut > 0 && (static_cast<unsigned char>(text[cut]) & 0xC0) == 0x80) --cut;
  }
  return text.substr(0, cut);
}

// Averages blocks of pixels so that big scans stay smooth when drawn small.
void shrinkForDisplay(std::vector<uint8_t>& gray, int& w, int& h, int targetW) {
  const int f = targetW > 0 ? w / targetW : 1;
  if (f < 2) return;
  const int nw = w / f, nh = h / f;
  if (nw < 1 || nh < 1) return;
  std::vector<uint8_t> out(static_cast<size_t>(nw) * nh);
  for (int y = 0; y < nh; ++y) {
    for (int x = 0; x < nw; ++x) {
      int sum = 0;
      for (int j = 0; j < f; ++j) {
        const uint8_t* row = gray.data() + static_cast<size_t>(y * f + j) * w + x * f;
        for (int i = 0; i < f; ++i) sum += row[i];
      }
      out[static_cast<size_t>(y) * nw + x] = static_cast<uint8_t>(sum / (f * f));
    }
  }
  gray = std::move(out);
  w = nw;
  h = nh;
}

void drawPageLine(Canvas& canvas, const FontEngine& fonts, const std::string& text, const LayoutLine& line,
                  int x, int y) {
  for (const auto& w : line.words) {
    fonts.drawText(canvas, x + w.x, y + w.y, text.substr(w.start, w.end - w.start),
                   {w.style, w.sizePx, color::BLACK, TextAlign::Left, 0});
  }
}

int lineRight(const LayoutLine& line) {
  return line.words.empty() ? 0 : line.words.back().x + line.words.back().w;
}

}  // namespace

std::string App::currentReadingPassage() {
  if (screen_ == ScreenId::Browser) {
    return browser_.currentPage().prose.substr(0, std::min<size_t>(browser_.currentPage().prose.size(), 900));
  }
  // With a Library book held, the passage is the page that book was left on.
  if (const BookEntry* held = paletteBook(); held && held->id != activeBookId_) {
    std::string id = held->id;
    std::swap(activeBookId_, id);
    std::string passage = currentReadingPassage();
    std::swap(activeBookId_, id);
    return passage;
  }
  BookEntry* b = library_.findById(activeBookId_);
  if (!b) return {};
  library_.ensureLoaded(*b);
  if (!b->isImageBook && b->chapters.empty()) return {};
  if (b->isImageBook) {
    return "Manga/Comic: " + b->title + " (Page " + std::to_string(b->currentPage + 1) + " of " +
           std::to_string(b->imageEntries.size()) + ")";
  }
  ensureReaderPagination();
  if (readerPages_.empty()) return {};
  const ReaderPage& page = readerPages_[static_cast<size_t>(readerPageIndex(*b))];
  return plainRange(b->chapters[static_cast<size_t>(b->currentChapter)].text, page.start, page.end);
}

void App::ensureReaderPagination() {
  BookEntry* b = library_.findById(activeBookId_);
  if (!b) return;
  library_.ensureLoaded(*b);
  if (b->isImageBook || b->chapters.empty()) return;
  b->currentChapter = std::clamp(b->currentChapter, 0, static_cast<int>(b->chapters.size()) - 1);

  const ClaraConfig& cfg = store_.config();
  PageStyle style;
  style.lineSpacingPct = cfg.readerLineSpacing;
  style.justify = cfg.readerJustify;
  if (splitMode_ == 0) {
    style.fontPx = cfg.readerFontSize;
    style.width = Canvas::WIDTH - 2 * cfg.readerMargin;
    style.height = kTextBottom - kTextTop - (cfg.autoContextualizer ? kPillBand : 0);
  } else {
    style.fontPx = std::max(22, cfg.readerFontSize - 6);
    style.width = Canvas::WIDTH - 108;
    style.height = splitDividerY(splitMode_) - 14 - kSplitTextTop;
  }
  std::string key = b->id + "|" + std::to_string(b->currentChapter) + "|" + cfg.readerFontFamily;
  for (int v : {style.fontPx, style.width, style.height, style.lineSpacingPct, style.justify ? 1 : 0}) {
    key += "|" + std::to_string(v);
  }
  if (key == readerPagesKey_ && !readerPages_.empty()) return;

  const BookChapter& ch = b->chapters[static_cast<size_t>(b->currentChapter)];
  readerPages_ = layoutPages(ch.text, ch.blocks, ch.spans, fonts_, style,
                             [&](const std::string& src, int& w, int& h) { return library_.imageSize(*b, src, w, h); });
  readerPagesKey_ = key;
}

void App::afterReaderMove(BookEntry& b) {
  ensureReaderPagination();
  const ReaderPage& page = readerPages_[static_cast<size_t>(readerPageIndex(b))];
  b.progressPct = bookPercentAt(b, b.currentChapter, page.end);
  library_.saveProgress();
  hasSynthesis_ = store_.config().autoContextualizer;
  if (hasSynthesis_) {
    activeSynthesis_ = ai_.synthesizePassage(&b, b.currentChapter, currentReadingPassage(), false, false);
  }
  deepenedSynthesis_ = false;
  triggerRedraw(RefreshHint::GrayPartial);
}

void App::turnReaderPage(BookEntry& b, int delta) {
  ensureReaderPagination();
  if (readerPages_.empty()) return;
  const int page = readerPageIndex(b) + delta;
  if (page >= 0 && page < static_cast<int>(readerPages_.size())) {
    b.currentOffset = readerPages_[static_cast<size_t>(page)].start;
  } else if (delta > 0) {
    if (b.currentChapter + 1 >= static_cast<int>(b.chapters.size())) {
      showToast("End of the book");
      return;
    }
    ++b.currentChapter;
    b.currentOffset = 0;
  } else {
    if (b.currentChapter == 0) return;
    --b.currentChapter;
    ensureReaderPagination();
    b.currentOffset = readerPages_.back().start;
  }
  afterReaderMove(b);
}

void App::goToReaderPlace(BookEntry& b, int chapter, uint32_t offset, bool rememberReturn) {
  if (b.chapters.empty()) return;
  if (rememberReturn) {
    readerReturnChapter_ = b.currentChapter;
    readerReturnOffset_ = b.currentOffset;
  }
  b.currentChapter = std::clamp(chapter, 0, static_cast<int>(b.chapters.size()) - 1);
  const size_t len = b.chapters[static_cast<size_t>(b.currentChapter)].text.size();
  b.currentOffset = std::min<uint32_t>(offset, len > 0 ? static_cast<uint32_t>(len) - 1 : 0);
  afterReaderMove(b);
}

namespace {
// Bookmarks on the page that is showing: [first, last).
std::pair<size_t, size_t> bookmarksOnPage(const BookEntry& b, const ReaderPage& page) {
  size_t first = 0;
  while (first < b.bookmarks.size() &&
         (b.bookmarks[first].chapter < b.currentChapter ||
          (b.bookmarks[first].chapter == b.currentChapter && b.bookmarks[first].offset < page.start))) ++first;
  size_t last = first;
  while (last < b.bookmarks.size() && b.bookmarks[last].chapter == b.currentChapter &&
         (b.bookmarks[last].offset < page.end || b.bookmarks[last].offset == page.start)) ++last;
  return {first, last};
}
}  // namespace

bool App::toggleReaderBookmark(BookEntry& b) {
  ensureReaderPagination();
  const ReaderPage& page = readerPages_[static_cast<size_t>(readerPageIndex(b))];
  const auto [first, last] = bookmarksOnPage(b, page);
  const auto at = b.bookmarks.begin() + static_cast<std::ptrdiff_t>(first);
  const bool added = first == last;
  if (added) {
    std::string snippet = snippetOf(currentReadingPassage());
    if (snippet.empty()) snippet = "Picture";
    b.bookmarks.insert(at, {b.currentChapter, page.start, snippet});
  } else {
    b.bookmarks.erase(at, b.bookmarks.begin() + static_cast<std::ptrdiff_t>(last));
  }
  library_.saveProgress();
  triggerRedraw(RefreshHint::GrayPartial);
  return added;
}

int App::readerContentsRows(const BookEntry& b) const {
  return static_cast<int>(contentsShowBookmarks_ ? b.bookmarks.size() : b.toc.size());
}

bool App::handleReaderGesture(const InputEvent& ev) {
  BookEntry* b = library_.findById(activeBookId_);
  if (!b || b->isImageBook || b->chapters.empty()) return false;

  if (ev.type == InputEvent::DragMove || ev.type == InputEvent::DragEnd ||
      ((ev.type == InputEvent::SwipeLeft || ev.type == InputEvent::SwipeRight) &&
       readerPanel_ == ReaderPanel::Menu)) {
    if (hits_.hitTest(ev.startX, ev.startY) != "reader:scrub") {
      if (ev.type == InputEvent::DragMove || ev.type == InputEvent::DragEnd) return true;
    } else if (ev.type == InputEvent::DragMove) {
      // Only the slider and its label follow the finger; the page moves on release.
      scrubPct_ = 100.0f * std::clamp(static_cast<float>(ev.x - kScrubX) / kScrubW, 0.0f, 1.0f);
      triggerRedraw(RefreshHint::FastPartial);
      return true;
    } else {
      return handleReaderHit("reader:scrub", ev.x);
    }
  }

  if (ev.type == InputEvent::SwipeLeft || ev.type == InputEvent::SwipeRight) {
    const int delta = ev.type == InputEvent::SwipeLeft ? 1 : -1;
    if (readerPanel_ == ReaderPanel::Contents) {
      handleReaderHit(delta > 0 ? "reader:list_next" : "reader:list_prev", ev.x);
    } else {
      turnReaderPage(*b, delta);
    }
    return true;
  }
  if ((ev.type == InputEvent::SwipeUp || ev.type == InputEvent::SwipeDown) && ev.startX < 110 &&
      readerPanel_ == ReaderPanel::None) {
    const SystemInfo sys = platform_.getSystemInfo(false);
    const int level = std::clamp(sys.frontlightBrightness + (ev.type == InputEvent::SwipeUp ? 10 : -10), 0, 100);
    platform_.setFrontlight(level, sys.frontlightWarmth, level > 0);
    showToast("Brightness " + std::to_string(level) + "%");
    return true;
  }
  return false;
}

bool App::handleReaderHit(const std::string& id, int x) {
  BookEntry* b = library_.findById(activeBookId_);
  if (!b) return true;
  library_.ensureLoaded(*b);
  if (b->isImageBook || b->chapters.empty()) return true;
  ensureReaderPagination();
  ClaraConfig& cfg = store_.config();

  auto show = [&](ReaderPanel panel) {
    readerPanel_ = panel;
    scrubPct_ = -1.0f;
    triggerRedraw(RefreshHint::GrayPartial);
  };
  auto settingChanged = [&]() {
    store_.saveConfig();
    ensureReaderPagination();
    triggerRedraw(RefreshHint::GrayPartial);
  };

  if (id == "reader:prev_page") { turnReaderPage(*b, -1); return true; }
  if (id == "reader:next_page") { turnReaderPage(*b, 1); return true; }
  if (id == "reader:menu") { show(ReaderPanel::Menu); return true; }
  if (id == "reader:close_panel") { show(ReaderPanel::None); return true; }
  if (id == "reader:noop") return true;

  if (id == "reader:bookmark") {
    toggleReaderBookmark(*b);
    return true;
  }
  if (id == "reader:scrub") {
    scrubPct_ = -1.0f;
    int chapter = 0;
    uint32_t offset = 0;
    bookPlaceAt(*b, 100.0f * std::clamp(static_cast<float>(x - kScrubX) / kScrubW, 0.0f, 1.0f), chapter, offset);
    goToReaderPlace(*b, chapter, offset, true);
    return true;
  }
  if (id == "reader:prev_chapter" || id == "reader:next_chapter") {
    const ReaderPage& page = readerPages_[static_cast<size_t>(readerPageIndex(*b))];
    // Several contents entries can share a page; move to one that is on another page.
    const TocEntry* target = nullptr;
    for (const auto& e : b->toc) {
      const bool before = e.chapter < b->currentChapter || (e.chapter == b->currentChapter && e.offset < page.start);
      const bool after = e.chapter > b->currentChapter || (e.chapter == b->currentChapter && e.offset >= page.end);
      if (id == "reader:prev_chapter" && before) target = &e;
      if (id == "reader:next_chapter" && after) {
        target = &e;
        break;
      }
    }
    if (target) goToReaderPlace(*b, target->chapter, target->offset, true);
    else if (id == "reader:prev_chapter") goToReaderPlace(*b, 0, 0, true);
    return true;
  }
  if (id == "reader:return") {
    if (readerReturnChapter_ >= 0) {
      const int chapter = readerReturnChapter_;
      readerReturnChapter_ = -1;
      goToReaderPlace(*b, chapter, readerReturnOffset_, false);
    }
    return true;
  }

  // Contents and bookmarks
  if (id == "reader:contents" || id == "reader:tab_contents" || id == "reader:tab_bookmarks") {
    contentsShowBookmarks_ = id == "reader:tab_bookmarks";
    const int current = contentsShowBookmarks_ ? 0 : std::max(0, tocIndexAt(*b, b->currentChapter, b->currentOffset));
    contentsPage_ = current / kContentsRows;
    show(ReaderPanel::Contents);
    return true;
  }
  if (id == "reader:list_prev" || id == "reader:list_next") {
    const int pages = std::max(1, (readerContentsRows(*b) + kContentsRows - 1) / kContentsRows);
    const int next = std::clamp(contentsPage_ + (id == "reader:list_next" ? 1 : -1), 0, pages - 1);
    if (next != contentsPage_) {
      contentsPage_ = next;
      triggerRedraw(RefreshHint::GrayPartial);
    }
    return true;
  }
  if (id.rfind("reader:goto:", 0) == 0) {
    const size_t i = static_cast<size_t>(std::atoi(id.c_str() + 12));
    readerPanel_ = ReaderPanel::None;
    if (contentsShowBookmarks_ && i < b->bookmarks.size()) {
      goToReaderPlace(*b, b->bookmarks[i].chapter, b->bookmarks[i].offset, true);
    } else if (!contentsShowBookmarks_ && i < b->toc.size()) {
      goToReaderPlace(*b, b->toc[i].chapter, b->toc[i].offset, true);
    }
    return true;
  }
  if (id.rfind("reader:unmark:", 0) == 0) {
    const size_t i = static_cast<size_t>(std::atoi(id.c_str() + 14));
    if (i < b->bookmarks.size()) b->bookmarks.erase(b->bookmarks.begin() + static_cast<std::ptrdiff_t>(i));
    const int pages = std::max(1, (readerContentsRows(*b) + kContentsRows - 1) / kContentsRows);
    contentsPage_ = std::min(contentsPage_, pages - 1);
    library_.saveProgress();
    triggerRedraw(RefreshHint::GrayPartial);
    return true;
  }

  // Text settings. The place in the book is a text offset, so it survives all of these.
  if (id == "reader:text") { show(ReaderPanel::Text); return true; }
  if (id == "reader:font_prev") { stepReaderFontFamily(-1); settingChanged(); return true; }
  if (id == "reader:font_next") { stepReaderFontFamily(1); settingChanged(); return true; }
  if (id == "reader:size_dec" || id == "reader:size_inc") {
    stepReaderFontSize(id == "reader:size_inc" ? 1 : -1);
    return true;
  }
  if (id == "reader:spacing_dec" || id == "reader:spacing_inc") {
    cfg.readerLineSpacing = stepSetting(kReaderLineSpacings, cfg.readerLineSpacing, id == "reader:spacing_inc" ? 1 : -1);
    settingChanged();
    return true;
  }
  if (id == "reader:margin_dec" || id == "reader:margin_inc") {
    cfg.readerMargin = stepSetting(kReaderMargins, cfg.readerMargin, id == "reader:margin_inc" ? 1 : -1);
    settingChanged();
    return true;
  }
  if (id == "reader:align_left" || id == "reader:align_justify") {
    cfg.readerJustify = id == "reader:align_justify";
    settingChanged();
    return true;
  }
  if (id == "reader:page_light" || id == "reader:page_dark") {
    cfg.readerDarkPage = id == "reader:page_dark";
    settingChanged();
    return true;
  }

  // AI
  if (id == "reader:pill" || id == "reader:synthesize" || id == "reader:deepen") {
    const bool deepen = id == "reader:deepen";
    readerPanel_ = ReaderPanel::None;
    // Take the text first: the split view shows only the top part of this page.
    std::string passage = currentReadingPassage();
    if (!deepen) splitMode_ = 1;
    ensureReaderPagination();
    const int chIdx = b->currentChapter;
    auto res = std::make_shared<SynthesisResult>();
    std::string label = deepen ? "✦ Deepening synthesis..."
                        : store_.config().aiMode == "gemini" ? "✦ Synthesizing with Gemini..."
                                                             : "✦ Synthesizing with Local RAG...";
    runAsync(label, [this, b, chIdx, passage, res, deepen]() {
      *res = ai_.synthesizePassage(b, chIdx, passage, deepen, true);
    }, [this, res, deepen]() {
      activeSynthesis_ = *res;
      hasSynthesis_ = true;
      deepenedSynthesis_ = deepen || !activeSynthesis_.detailText.empty();
    });
    return true;
  }
  if (id == "reader:divider") {
    splitMode_ = (splitMode_ + 1) % 3;
    ensureReaderPagination();
    triggerRedraw(RefreshHint::GrayPartial);
    return true;
  }
  if (id == "reader:split_close") {
    splitMode_ = 0;
    ensureReaderPagination();
    triggerRedraw(RefreshHint::GrayPartial);
    return true;
  }
  if (id == "reader:cite") {
    store_.addOrConnectNode(
        activeSynthesis_.coreConcept.substr(0, std::min<size_t>(26, activeSynthesis_.coreConcept.size())),
        "Gestalt Perception",
        {b->title + " — " + activeSynthesis_.citationLabel, "book", b->id, b->currentChapter});
    showToast("Added citation to Knowledge Graph");
    return true;
  }
  if (id == "reader:save_notes") {
    std::string noteBody = "## Synthesis (" + activeSynthesis_.citationLabel + ")\n\n" +
                           "**Core Concept:** " + activeSynthesis_.coreConcept + "\n\n" +
                           (activeSynthesis_.detailText.empty() ? currentReadingPassage().substr(0, 260) : activeSynthesis_.detailText);
    store_.createOrUpdateNote("", "Reading Synthesis", noteBody, true);
    showToast("Saved synthesis to Notebook");
    return true;
  }
  if (id == "reader:open_note") {
    openNote(activeSynthesis_.relatedNoteId);
    return true;
  }
  if (id == "reader:ask") {
    readerPanel_ = ReaderPanel::None;
    openKeyboard("Ask Clara AI about this page", "", [this](const std::string& q) {
      if (q.empty()) return;
      store_.chatMessages().push_back({true, q, ""});
      std::string passage = currentReadingPassage();
      auto reply = std::make_shared<std::string>();
      auto cit = std::make_shared<std::string>();
      runAsync("✦ Asking Clara AI...", [this, q, passage, reply, cit]() {
        bool cloud = false;
        *reply = ai_.chatQuery(q, passage, *cit, cloud);
      }, [this, reply, cit]() {
        store_.chatMessages().push_back({false, *reply, *cit});
        copilotScroll_ = std::max(0, static_cast<int>(store_.chatMessages().size()) - 3);
        navigateTo(ScreenId::Copilot);
      });
    });
    return true;
  }
  if (id == "reader:annotate") {
    readerPanel_ = ReaderPanel::None;
    openKeyboard("Annotate current passage", "", [this](const std::string& txt) {
      if (txt.empty()) return;
      store_.createOrUpdateNote("", "Reading Reflections",
                                "**Annotation:** " + txt + "\n\n> " + snippetOf(currentReadingPassage()), true);
      showToast("Annotation saved to Notebook");
    });
    return true;
  }
  return false;
}

void App::renderReader(const SystemInfo& sys) {
  BookEntry* b = library_.findById(activeBookId_);
  if (!b) {
    ui::drawStatusBar(canvas_, fonts_, hits_, "Reader", sys, true);
    fonts_.drawWrappedText(canvas_, 64, 520, Canvas::WIDTH - 128, 220,
                           "No books loaded yet. Open Library or Wi-Fi Transfer to add EPUB, CBZ, or PDF files.",
                           {FontStyle::SansRegular, 28, color::INK_MUTED, TextAlign::Center, 0, 10});
    drawDock(ScreenId::Library);
    return;
  }
  library_.ensureLoaded(*b);
  if (b->isImageBook) {
    renderMangaReader(*b, sys);
    return;
  }
  ensureReaderPagination();
  if (readerPanel_ == ReaderPanel::Contents) {
    renderReaderContents(*b);
    return;
  }
  if (splitMode_ != 0) {
    renderReaderSplit(*b, sys);
    return;
  }
  renderReaderPage(*b, sys);
  if (readerPanel_ != ReaderPanel::None) {
    // A tap on the page itself closes the panel.
    hits_.clear();
    hits_.add("reader:close_panel", {0, 0, Canvas::WIDTH, Canvas::HEIGHT});
    if (readerPanel_ == ReaderPanel::Menu) renderReaderMenu(*b, sys);
    else renderReaderTextPanel();
  }
}

void App::drawReaderImage(const BookEntry& b, const LayoutImage& img, int x, int y) {
  const std::string key = b.id + "|" + img.source + "|" + std::to_string(img.rect.w);
  if (key != readerImageKey_) {
    readerImageKey_ = key;
    if (library_.decodeBookImage(b, img.source, readerImage_, readerImageW_, readerImageH_)) {
      shrinkForDisplay(readerImage_, readerImageW_, readerImageH_, img.rect.w);
    } else {
      readerImage_.clear();
    }
  }
  const Rect at{x + img.rect.x, y + img.rect.y, img.rect.w, img.rect.h};
  if (!readerImage_.empty()) {
    canvas_.drawGrayscaleImage(readerImage_.data(), readerImageW_, readerImageH_, at, false);
  } else {
    canvas_.drawRect(at.x, at.y, at.w, at.h, color::BORDER_MED, 2);
  }
}

void App::renderReaderPage(const BookEntry& b, const SystemInfo& sys) {
  // Left side: back. Right side: forward. Middle and top: menu. Top right corner: bookmark.
  const int side = Canvas::WIDTH * 30 / 100;
  hits_.add("reader:menu", {0, 0, Canvas::WIDTH, Canvas::HEIGHT});
  hits_.add("reader:prev_page", {0, kTextTop, side, Canvas::HEIGHT - kTextTop});
  hits_.add("reader:next_page", {Canvas::WIDTH - side, kTextTop, side, Canvas::HEIGHT - kTextTop});
  hits_.add("reader:bookmark", {Canvas::WIDTH - 150, 0, 150, 110});

  const BookChapter& ch = b.chapters[static_cast<size_t>(b.currentChapter)];
  const int pageIdx = readerPageIndex(b);
  const ReaderPage& page = readerPages_[static_cast<size_t>(pageIdx)];
  const int left = store_.config().readerMargin;

  // Header: the chapter. Footer: clock, page in the chapter, how far into the book.
  const int toc = tocIndexAt(b, b.currentChapter, page.end > page.start ? page.end - 1 : page.start);
  fonts_.drawText(canvas_, 150, 26, toc >= 0 ? b.toc[static_cast<size_t>(toc)].title : ch.title,
                  {FontStyle::SansRegular, 20, color::INK_MUTED, TextAlign::Center, Canvas::WIDTH - 300});
  const TextOptions foot{FontStyle::SansRegular, 20, color::INK_MUTED, TextAlign::Left, 260};
  TextOptions footMid = foot, footRight = foot;
  footMid.align = TextAlign::Center;
  footMid.maxWidth = 480;
  footRight.align = TextAlign::Right;
  const int footY = Canvas::HEIGHT - 58;
  fonts_.drawText(canvas_, 40, footY, sys.timeStr, foot);
  fonts_.drawText(canvas_, (Canvas::WIDTH - 480) / 2, footY,
                  "Page " + std::to_string(pageIdx + 1) + " of " + std::to_string(readerPages_.size()), footMid);
  fonts_.drawText(canvas_, Canvas::WIDTH - 40 - 260, footY,
                  std::to_string(percentLabel(bookPercentAt(b, b.currentChapter, page.end))) + "%", footRight);

  const bool ai = store_.config().autoContextualizer && page.lines.size() > 2;
  const int count = static_cast<int>(page.lines.size());
  const int pillLine = ai ? std::min(3, std::max(1, count / 3)) : -1;
  const int bracketFrom = pillLine + 1;
  const int bracketTo = std::min(count - 1, bracketFrom + 3);
  int badgeLine = -1;
  int pillY = -1, bracketTop = 0, bracketBottom = 0;
  if (ai) {
    for (int k = bracketFrom; k <= bracketTo && badgeLine < 0; ++k) {
      if (lineRight(page.lines[static_cast<size_t>(k)]) + 76 <= Canvas::WIDTH - 2 * left) badgeLine = k;
    }
  }
  for (int i = 0; i < count; ++i) {
    const LayoutLine& line = page.lines[static_cast<size_t>(i)];
    if (i == pillLine) pillY = kTextTop + line.y + 6;
    const int y = kTextTop + line.y + (pillY >= 0 ? kPillBand : 0);
    drawPageLine(canvas_, fonts_, ch.text, line, left, y);
    if (ai && i == bracketFrom) bracketTop = y - 2;
    if (ai && i == bracketTo) bracketBottom = y + line.h;
    if (i == badgeLine) {
      const int bx = left + lineRight(line) + 12, by = y + (line.h - 34) / 2;
      canvas_.fillRoundedRect(bx, by, 54, 34, 9, color::SURFACE_ALT);
      canvas_.drawRoundedRect(bx, by, 54, 34, 9, color::BORDER_MED, 1);
      fonts_.drawText(canvas_, bx + 8, by + 5, "✦1", {FontStyle::SansBold, 20, color::BLACK, TextAlign::Left, 0});
    }
  }
  auto shifted = [&](int y) { return kTextTop + y + (pillY >= 0 && kTextTop + y >= pillY - 6 ? kPillBand : 0); };
  for (int r : page.rules) {
    const int y = shifted(r);
    canvas_.drawLine(Canvas::WIDTH / 2 - 90, y, Canvas::WIDTH / 2 + 90, y, color::INK_MUTED, 2);
  }

  if (pillY >= 0) {
    std::string label = "✦ AI Context: " +
                        fonts_.truncateWithEllipsis(activeSynthesis_.coreConcept, FontStyle::SansBold, 24, 420) +
                        " (2 links)";
    const int w = std::min(Canvas::WIDTH - 2 * left, fonts_.measureText(label, FontStyle::SansBold, 24) + 84);
    const int x = Canvas::WIDTH - left - w;
    canvas_.fillRoundedRect(x, pillY, w, 60, 30, color::SURFACE);
    canvas_.drawRoundedRect(x, pillY, w, 60, 30, color::INK_BODY, 2);
    fonts_.drawText(canvas_, x + 24, pillY + 14, label, {FontStyle::SansBold, 24, color::BLACK, TextAlign::Left, w - 64});
    canvas_.drawIcon(IconKind::ArrowUpRight, x + w - 30, pillY + 30, 20, color::BLACK);
    hits_.add("reader:pill", {x, pillY, w, 60});
    if (bracketBottom > bracketTop) {
      for (int side2 : {0, 1}) {
        const int lx = side2 ? Canvas::WIDTH - left + 16 : left - 16;
        const int in = side2 ? -12 : 12;
        canvas_.drawLine(lx, bracketTop, lx, bracketBottom, color::BLACK, 3);
        canvas_.drawLine(lx, bracketTop, lx + in, bracketTop, color::BLACK, 3);
        canvas_.drawLine(lx, bracketBottom, lx + in, bracketBottom, color::BLACK, 3);
      }
    }
  }

  const auto marks = bookmarksOnPage(b, page);
  if (marks.first != marks.second) {
    const int rx = Canvas::WIDTH - 84;
    canvas_.fillRect(rx, 0, 36, 62, color::BLACK);
    for (int k = 0; k < 18; ++k) canvas_.fillRect(rx + k, 62 - k, 36 - 2 * k, 1, color::WHITE);
  }

  if (store_.config().readerDarkPage) {
    uint8_t* px = canvas_.data();
    for (size_t i = 0; i < canvas_.sizeBytes(); ++i) px[i] = static_cast<uint8_t>(255 - px[i]);
  }
  // Pictures keep their own tones on a dark page.
  for (const auto& img : page.images) drawReaderImage(b, img, left, shifted(img.rect.y) - img.rect.y);
}

void App::renderReaderMenu(const BookEntry& b, const SystemInfo& sys) {
  // Top bar
  canvas_.fillRect(0, 0, Canvas::WIDTH, 96, color::WHITE);
  canvas_.drawLine(0, 96, Canvas::WIDTH, 96, color::BLACK, 2);
  hits_.add("reader:noop", {0, 0, Canvas::WIDTH, 96});
  canvas_.drawIcon(IconKind::Back, 48, 48, 30, color::BLACK);
  hits_.add("__back", {0, 0, 110, 96});
  const int indLeft = ui::drawSystemIndicators(canvas_, fonts_, Canvas::WIDTH - 28, 48, sys, 22);
  hits_.add("__quick_settings", {indLeft - 20, 0, Canvas::WIDTH - indLeft + 20, 96});
  const int titleH = fonts_.lineHeight(FontStyle::SansBold, 26);
  fonts_.drawText(canvas_, 118, (96 - titleH) / 2, b.title,
                  {FontStyle::SansBold, 26, color::BLACK, TextAlign::Left, indLeft - 40 - 118});

  // Bottom panel
  const int top = kMenuTop;
  canvas_.fillRect(0, top, Canvas::WIDTH, Canvas::HEIGHT - top, color::WHITE);
  canvas_.drawLine(0, top, Canvas::WIDTH, top, color::BLACK, 2);
  hits_.add("reader:noop", {0, top, Canvas::WIDTH, Canvas::HEIGHT - top});

  const ReaderPage& page = readerPages_[static_cast<size_t>(readerPageIndex(b))];
  int chapter = b.currentChapter;
  uint32_t offset = page.end > page.start ? page.end - 1 : page.start;
  float pct = bookPercentAt(b, chapter, page.end);
  const bool dragging = scrubPct_ >= 0.0f;
  if (dragging) {
    pct = scrubPct_;
    bookPlaceAt(b, pct, chapter, offset);
  }
  const int toc = tocIndexAt(b, chapter, offset);
  const bool canReturn = readerReturnChapter_ >= 0 && !dragging;
  const std::string label =
      std::to_string(percentLabel(pct)) + "%  •  " +
      (toc >= 0 ? b.toc[static_cast<size_t>(toc)].title : b.chapters[static_cast<size_t>(chapter)].title);
  fonts_.drawText(canvas_, 40, top + 26, label,
                  {FontStyle::SansBold, 25, color::BLACK, TextAlign::Left, canReturn ? 680 : Canvas::WIDTH - 80});
  if (canReturn) {
    ui::drawButton(canvas_, fonts_, hits_, "reader:return", Canvas::WIDTH - 312, top + 14, 280, 62,
                   "Back to " + std::to_string(percentLabel(bookPercentAt(b, readerReturnChapter_, readerReturnOffset_))) + "%",
                   false, IconKind::Back, true, 23, 14);
  }

  const int trackY = top + 128;
  ui::drawButton(canvas_, fonts_, hits_, "reader:prev_chapter", 32, trackY - 36, 116, 72, "", false, IconKind::Back, true, 24, 14);
  ui::drawButton(canvas_, fonts_, hits_, "reader:next_chapter", Canvas::WIDTH - 148, trackY - 36, 116, 72, "", false,
                 IconKind::ChevronRight, true, 24, 14);
  canvas_.fillRoundedRect(kScrubX, trackY - 5, kScrubW, 10, 5, color::BORDER_LIGHT);
  const int knob = kScrubX + static_cast<int>(kScrubW * std::clamp(pct, 0.0f, 100.0f) / 100.0f);
  canvas_.fillRoundedRect(kScrubX, trackY - 5, std::max(10, knob - kScrubX), 10, 5, color::BLACK);
  if (canReturn) {
    const int rx = kScrubX + static_cast<int>(kScrubW * bookPercentAt(b, readerReturnChapter_, readerReturnOffset_) / 100.0f);
    canvas_.fillCircle(rx, trackY, 9, color::INK_MUTED);
  }
  canvas_.fillCircle(knob, trackY, 21, color::WHITE);
  canvas_.drawCircle(knob, trackY, 21, color::BLACK, 3);
  canvas_.fillCircle(knob, trackY, 8, color::BLACK);
  hits_.add("reader:scrub", {kScrubX - 24, trackY - 44, kScrubW + 48, 88});

  const auto marks = bookmarksOnPage(b, page);
  const bool marked = marks.first != marks.second;
  const int w3 = (Canvas::WIDTH - 64 - 32) / 3;
  const int row1 = top + 194, row2 = top + 304;
  ui::drawButton(canvas_, fonts_, hits_, "reader:contents", 32, row1, w3, 92, "Contents", false, IconKind::Book, true, 25, 16);
  ui::drawButton(canvas_, fonts_, hits_, "reader:text", 32 + w3 + 16, row1, w3, 92, "Aa  Text", false, IconKind::Gear, false, 25, 16);
  ui::drawButton(canvas_, fonts_, hits_, "reader:bookmark", 32 + 2 * (w3 + 16), row1, w3, 92,
                 marked ? "Bookmarked" : "Bookmark", marked, IconKind::Check, marked, 25, 16);
  ui::drawButton(canvas_, fonts_, hits_, "reader:ask", 32, row2, w3, 92, "✦ Ask Clara AI", false, IconKind::Sparkle, false, 25, 16);
  ui::drawButton(canvas_, fonts_, hits_, "reader:annotate", 32 + w3 + 16, row2, w3, 92, "Annotate", false, IconKind::Annotate, true, 25, 16);
  ui::drawButton(canvas_, fonts_, hits_, "reader:synthesize", 32 + 2 * (w3 + 16), row2, w3, 92, "✦ Synthesize", false,
                 IconKind::Sparkle, false, 25, 16);
}

void App::renderReaderTextPanel() {
  const ClaraConfig& cfg = store_.config();
  const int top = kTextPanelTop;
  canvas_.fillRect(0, top, Canvas::WIDTH, Canvas::HEIGHT - top, color::WHITE);
  canvas_.drawLine(0, top, Canvas::WIDTH, top, color::BLACK, 2);
  hits_.add("reader:noop", {0, top, Canvas::WIDTH, Canvas::HEIGHT - top});

  constexpr int kRowH = 96, kBtnH = 76, kBtnX = 372, kBtnW = 120;
  int y = top + 16;
  auto label = [&](const char* text) {
    fonts_.drawText(canvas_, 40, y + (kBtnH - fonts_.lineHeight(FontStyle::SansBold, 25)) / 2, text,
                    {FontStyle::SansBold, 25, color::BLACK, TextAlign::Left, kBtnX - 60});
  };
  const int midX = kBtnX + kBtnW + 12;
  const int midW = Canvas::WIDTH - 32 - kBtnW - 12 - midX;
  auto stepper = [&](const char* name, const std::string& id, const char* less, const char* more,
                     const std::string& value, FontStyle valueStyle, const char* decSuffix, const char* incSuffix) {
    label(name);
    ui::drawButton(canvas_, fonts_, hits_, id + decSuffix, kBtnX, y, kBtnW, kBtnH, less, false, IconKind::Minus, false, 28, 14);
    ui::drawButton(canvas_, fonts_, hits_, id + incSuffix, Canvas::WIDTH - 32 - kBtnW, y, kBtnW, kBtnH, more, false,
                   IconKind::Plus, false, 28, 14);
    const int size = valueStyle == FontStyle::SerifRegular ? 32 : 26;
    fonts_.drawText(canvas_, midX, y + (kBtnH - fonts_.lineHeight(valueStyle, size)) / 2, value,
                    {valueStyle, size, color::BLACK, TextAlign::Center, midW});
    y += kRowH;
  };
  auto choice = [&](const char* name, const char* idA, const char* textA, const char* idB, const char* textB, bool first) {
    label(name);
    const int w = (Canvas::WIDTH - 32 - kBtnX - 16) / 2;
    ui::drawButton(canvas_, fonts_, hits_, idA, kBtnX, y, w, kBtnH, textA, first, IconKind::Check, false, 25, 14);
    ui::drawButton(canvas_, fonts_, hits_, idB, kBtnX + w + 16, y, w, kBtnH, textB, !first, IconKind::Check, false, 25, 14);
    y += kRowH;
  };
  auto position = [](const auto& values, int current) {
    int i = 0;
    for (int v : values) {
      if (v < current) ++i;
    }
    return std::to_string(i + 1) + " / " + std::to_string(std::size(values));
  };

  stepper("Font", "reader:font_", "<", ">", cfg.readerFontFamily, FontStyle::SerifRegular, "prev", "next");
  stepper("Size", "reader:size_", "A-", "A+", position(kReaderFontSizes, cfg.readerFontSize), FontStyle::SansRegular, "dec", "inc");
  stepper("Line spacing", "reader:spacing_", "-", "+", position(kReaderLineSpacings, cfg.readerLineSpacing),
          FontStyle::SansRegular, "dec", "inc");
  stepper("Margins", "reader:margin_", "-", "+", position(kReaderMargins, cfg.readerMargin), FontStyle::SansRegular, "dec", "inc");
  choice("Alignment", "reader:align_justify", "Justified", "reader:align_left", "Left", cfg.readerJustify);
  choice("Page", "reader:page_light", "Light", "reader:page_dark", "Dark", !cfg.readerDarkPage);
}

void App::renderReaderContents(const BookEntry& b) {
  hits_.add("reader:noop", {0, 0, Canvas::WIDTH, Canvas::HEIGHT});
  canvas_.drawIcon(IconKind::Close, 52, 52, 28, color::BLACK);
  hits_.add("reader:close_panel", {0, 0, 120, 104});
  fonts_.drawText(canvas_, 118, (104 - fonts_.lineHeight(FontStyle::SansBold, 28)) / 2, b.title,
                  {FontStyle::SansBold, 28, color::BLACK, TextAlign::Left, Canvas::WIDTH - 158});
  const int tabW = (Canvas::WIDTH - 64 - 16) / 2;
  ui::drawButton(canvas_, fonts_, hits_, "reader:tab_contents", 32, 112, tabW, 76, "Contents",
                 !contentsShowBookmarks_, IconKind::Book, false, 25, 14);
  ui::drawButton(canvas_, fonts_, hits_, "reader:tab_bookmarks", 32 + tabW + 16, 112, tabW, 76,
                 "Bookmarks (" + std::to_string(b.bookmarks.size()) + ")", contentsShowBookmarks_, IconKind::Book, false, 25, 14);

  const int rows = readerContentsRows(b);
  const int pages = std::max(1, (rows + kContentsRows - 1) / kContentsRows);
  const int pg = std::clamp(contentsPage_, 0, pages - 1);
  if (rows == 0) {
    fonts_.drawWrappedText(canvas_, 100, 520, Canvas::WIDTH - 200, 240,
                           contentsShowBookmarks_
                               ? "No bookmarks yet. Tap the top right corner of a page to add one."
                               : "This book has no table of contents.",
                           {FontStyle::SansRegular, 27, color::INK_MUTED, TextAlign::Center, 0, 12});
  }

  constexpr int kRowH = 100;
  int y = 206;
  const int current = contentsShowBookmarks_ ? -1 : tocIndexAt(b, b.currentChapter, b.currentOffset);
  for (int i = pg * kContentsRows; i < std::min(rows, (pg + 1) * kContentsRows); ++i) {
    const size_t idx = static_cast<size_t>(i);
    const int chapter = contentsShowBookmarks_ ? b.bookmarks[idx].chapter : b.toc[idx].chapter;
    const uint32_t offset = contentsShowBookmarks_ ? b.bookmarks[idx].offset : b.toc[idx].offset;
    const std::string pct = std::to_string(percentLabel(bookPercentAt(b, chapter, offset))) + "%";
    hits_.add("reader:goto:" + std::to_string(i), {0, y, Canvas::WIDTH, kRowH});
    if (contentsShowBookmarks_) {
      const int toc = tocIndexAt(b, chapter, offset);
      fonts_.drawText(canvas_, 40, y + 8, b.bookmarks[idx].snippet,
                      {FontStyle::SerifRegular, 32, color::BLACK, TextAlign::Left, Canvas::WIDTH - 180});
      fonts_.drawText(canvas_, 40, y + 56,
                      pct + "  •  " + (toc >= 0 ? b.toc[static_cast<size_t>(toc)].title : b.title),
                      {FontStyle::SansRegular, 20, color::INK_MUTED, TextAlign::Left, Canvas::WIDTH - 180});
      canvas_.drawIcon(IconKind::Close, Canvas::WIDTH - 62, y + kRowH / 2, 24, color::INK_MUTED);
      hits_.add("reader:unmark:" + std::to_string(i), {Canvas::WIDTH - 120, y, 120, kRowH});
    } else {
      const int inset = 40 + std::min(b.toc[idx].depth, 4) * 44;
      const FontStyle st = i == current ? FontStyle::SansBold : FontStyle::SansRegular;
      const int ty = y + (kRowH - fonts_.lineHeight(st, 26)) / 2;
      if (i == current) canvas_.fillRect(0, y + 14, 10, kRowH - 28, color::BLACK);
      fonts_.drawText(canvas_, inset, ty, b.toc[idx].title,
                      {st, 26, color::BLACK, TextAlign::Left, Canvas::WIDTH - 170 - inset});
      fonts_.drawText(canvas_, Canvas::WIDTH - 150, ty, pct, {st, 24, color::INK_MUTED, TextAlign::Right, 110});
    }
    canvas_.drawLine(40, y + kRowH - 1, Canvas::WIDTH - 40, y + kRowH - 1, color::BORDER_LIGHT, 1);
    y += kRowH;
  }

  if (pages > 1) {
    const int by = Canvas::HEIGHT - 116;
    ui::drawButton(canvas_, fonts_, hits_, "reader:list_prev", 32, by, 220, 84, "Previous", false, IconKind::Back, false, 24, 14);
    fonts_.drawText(canvas_, Canvas::WIDTH / 2, by + (84 - fonts_.lineHeight(FontStyle::SansBold, 24)) / 2,
                    std::to_string(pg + 1) + " / " + std::to_string(pages),
                    {FontStyle::SansBold, 24, color::BLACK, TextAlign::Center, 0});
    ui::drawButton(canvas_, fonts_, hits_, "reader:list_next", Canvas::WIDTH - 252, by, 220, 84, "Next", false,
                   IconKind::ChevronRight, false, 24, 14);
  }
}

void App::renderReaderSplit(const BookEntry& b, const SystemInfo& sys) {
  const int dividerY = splitDividerY(splitMode_);
  hits_.add("reader:prev_page", {0, 90, Canvas::WIDTH * 30 / 100, dividerY - 100});
  hits_.add("reader:next_page", {Canvas::WIDTH * 70 / 100, 90, Canvas::WIDTH * 30 / 100, dividerY - 100});

  canvas_.drawLine(24, 83, Canvas::WIDTH - 24, 83, color::BORDER_LIGHT, 2);
  canvas_.drawIcon(IconKind::Close, 48, 42, 26, color::BLACK);
  hits_.add("reader:split_close", {0, 0, 110, 84});
  const int indLeft = ui::drawSystemIndicators(canvas_, fonts_, Canvas::WIDTH - 24, 42, sys, 22);
  hits_.add("__quick_settings", {indLeft - 16, 0, Canvas::WIDTH - indLeft + 16, 84});
  fonts_.drawText(canvas_, 110, (84 - fonts_.lineHeight(FontStyle::SansBold, 26)) / 2, b.title,
                  {FontStyle::SansBold, 26, color::BLACK, TextAlign::Left, indLeft - 40 - 110});

  const BookChapter& ch = b.chapters[static_cast<size_t>(b.currentChapter)];
  const ReaderPage& page = readerPages_[static_cast<size_t>(readerPageIndex(b))];
  fonts_.drawText(canvas_, 52, 98, ch.title,
                  {FontStyle::SansBold, 23, color::INK_MUTED, TextAlign::Center, Canvas::WIDTH - 104});

  const int count = static_cast<int>(page.lines.size());
  const int hlTo = std::min(count - 1, 4);
  int badgeLine = -1;
  for (int k = 1; k <= hlTo && badgeLine < 0; ++k) {
    if (lineRight(page.lines[static_cast<size_t>(k)]) + 74 <= Canvas::WIDTH - 108) badgeLine = k;
  }
  for (int i = 0; i < count; ++i) {
    const LayoutLine& line = page.lines[static_cast<size_t>(i)];
    const int y = kSplitTextTop + line.y;
    if (i >= 1 && i <= hlTo) {
      canvas_.fillRect(48, y, Canvas::WIDTH - 96, line.h - 2, color::SURFACE);
      canvas_.drawLine(52, y + line.h - 3, Canvas::WIDTH - 60, y + line.h - 3, color::INK_MUTED, 2);
    }
    drawPageLine(canvas_, fonts_, ch.text, line, 54, y);
    if (i == badgeLine) {
      const int bx = 54 + lineRight(line) + 12, by = y + (line.h - 34) / 2;
      canvas_.fillRoundedRect(bx, by, 54, 34, 9, color::BLACK);
      fonts_.drawText(canvas_, bx + 8, by + 5, "✦1", {FontStyle::SansBold, 20, color::WHITE, TextAlign::Left, 0});
    }
  }
  for (const auto& img : page.images) drawReaderImage(b, img, 54, kSplitTextTop);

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

}  // namespace clara
