#include "gfx/PageLayout.h"

#include <algorithm>

namespace clara {

namespace {

uint32_t decodeAt(const std::string& s, uint32_t& i, uint32_t end) {
  const unsigned char c = static_cast<unsigned char>(s[i++]);
  if (c < 0x80) return c;
  int more = (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : 0;
  if (more == 0) return '?';
  uint32_t cp = c & (0x3Fu >> more);
  while (more-- > 0 && i < end) cp = (cp << 6) | (static_cast<unsigned char>(s[i++]) & 0x3Fu);
  return cp;
}

bool isIdeograph(uint32_t cp) {
  return (cp >= 0x2E80 && cp < 0xA000) || (cp >= 0xAC00 && cp < 0xD7B0) || (cp >= 0xF900 && cp < 0xFB00) ||
         (cp >= 0xFF00 && cp < 0xFFEF) || cp >= 0x20000;
}

// CJK closing punctuation and small kana stay with the character before them.
bool noBreakBefore(uint32_t cp) {
  switch (cp) {
    case 0x3001: case 0x3002: case 0x300D: case 0x300F: case 0x3011: case 0x3015: case 0xFF09:
    case 0xFF0C: case 0xFF0E: case 0xFF01: case 0xFF1F: case 0xFF1A: case 0xFF1B: case 0x30FC:
      return true;
    default:
      return false;
  }
}

// Same-style text that is never split across lines.
struct Piece {
  uint32_t start = 0;
  uint32_t end = 0;
  int w = 0;
  int spaceBefore = 0;
  bool canBreak = false;   // a line may start here
  bool newLine = false;    // a line must start here
  uint8_t style = 0;
};

class Layouter {
 public:
  Layouter(const std::string& text, const std::vector<TextSpan>& spans, const FontEngine& fonts,
           const PageStyle& style, const ImageSizeFn& imageSize)
      : text_(text), spans_(spans), fonts_(fonts), style_(style), imageSize_(imageSize) {
    pages_.push_back({});
  }

  std::vector<ReaderPage> run(const std::vector<TextBlock>& blocks) {
    for (size_t i = 0; i < blocks.size(); ++i) {
      const TextBlock& b = blocks[i];
      if (b.kind == BlockKind::Image) placeImage(b, blocks.size() == 1);
      else if (b.kind == BlockKind::Rule) placeRule(b);
      else placeText(b);
    }
    if (pages_.size() > 1 && pageEmpty()) pages_.pop_back();
    pages_.front().start = 0;
    for (size_t i = 0; i + 1 < pages_.size(); ++i) pages_[i].end = pages_[i + 1].start;
    pages_.back().end = static_cast<uint32_t>(text_.size());
    return std::move(pages_);
  }

 private:
  const std::string& text_;
  const std::vector<TextSpan>& spans_;
  const FontEngine& fonts_;
  const PageStyle& style_;
  const ImageSizeFn& imageSize_;
  std::vector<ReaderPage> pages_;
  size_t spanIdx_ = 0;
  int y_ = 0;

  bool pageEmpty() const {
    const ReaderPage& p = pages_.back();
    return p.lines.empty() && p.images.empty() && p.rules.empty();
  }

  void newPage(uint32_t offset) {
    pages_.push_back({});
    pages_.back().start = offset;
    y_ = 0;
  }

  int gap(const TextBlock& b) const { return pageEmpty() ? 0 : b.gapBefore * style_.fontPx / 10; }

  uint8_t styleAt(uint32_t offset) {
    while (spanIdx_ < spans_.size() && spans_[spanIdx_].end <= offset) ++spanIdx_;
    if (spanIdx_ < spans_.size() && spans_[spanIdx_].start <= offset) return spans_[spanIdx_].style;
    return 0;
  }

  static FontStyle faceFor(uint8_t style) {
    if (style & kSpanBold) return FontStyle::SerifBold;
    return (style & kSpanItalic) ? FontStyle::SerifItalic : FontStyle::SerifRegular;
  }
  static int sizeFor(uint8_t style, int basePx) {
    return (style & (kSpanSuper | kSpanSub)) ? std::max(14, basePx * 65 / 100) : basePx;
  }

  std::vector<Piece> split(const TextBlock& b, int basePx, int maxW) {
    std::vector<Piece> out;
    Piece cur;
    bool open = false;
    int space = 0;
    bool breakNext = true, lineNext = false;
    uint32_t prev = 0;
    auto close = [&]() {
      if (open) out.push_back(cur);
      open = false;
    };
    for (uint32_t i = b.start; i < b.end;) {
      const uint32_t at = i;
      const uint8_t st = styleAt(at);
      const uint32_t cp = decodeAt(text_, i, b.end);
      if (cp == ' ' || cp == '\t' || cp == '\r' || cp == '\n') {
        close();
        if (cp == '\n') {
          lineNext = true;
          space = 0;
        } else if (!lineNext) {
          space = fonts_.glyphAdvance(faceFor(st), sizeFor(st, basePx), ' ');
        }
        breakNext = true;
        prev = cp;
        continue;
      }
      if (cp == 0x200B) {
        close();
        breakNext = true;
        continue;
      }
      if ((isIdeograph(cp) || isIdeograph(prev)) && !noBreakBefore(cp) && prev != 0) {
        close();
        breakNext = true;
      }
      const int adv = fonts_.glyphAdvance(faceFor(st), sizeFor(st, basePx), cp);
      if (open && cur.style != st) close();
      // A word wider than the whole line is cut wherever it has to be.
      if (open && cur.w + adv > maxW) {
        close();
        breakNext = true;
      }
      if (!open) {
        cur = Piece{at, at, 0, space, breakNext, lineNext, st};
        space = 0;
        breakNext = lineNext = false;
        open = true;
      }
      cur.w += adv;
      cur.end = i;
      const bool wordBefore = prev != 0 && prev != ' ' && prev != '\n';
      if (wordBefore && (cp == '-' || cp == 0x2010 || cp == 0x2013 || cp == 0x2014 || cp == '/')) {
        close();
        breakNext = true;
      }
      prev = cp;
    }
    close();
    return out;
  }

  void placeText(const TextBlock& b) {
    static constexpr int kHeadingPct[7] = {100, 150, 135, 120, 110, 105, 100};
    const bool heading = b.kind == BlockKind::Heading;
    const int basePx = heading ? style_.fontPx * kHeadingPct[std::min<int>(b.level, 6)] / 100 : style_.fontPx;
    const int inset = std::min(b.inset * style_.fontPx, style_.width / 4);
    const int maxW = style_.width - inset * (b.align == BlockAlign::Center ? 2 : 1);
    const int indent = b.firstLineIndent ? style_.fontPx * 13 / 10 : 0;
    const int spacing = heading ? std::min(style_.lineSpacingPct, 120) : style_.lineSpacingPct;
    const int natural = fonts_.lineHeight(FontStyle::SerifRegular, basePx);
    const int lineH = std::max(natural, natural * spacing / 100);
    const int lead = (lineH - natural) / 2;
    const int baseAscent = fonts_.ascent(FontStyle::SerifRegular, basePx);

    const std::vector<Piece> pieces = split(b, basePx, maxW - indent);
    std::vector<LayoutLine> lines;
    size_t i = 0;
    while (i < pieces.size()) {
      const int avail = maxW - (lines.empty() ? indent : 0);
      int w = 0;
      size_t e = i, lastBreak = i;
      while (e < pieces.size()) {
        const Piece& p = pieces[e];
        if (e > i && p.newLine) break;
        if (e > i && p.canBreak) lastBreak = e;
        const int add = p.w + (e > i ? p.spaceBefore : 0);
        if (e > i && w + add > avail) {
          if (lastBreak > i) e = lastBreak;
          break;
        }
        w += add;
        ++e;
      }
      w = 0;
      int gaps = 0;
      for (size_t k = i; k < e; ++k) {
        w += pieces[k].w + (k > i ? pieces[k].spaceBefore : 0);
        gaps += k > i && pieces[k].spaceBefore > 0;
      }

      const bool lastLine = e >= pieces.size() || pieces[e].newLine;
      const int slack = std::max(0, avail - w);
      int x = inset + (lines.empty() ? indent : 0);
      if (b.align == BlockAlign::Center) x += slack / 2;
      else if (b.align == BlockAlign::Right) x += slack;
      // Very loose lines (a long word pushed to the next line) read better unstretched.
      const bool stretch = style_.justify && b.align == BlockAlign::Auto && !heading && !lastLine && gaps > 0 &&
                           slack <= gaps * style_.fontPx * 9 / 10;

      LayoutLine line;
      line.h = lineH;
      line.start = pieces[i].start;
      line.end = pieces[e - 1].end;
      int seen = 0;
      for (size_t k = i; k < e; ++k) {
        const Piece& p = pieces[k];
        if (k > i) {
          x += p.spaceBefore;
          if (stretch && p.spaceBefore > 0) {
            x += slack * (seen + 1) / gaps - slack * seen / gaps;
            ++seen;
          }
        }
        LayoutWord word;
        word.style = faceFor(p.style);
        word.sizePx = sizeFor(p.style, basePx);
        word.x = x;
        word.w = p.w;
        word.y = lead + baseAscent - fonts_.ascent(word.style, word.sizePx);
        if (p.style & kSpanSuper) word.y -= basePx * 32 / 100;
        if (p.style & kSpanSub) word.y += basePx * 14 / 100;
        word.start = p.start;
        word.end = p.end;
        x += p.w;
        line.words.push_back(word);
      }
      lines.push_back(std::move(line));
      i = e;
    }
    if (lines.empty()) return;

    const int total = static_cast<int>(lines.size());
    int top = gap(b);
    // A heading never sits alone at the bottom of a page.
    if (heading && y_ > 0 && y_ + top + total * lineH + 3 * style_.fontPx * 2 > style_.height) {
      newPage(b.start);
      top = 0;
    }
    y_ += top;
    for (int k = 0; k < total; ++k) {
      const int fit = (style_.height - y_) / lineH;
      const int left = total - k;
      bool brk = fit < 1;
      if (total > 2 && !heading) {
        if (k == 0 && fit == 1) brk = true;             // don't leave a first line behind
        if (left == 2 && fit == 1 && k > 1) brk = true; // don't push a last line over alone
      }
      if (brk && !pageEmpty()) newPage(lines[static_cast<size_t>(k)].start);
      LayoutLine& line = lines[static_cast<size_t>(k)];
      line.y = y_;
      y_ += lineH;
      pages_.back().lines.push_back(std::move(line));
    }
  }

  void placeImage(const TextBlock& b, bool alone) {
    int w = 0, h = 0;
    if (!imageSize_ || !imageSize_(b.image, w, h)) return;
    // Book pictures are sized for ~100 dpi screens; covers and plates fill the page.
    double scale = std::min(static_cast<double>(style_.width) / w, static_cast<double>(style_.height) / h);
    if (!alone) scale = std::min(scale, 2.0);
    const int dw = std::max(1, static_cast<int>(w * scale));
    const int dh = std::max(1, static_cast<int>(h * scale));
    int top = pageEmpty() ? 0 : style_.fontPx;
    if (!pageEmpty() && y_ + top + dh > style_.height) {
      newPage(b.start);
      top = 0;
    }
    if (alone) top = (style_.height - dh) / 2;
    y_ += top;
    pages_.back().images.push_back({{(style_.width - dw) / 2, y_, dw, dh}, b.image});
    y_ += dh;
  }

  void placeRule(const TextBlock& b) {
    const int pad = style_.fontPx;
    if (pageEmpty()) return;
    if (y_ + pad * 2 > style_.height) {
      newPage(b.start);
      return;
    }
    y_ += pad;
    pages_.back().rules.push_back(y_);
    y_ += pad / 2;
  }
};

}  // namespace

std::vector<ReaderPage> layoutPages(const std::string& text, const std::vector<TextBlock>& blocks,
                                    const std::vector<TextSpan>& spans, const FontEngine& fonts,
                                    const PageStyle& style, const ImageSizeFn& imageSize) {
  return Layouter(text, spans, fonts, style, imageSize).run(blocks);
}

int pageForOffset(const std::vector<ReaderPage>& pages, uint32_t offset) {
  auto it = std::upper_bound(pages.begin(), pages.end(), offset,
                             [](uint32_t off, const ReaderPage& p) { return off < p.start; });
  return std::max(0, static_cast<int>(it - pages.begin()) - 1);
}

}  // namespace clara
