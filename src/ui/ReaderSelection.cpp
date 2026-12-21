// Selecting text in the reader: dictionary, highlights and notes.
#include "App.h"
#include "core/Dictionary.h"
#include "ui/ReaderParts.h"
#include "ui/UiChrome.h"

#include <algorithm>
#include <cstdlib>

namespace clara {

namespace {

uint32_t codePointAt(const std::string& s, uint32_t& i, uint32_t end) {
  const unsigned char c = static_cast<unsigned char>(s[i++]);
  if (c < 0x80) return c;
  int more = (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : 0;
  uint32_t cp = c & (0x3Fu >> more);
  while (more-- > 0 && i < end) cp = (cp << 6) | (static_cast<unsigned char>(s[i++]) & 0x3Fu);
  return cp;
}

int widthUpTo(const FontEngine& fonts, const std::string& text, const LayoutWord& w, uint32_t end) {
  int x = 0;
  for (uint32_t i = w.start; i < std::min(end, w.end);) x += fonts.glyphAdvance(w.style, w.sizePx, codePointAt(text, i, w.end));
  return x;
}

int countWords(const std::string& s) {
  int n = 0;
  bool in = false;
  for (char c : s) {
    if (c != ' ' && !in) ++n;
    in = c != ' ';
  }
  return n;
}

}  // namespace

bool App::readerWordAt(const BookEntry& b, int x, int y, bool nearest, uint32_t& start, uint32_t& end) const {
  if (readerPages_.empty()) return false;
  const std::string& text = b.chapters[static_cast<size_t>(b.currentChapter)].text;
  const ReaderPage& page = readerPages_[static_cast<size_t>(readerPageIndex(b))];
  x -= store_.config().readerMargin;

  const LayoutLine* line = nullptr;
  for (size_t i = 0; i < page.lines.size(); ++i) {
    if (page.lines[i].words.empty()) continue;
    const int top = readerLineY(page, i);
    if (nearest) {
      if (line && y < top) break;
      line = &page.lines[i];
    } else if (y >= top && y < top + page.lines[i].h) {
      line = &page.lines[i];
      break;
    }
  }
  if (!line) return false;

  const LayoutWord* word = nullptr;
  int best = 0;
  for (const auto& w : line->words) {
    const int gap = std::max({0, w.x - x, x - (w.x + w.w)});
    if (!word || gap < best) {
      word = &w;
      best = gap;
    }
  }
  if (!nearest && best > 40) return false;

  // The character under the finger, then the whole word around it.
  uint32_t at = word->start;
  int cx = word->x;
  for (uint32_t i = word->start; i < word->end;) {
    at = i;
    cx += fonts_.glyphAdvance(word->style, word->sizePx, codePointAt(text, i, word->end));
    if (x < cx) break;
  }
  for (uint32_t i = at;; --i) {
    if (wordAround(text, i, start, end)) return true;
    if (i == word->start) break;
  }
  for (uint32_t i = at; i < word->end; ++i) {
    if (wordAround(text, i, start, end)) return true;
  }
  start = word->start;  // punctuation on its own
  end = word->end;
  return true;
}

std::vector<Rect> App::readerTextRects(const BookEntry& b, uint32_t start, uint32_t end) const {
  std::vector<Rect> out;
  const std::string& text = b.chapters[static_cast<size_t>(b.currentChapter)].text;
  const ReaderPage& page = readerPages_[static_cast<size_t>(readerPageIndex(b))];
  const int left = store_.config().readerMargin;
  for (size_t i = 0; i < page.lines.size(); ++i) {
    const LayoutLine& line = page.lines[i];
    int x0 = -1, x1 = -1;
    for (const auto& w : line.words) {
      if (w.end <= start || w.start >= end) continue;
      if (x0 < 0) x0 = w.x + (start > w.start ? widthUpTo(fonts_, text, w, start) : 0);
      x1 = w.x + (end < w.end ? widthUpTo(fonts_, text, w, end) : w.w);
    }
    if (x1 > x0 && x0 >= 0) out.push_back({left + x0 - 3, readerLineY(page, i), x1 - x0 + 6, line.h});
  }
  return out;
}

// A note, a definition for a single word, or nothing.
void App::describeSelection(const BookEntry& b) {
  const std::string text =
      plainRange(b.chapters[static_cast<size_t>(b.currentChapter)].text, selection_.start, selection_.end);
  const int words = countWords(text);
  selection_.expanded = false;
  selection_.body.clear();
  selection_.title = words > 6 ? std::to_string(words) + " words selected" : "“" + text + "”";
  if (selection_.highlight >= 0) {
    const std::string& note = b.highlights[static_cast<size_t>(selection_.highlight)].note;
    selection_.title = note.empty() ? "Highlight" : "Your note";
    selection_.body = note;
    if (!note.empty()) return;
  }
  std::string head, definition;
  if (words <= 4 && lookupWord(text, head, definition)) {
    selection_.title = head;
    selection_.body = definition;
  } else if (words == 1) {
    selection_.body = "This word is not in the English dictionary. Tap Ask Clara for its meaning.";
  }
}

bool App::startReaderSelection(int x, int y) {
  if (screen_ != ScreenId::Reader || splitMode_ != 0) return false;
  if (readerPanel_ != ReaderPanel::None && readerPanel_ != ReaderPanel::Selection) return false;
  BookEntry* b = library_.findById(activeBookId_);
  if (!b || b->isImageBook) return false;
  ensureReaderPagination();
  // Not through the panel of an earlier selection.
  if (readerPanel_ == ReaderPanel::Selection && hits_.hitTest(x, y) != "reader:close_panel") return true;
  uint32_t start = 0, end = 0;
  if (b->chapters.empty() || !readerWordAt(*b, x, y, false, start, end)) return false;
  selection_ = {};
  selection_.start = selection_.anchorStart = start;
  selection_.end = selection_.anchorEnd = end;
  readerPanel_ = ReaderPanel::Selection;
  describeSelection(*b);
  triggerRedraw(RefreshHint::GrayPartial);
  return true;
}

bool App::handleSelectionGesture(BookEntry& b, const InputEvent& ev) {
  const bool move = ev.type == InputEvent::DragMove;
  const bool done = ev.type == InputEvent::DragEnd || ev.type == InputEvent::SwipeLeft || ev.type == InputEvent::SwipeRight ||
                    ev.type == InputEvent::SwipeUp || ev.type == InputEvent::SwipeDown;
  if (!move && !done) return false;
  if (!selection_.dragging) {
    // Not on the panel. The page may not have been drawn with it yet.
    const std::string under = hits_.hitTest(ev.startX, ev.startY);
    if (under == "reader:noop" || under.rfind("reader:sel_", 0) == 0) return true;
    // The end closest to the finger moves; the word at the other end stays.
    uint32_t s = 0, e = 0;
    if (!readerWordAt(b, ev.startX, ev.startY, true, s, e)) return true;
    const bool moveStart = s < selection_.start + (selection_.end - selection_.start) / 2 && e < selection_.end;
    const std::string& text = b.chapters[static_cast<size_t>(b.currentChapter)].text;
    uint32_t as = selection_.start, ae = selection_.end;
    if (moveStart) wordAround(text, selection_.end - 1, as, ae);
    else wordAround(text, selection_.start, as, ae);
    selection_.anchorStart = std::max(as, selection_.start);
    selection_.anchorEnd = std::min(ae, selection_.end);
    selection_.highlight = -1;
    selection_.dragging = true;
  }
  uint32_t s = 0, e = 0;
  bool changed = false;
  if (readerWordAt(b, ev.x, ev.y, true, s, e)) {
    const uint32_t ns = std::min(s, selection_.anchorStart), ne = std::max(e, selection_.anchorEnd);
    changed = ns != selection_.start || ne != selection_.end;
    selection_.start = ns;
    selection_.end = ne;
  }
  if (done) {
    selection_.dragging = false;
    describeSelection(b);
    triggerRedraw(RefreshHint::GrayPartial);
  } else if (changed) {
    triggerRedraw(RefreshHint::FastPartial);
  }
  return true;
}

// Saves the selection, taking in any highlights it touches. Returns its index.
int App::saveSelectionAsHighlight(BookEntry& b) {
  if (selection_.highlight >= 0) return selection_.highlight;
  Highlight h{b.currentChapter, selection_.start, selection_.end, "", ""};
  auto& all = b.highlights;
  for (size_t i = 0; i < all.size();) {
    if (all[i].chapter == h.chapter && all[i].start < h.end && all[i].end > h.start) {
      h.start = std::min(h.start, all[i].start);
      h.end = std::max(h.end, all[i].end);
      if (!all[i].note.empty()) h.note += (h.note.empty() ? "" : "\n") + all[i].note;
      all.erase(all.begin() + static_cast<std::ptrdiff_t>(i));
    } else {
      ++i;
    }
  }
  h.text = plainRange(b.chapters[static_cast<size_t>(h.chapter)].text, h.start, h.end);
  const auto at = std::find_if(all.begin(), all.end(), [&](const Highlight& o) {
    return o.chapter > h.chapter || (o.chapter == h.chapter && o.start > h.start);
  });
  const int idx = static_cast<int>(at - all.begin());
  all.insert(at, std::move(h));
  library_.saveProgress();
  return idx;
}

bool App::handleSelectionHit(BookEntry& b, const std::string& id) {
  if (id.rfind("reader:hl:", 0) == 0) {
    const size_t i = static_cast<size_t>(std::atoi(id.c_str() + 10));
    if (i >= b.highlights.size()) return true;
    selection_ = {};
    selection_.start = selection_.anchorStart = b.highlights[i].start;
    selection_.end = selection_.anchorEnd = b.highlights[i].end;
    selection_.highlight = static_cast<int>(i);
    readerPanel_ = ReaderPanel::Selection;
    describeSelection(b);
    triggerRedraw(RefreshHint::GrayPartial);
    return true;
  }
  if (readerPanel_ != ReaderPanel::Selection || id.rfind("reader:sel_", 0) != 0) return false;

  if (id == "reader:sel_more") {
    selection_.expanded = !selection_.expanded;
    triggerRedraw(RefreshHint::GrayPartial);
    return true;
  }
  if (id == "reader:sel_highlight") {
    if (selection_.highlight >= 0) {
      b.highlights.erase(b.highlights.begin() + selection_.highlight);
      library_.saveProgress();
    } else {
      saveSelectionAsHighlight(b);
    }
    readerPanel_ = ReaderPanel::None;
    triggerRedraw(RefreshHint::GrayPartial);
    return true;
  }
  if (id == "reader:sel_note") {
    const std::string before =
        selection_.highlight >= 0 ? b.highlights[static_cast<size_t>(selection_.highlight)].note : std::string();
    openKeyboard("Note", before, [this, before](const std::string& note) {
      BookEntry* book = library_.findById(activeBookId_);
      if (!book || readerPanel_ != ReaderPanel::Selection) return;
      readerPanel_ = ReaderPanel::None;
      triggerRedraw(RefreshHint::GrayPartial);
      if (note.empty() && before.empty()) return;
      const size_t i = static_cast<size_t>(saveSelectionAsHighlight(*book));
      std::string& target = book->highlights[i].note;
      // Notes of highlights that were just joined to this one stay.
      target = selection_.highlight >= 0 || target.empty() ? note : target + "\n" + note;
      library_.saveProgress();
    });
    return true;
  }
  const std::string text = plainRange(b.chapters[static_cast<size_t>(b.currentChapter)].text, selection_.start, selection_.end);
  if (id == "reader:sel_search") {
    searchQuery_ = text;
    searchBookId_ = b.id;
    searchResults_ = searchBook(b, text);
    readerList_ = ReaderList::Results;
    contentsPage_ = 0;
    readerPanel_ = ReaderPanel::List;
    triggerRedraw(RefreshHint::GrayPartial);
    return true;
  }
  if (id == "reader:sel_ask") {
    const std::string passage = currentReadingPassage();
    auto reply = std::make_shared<std::string>();
    runAsync("✦ Asking Clara AI...", [this, text, passage, reply]() {
      std::string citation;
      bool cloud = false;
      *reply = ai_.chatQuery("In a few plain sentences, explain what this means on the current page: \"" + text + "\"",
                             passage, citation, cloud);
    }, [this, reply]() {
      selection_.title = "Clara AI";
      selection_.body = *reply;
      selection_.expanded = true;
    });
    return true;
  }
  return true;
}

void App::copyHighlightsToNotebook(const BookEntry& b) {
  const std::string title = "Highlights - " + b.title;
  std::string existing;
  for (const auto& n : store_.notes()) {
    if (n.title == title) existing = n.body;
  }
  // Only what isn't there yet, so edits in the Notebook survive.
  std::string added;
  int count = 0;
  for (const auto& h : b.highlights) {
    std::string entry = "> " + h.text;
    if (!h.note.empty()) entry += "\n\n**Note:** " + h.note;
    if (existing.find(entry) != std::string::npos) continue;
    added += (added.empty() ? "" : "\n\n") + entry;
    ++count;
  }
  if (count > 0) store_.createOrUpdateNote("", title, added, true);
  showToast(count == 0 ? "Already in the Notebook" : "Copied " + std::to_string(count) + (count == 1 ? " highlight" : " highlights"));
}

void App::renderReaderSelection(const BookEntry& b) {
  constexpr int kPad = 40, kButtonH = 88;
  const TextOptions body{FontStyle::SansRegular, 26, color::INK_BODY, TextAlign::Left, 0, 8};
  const int bodyW = Canvas::WIDTH - 2 * kPad;
  int bodyH = 0;
  bool more = false;
  if (!selection_.body.empty()) {
    const auto full = fonts_.drawWrappedText(canvas_, 0, 0, bodyW, 0, selection_.body, body, true);
    const int limit = selection_.expanded ? 860 : 270;
    bodyH = std::min(full.endY + 8, limit);
    more = !selection_.expanded && full.endY + 8 > limit;
  }
  const int h = 84 + bodyH + (bodyH > 0 ? 20 : 0) + kButtonH + 32;

  // At the bottom, or at the top when it would cover the selected text.
  int lowest = 0;
  for (const Rect& r : readerTextRects(b, selection_.start, selection_.end)) lowest = std::max(lowest, r.y + r.h);
  const bool atTop = lowest > Canvas::HEIGHT - h;
  const int top = atTop ? 0 : Canvas::HEIGHT - h;
  canvas_.fillRect(0, top, Canvas::WIDTH, h, color::WHITE);
  canvas_.fillRect(0, atTop ? h - 2 : top, Canvas::WIDTH, 2, color::BLACK);
  hits_.add("reader:noop", {0, top, Canvas::WIDTH, h});

  fonts_.drawText(canvas_, kPad, top + 24, selection_.title,
                  {FontStyle::SerifBold, 34, color::BLACK, TextAlign::Left, Canvas::WIDTH - kPad - (more ? 330 : 130)});
  canvas_.drawIcon(IconKind::Close, Canvas::WIDTH - 56, top + 44, 26, color::BLACK);
  hits_.add("reader:close_panel", {Canvas::WIDTH - 110, top, 110, 88});
  int y = top + 84;
  if (bodyH > 0) {
    fonts_.drawWrappedText(canvas_, kPad, y, bodyW, bodyH, selection_.body, body);
    if (more) {
      ui::drawButton(canvas_, fonts_, hits_, "reader:sel_more", Canvas::WIDTH - 300, top + 14, 170, 60, "More", false,
                     IconKind::ChevronDown, false, 23, 14);
      hits_.add("reader:sel_more", {0, y, Canvas::WIDTH, bodyH});
    }
    y += bodyH + 20;
  }
  const bool saved = selection_.highlight >= 0;
  const bool hasNote = saved && !b.highlights[static_cast<size_t>(selection_.highlight)].note.empty();
  const int w = (Canvas::WIDTH - 64 - 48) / 4;
  ui::drawButton(canvas_, fonts_, hits_, "reader:sel_highlight", 32, y, w, kButtonH, saved ? "Remove" : "Highlight", !saved,
                 IconKind::Annotate, false, 25, 16);
  ui::drawButton(canvas_, fonts_, hits_, "reader:sel_note", 32 + w + 16, y, w, kButtonH, hasNote ? "Edit note" : "Add note",
                 false, IconKind::Annotate, false, 25, 16);
  ui::drawButton(canvas_, fonts_, hits_, "reader:sel_search", 32 + 2 * (w + 16), y, w, kButtonH, "Search", false,
                 IconKind::Search, true, 25, 16);
  ui::drawButton(canvas_, fonts_, hits_, "reader:sel_ask", 32 + 3 * (w + 16), y, w, kButtonH, "✦ Ask Clara", false,
                 IconKind::Sparkle, false, 25, 16);
}

}  // namespace clara
