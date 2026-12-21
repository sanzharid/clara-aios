#pragma once

#include "gfx/Canvas.h"

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

struct stbtt_fontinfo;

namespace clara {

enum class FontStyle : uint8_t {
  SansRegular = 0,
  SansBold = 1,
  SansItalic = 2,
  SerifRegular = 3,
  SerifBold = 4,
  SerifItalic = 5,
};

enum class TextAlign : uint8_t {
  Left,
  Center,
  Right,
};

struct TextOptions {
  FontStyle style = FontStyle::SansRegular;
  int sizePx = 24;
  uint8_t color = color::BLACK;
  TextAlign align = TextAlign::Left;
  int maxWidth = 0;  // 0 = no truncation
  int lineSpacingExtra = 8;
};

struct WrapResult {
  int endY = 0;
  int lineCount = 0;
  bool truncated = false;
};

struct FontFamilySpec {
  std::string name;
  std::string regularPath;
  std::string boldPath;
  std::string italicPath;
};

class FontEngine {
 public:
  FontEngine();
  ~FontEngine();

  bool init(const std::string& fontsDir, const std::string& userFontsDir = "");
  bool isReady() const { return ready_; }

  const std::vector<std::string>& availableFamilies() const { return familyNames_; }
  bool setFamilies(const std::string& uiFamily, const std::string& readerFamily);
  void setUiScalePct(int pct);
  int uiScalePct() const { return uiScalePct_; }

  int lineHeight(FontStyle style, int sizePx) const;
  int ascent(FontStyle style, int sizePx) const;  // top of the line box to the baseline
  int glyphAdvance(FontStyle style, int sizePx, uint32_t cp) const;
  int measureText(const std::string& text, FontStyle style, int sizePx) const;
  std::string truncateWithEllipsis(const std::string& text, FontStyle style, int sizePx, int maxWidth) const;

  void drawText(Canvas& canvas, int x, int y, const std::string& text, const TextOptions& opts) const;

  // Draws word-wrapped text inside box [x, y, maxWidth, maxHeight] (maxHeight == 0 -> unlimited).
  WrapResult drawWrappedText(Canvas& canvas, int x, int y, int maxWidth, int maxHeight,
                             const std::string& text, const TextOptions& opts, bool dryRun = false) const;

  // Splits text into individual wrapped lines for pagination.
  std::vector<std::string> wrapLines(const std::string& text, FontStyle style, int sizePx, int maxWidth) const;

 private:
  struct FontFace {
    std::vector<uint8_t> ttfData;
    std::unique_ptr<stbtt_fontinfo> info;
    int ascent = 0;
    int descent = 0;
    int lineGap = 0;
    bool loaded = false;
  };

  struct CachedGlyph {
    int width = 0;
    int height = 0;
    int xoff = 0;
    int yoff = 0;
    int advance = 0;
    std::vector<uint8_t> bitmap;
  };

  FontFace faces_[6];
  FontFace fallbackFace_;
  std::vector<FontFamilySpec> familySpecs_;
  std::vector<std::string> familyNames_;
  std::string activeUiFamily_ = "Noto Sans";
  std::string activeReaderFamily_ = "Noto Serif";
  int uiScalePct_ = 120;
  mutable std::unordered_map<uint64_t, CachedGlyph> cache_;
  bool ready_ = false;

  const FontFace& faceFor(FontStyle style) const;
  const CachedGlyph& getGlyph(FontStyle style, int sizePx, uint32_t cp) const;
  float scaleFor(const FontFace& face, int effSizePx) const;
  int effectiveSize(FontStyle style, int sizePx) const;
  bool loadFaceFromFile(const std::string& path, FontFace& out);
};

}  // namespace clara
