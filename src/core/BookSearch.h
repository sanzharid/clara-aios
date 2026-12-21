#pragma once

#include "core/BookLibrary.h"

#include <string>
#include <vector>

namespace clara {

struct TextMatch {
  int chapter = -1;
  uint32_t start = 0;
  uint32_t end = 0;
  std::string snippet;  // the match with some text around it
};

// Lower case, without accents, with plain quotes and single spaces, so that text can be
// compared the way people type it.
std::string foldText(const std::string& text);

// All places where a loaded text book contains the query, in reading order.
std::vector<TextMatch> searchBook(const BookEntry& book, const std::string& query, size_t limit = 500);

// Whole word around a byte offset. False when there is no word there.
bool wordAround(const std::string& text, uint32_t at, uint32_t& start, uint32_t& end);

}  // namespace clara
