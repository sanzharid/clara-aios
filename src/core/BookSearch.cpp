#include "core/BookSearch.h"

#include <algorithm>

namespace clara {

namespace {

uint32_t nextChar(const std::string& s, size_t& i) {
  const unsigned char c = static_cast<unsigned char>(s[i++]);
  if (c < 0x80) return c;
  int more = (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : 0;
  uint32_t cp = c & (0x3Fu >> more);
  while (more-- > 0 && i < s.size()) cp = (cp << 6) | (static_cast<unsigned char>(s[i++]) & 0x3Fu);
  return cp;
}

size_t charStart(const std::string& s, size_t i) {
  i = std::min(i, s.size());
  while (i > 0 && i < s.size() && (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) --i;
  return i;
}

void append(std::string& out, uint32_t cp) {
  if (cp < 0x80) {
    out.push_back(static_cast<char>(cp));
  } else if (cp < 0x800) {
    out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else if (cp < 0x10000) {
    out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else {
    out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  }
}

// 0 for characters that don't count, such as soft hyphens.
uint32_t foldChar(uint32_t cp) {
  if (cp < 0x80) return cp >= 'A' && cp <= 'Z' ? cp + 32 : (cp == '\n' || cp == '\t' || cp == '\r') ? ' ' : cp;
  if (cp == 0xAD || (cp >= 0x200B && cp <= 0x200D) || (cp >= 0x300 && cp <= 0x36F) || cp == 0xFFFC) return 0;
  if (cp == 0xA0 || (cp >= 0x2000 && cp <= 0x200A) || cp == 0x202F) return ' ';
  if (cp == 0x2018 || cp == 0x2019 || cp == 0x02BC) return '\'';
  if (cp == 0x201C || cp == 0x201D || cp == 0x201E) return '"';
  if (cp == 0x2010 || cp == 0x2011) return '-';
  if (cp >= 0xC0 && cp <= 0xFF) {
    static constexpr char kPlain[] = "aaaaaa\1ceeeeiiii\1nooooo\1\1uuuuy\1\1aaaaaa\1ceeeeiiii\1nooooo\1\1uuuuy\1y";
    const char p = kPlain[cp - 0xC0];
    if (p != '\1') return static_cast<uint32_t>(p);
    return cp < 0xDF && cp != 0xD7 ? cp + 32 : cp;
  }
  if (cp >= 0x100 && cp <= 0x17F) {
    // Pairs of capital and small letters, except for two stretches that start on an odd code.
    const bool odd = (cp >= 0x139 && cp <= 0x148) || (cp >= 0x179 && cp <= 0x17E);
    if (cp == 0x130 || cp == 0x131) return 'i';
    if (cp == 0x178) return 'y';
    return odd ? ((cp & 1) ? cp + 1 : cp) : cp | 1;
  }
  if (cp >= 0x391 && cp <= 0x3A9) return cp + 32;
  if (cp >= 0x410 && cp <= 0x42F) return cp + 32;
  if (cp == 0x401 || cp == 0x451) return 0x435;  // Ё and Е are often mixed
  if (cp >= 0x400 && cp <= 0x40F) return cp + 80;
  if (cp >= 0x460 && cp <= 0x52F && !(cp >= 0x482 && cp <= 0x48A) && !(cp >= 0x4C0 && cp <= 0x4CF)) return cp | 1;
  return cp;
}

// Folds a text; from[i] is where the character that byte i came from starts.
std::string fold(const std::string& text, std::vector<uint32_t>* from) {
  std::string out;
  out.reserve(text.size());
  if (from) from->reserve(text.size() + 1);
  for (size_t i = 0; i < text.size();) {
    const uint32_t at = static_cast<uint32_t>(i);
    const uint32_t cp = foldChar(nextChar(text, i));
    if (cp == 0 || (cp == ' ' && (out.empty() || out.back() == ' '))) continue;
    append(out, cp);
    if (from) from->resize(out.size(), at);
  }
  if (from) from->push_back(static_cast<uint32_t>(text.size()));
  return out;
}

bool isWordChar(uint32_t cp) {
  if (cp < 0x80) return (cp >= '0' && cp <= '9') || (cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z');
  if (cp < 0xC0) return cp == 0xAD || cp == 0xAA || cp == 0xB5 || cp == 0xBA;
  return cp != 0xD7 && cp != 0xF7 && !(cp >= 0x2000 && cp <= 0x2BFF) && !(cp >= 0x3000 && cp <= 0x303F) &&
         !(cp >= 0xFF00 && cp <= 0xFF0F) && cp != 0xFFFC;
}

bool isIdeograph(uint32_t cp) { return (cp >= 0x3400 && cp <= 0x9FFF) || cp >= 0x20000; }

}  // namespace

std::string foldText(const std::string& text) {
  std::string out = fold(text, nullptr);
  while (!out.empty() && out.back() == ' ') out.pop_back();
  return out;
}

std::vector<TextMatch> searchBook(const BookEntry& book, const std::string& query, size_t limit) {
  std::vector<TextMatch> out;
  const std::string want = foldText(query);
  if (want.empty()) return out;
  for (size_t c = 0; c < book.chapters.size() && out.size() < limit; ++c) {
    const std::string& text = book.chapters[c].text;
    std::vector<uint32_t> from;
    const std::string folded = fold(text, &from);
    for (size_t p = folded.find(want); p != std::string::npos && out.size() < limit; p = folded.find(want, p + want.size())) {
      TextMatch m;
      m.chapter = static_cast<int>(c);
      m.start = from[p];
      size_t last = from[p + want.size() - 1];
      nextChar(text, last);
      m.end = static_cast<uint32_t>(last);

      // Whole words around it, from the same paragraph.
      size_t a = charStart(text, m.start > 36 ? m.start - 36 : 0);
      size_t b = charStart(text, m.end + 80);
      const size_t nl = m.start > 0 ? text.rfind('\n', m.start - 1) : std::string::npos;
      const size_t nlEnd = text.find('\n', m.end);
      const bool cutFront = a > 0 && (nl == std::string::npos || nl < a);
      if (!cutFront) a = nl == std::string::npos ? 0 : nl + 1;
      else if (const size_t sp = text.find(' ', a); sp != std::string::npos && sp < m.start) a = sp + 1;
      if (nlEnd != std::string::npos) b = std::min(b, nlEnd);
      m.snippet = (cutFront ? "…" : "") + text.substr(a, b - a);
      std::replace(m.snippet.begin(), m.snippet.end(), '\n', ' ');
      for (size_t i; (i = m.snippet.find(kImageChar)) != std::string::npos;) m.snippet.erase(i, 3);
      out.push_back(std::move(m));
    }
  }
  return out;
}

bool wordAround(const std::string& text, uint32_t at, uint32_t& start, uint32_t& end) {
  if (at >= text.size()) return false;
  size_t s = charStart(text, at), e = s;
  const uint32_t here = nextChar(text, e);
  if (!isWordChar(here)) return false;
  if (!isIdeograph(here)) {
    // An apostrophe belongs to the word when there are letters on both sides.
    auto joins = [&](size_t before, uint32_t cp, size_t after) {
      if (cp != '\'' && cp != 0x2019) return false;
      if (before == 0 || after >= text.size()) return false;
      size_t p = charStart(text, before - 1);
      return isWordChar(nextChar(text, p)) && isWordChar(nextChar(text, after));
    };
    while (s > 0) {
      const size_t p = charStart(text, s - 1);
      size_t n = p;
      const uint32_t cp = nextChar(text, n);
      if (isIdeograph(cp) || (!isWordChar(cp) && !(p > 0 && joins(p, cp, n)))) break;
      s = p;
    }
    while (e < text.size()) {
      size_t n = e;
      const uint32_t cp = nextChar(text, n);
      if (isIdeograph(cp) || (!isWordChar(cp) && !joins(e, cp, n))) break;
      e = n;
    }
  }
  start = static_cast<uint32_t>(s);
  end = static_cast<uint32_t>(e);
  return true;
}

}  // namespace clara
