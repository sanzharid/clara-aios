// Small helpers shared by the reader's source files.
#pragma once

#include "core/BookMarkup.h"

#include <algorithm>
#include <cstdint>
#include <string>

namespace clara {

inline constexpr int kReaderTextTop = 92;

// Text of a range as one line.
inline std::string plainRange(const std::string& text, uint32_t start, uint32_t end) {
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
inline std::string snippetOf(const std::string& text) {
  if (text.size() <= 90) return text;
  size_t cut = text.rfind(' ', 90);
  if (cut == std::string::npos || cut < 40) {
    cut = 90;
    while (cut > 0 && (static_cast<unsigned char>(text[cut]) & 0xC0) == 0x80) --cut;
  }
  return text.substr(0, cut);
}

}  // namespace clara
