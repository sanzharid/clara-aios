#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

namespace clara {

// Inline styles, as bit flags over byte ranges of a chapter's plain text.
enum SpanStyle : uint8_t {
  kSpanBold = 1,
  kSpanItalic = 2,
  kSpanSuper = 4,
  kSpanSub = 8,
};

struct TextSpan {
  uint32_t start = 0;
  uint32_t end = 0;
  uint8_t style = 0;
};

enum class BlockKind : uint8_t { Paragraph, Heading, Image, Rule };
enum class BlockAlign : uint8_t { Auto, Left, Center, Right };

// One paragraph, heading, picture or divider. Text blocks cover [start, end) of the
// chapter text; a '\n' inside a block is a forced line break. A picture is a single
// U+FFFC character, so every place in a book has its own offset.
struct TextBlock {
  BlockKind kind = BlockKind::Paragraph;
  BlockAlign align = BlockAlign::Auto;
  uint8_t level = 0;         // heading level 1..6
  uint8_t inset = 0;         // quote / list nesting depth
  bool firstLineIndent = false;
  uint8_t gapBefore = 10;    // space above, in tenths of the font size
  uint32_t start = 0;
  uint32_t end = 0;
  std::string image;         // picture source, as written in the markup
};

inline constexpr const char* kImageChar = "\xEF\xBF\xBC";  // U+FFFC

struct MarkupResult {
  std::string text;
  std::vector<TextBlock> blocks;
  std::vector<TextSpan> spans;
  std::unordered_map<std::string, uint32_t> anchors;  // element id -> text offset
};

struct CssRule {
  int8_t bold = -1;
  int8_t italic = -1;
  int8_t indent = -1;   // text-indent: 0 or 1
  int8_t noGap = -1;    // 1 = vertical margins are zero
  int8_t hidden = -1;
  int8_t super = -1;    // 1 = superscript, 2 = subscript
  int8_t align = -1;    // BlockAlign
};
using CssSheet = std::unordered_map<std::string, CssRule>;  // "p", ".cls", "p.cls"

void parseCss(const std::string& css, CssSheet& out);

// Parses XHTML/HTML (or an FB2 fragment) into text plus formatting.
MarkupResult parseMarkup(const std::string& markup, const CssSheet& css, bool fb2 = false);

// Splits plain text into paragraphs. Hard-wrapped files (Project Gutenberg style) are
// re-flowed, and "Chapter 3"-like lines become headings.
MarkupResult parsePlainText(const std::string& raw);

std::string decodeEntities(const std::string& in);
// Converts UTF-16, Windows-1251/1252, Latin-1 and KOI8-R text to UTF-8.
std::string toUtf8(const std::string& raw);
void appendUtf8(std::string& out, uint32_t cp);
std::string urlDecode(const std::string& in);
std::string decodeBase64(const std::string& in);
// Attribute value from the inside of a tag; ignores a namespace prefix ("xlink:href").
std::string markupAttr(const std::string& tag, const std::string& name);

struct TocLink {
  std::string title;
  std::string href;
  int depth = 0;
};
std::vector<TocLink> parseNavToc(const std::string& xhtml);  // EPUB 3 nav document
std::vector<TocLink> parseNcxToc(const std::string& ncx);    // EPUB 2 toc.ncx

}  // namespace clara
