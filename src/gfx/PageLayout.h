#pragma once

#include "core/BookMarkup.h"
#include "gfx/FontEngine.h"

#include <functional>
#include <string>
#include <vector>

namespace clara {

struct PageStyle {
  int width = 960;
  int height = 1280;
  int fontPx = 38;
  int lineSpacingPct = 130;
  bool justify = true;
};

// A run of text drawn in one go. Offsets are bytes into the chapter text.
struct LayoutWord {
  int x = 0;
  int y = 0;
  int w = 0;
  uint32_t start = 0;
  uint32_t end = 0;
  FontStyle style = FontStyle::SerifRegular;
  int sizePx = 38;
};

struct LayoutLine {
  int y = 0;
  int h = 0;
  uint32_t start = 0;
  uint32_t end = 0;
  std::vector<LayoutWord> words;
};

struct LayoutImage {
  Rect rect;
  std::string source;
};

// Coordinates are relative to the top left of the text area.
struct ReaderPage {
  uint32_t start = 0;
  uint32_t end = 0;  // where the next page starts
  std::vector<LayoutLine> lines;
  std::vector<LayoutImage> images;
  std::vector<int> rules;
};

// Looks up a picture's size in pixels; false when it can't be shown.
using ImageSizeFn = std::function<bool(const std::string& source, int& w, int& h)>;

// Always returns at least one page.
std::vector<ReaderPage> layoutPages(const std::string& text, const std::vector<TextBlock>& blocks,
                                    const std::vector<TextSpan>& spans, const FontEngine& fonts,
                                    const PageStyle& style, const ImageSizeFn& imageSize);

// The page that contains a text offset.
int pageForOffset(const std::vector<ReaderPage>& pages, uint32_t offset);

}  // namespace clara
