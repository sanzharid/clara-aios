#include "gfx/FontEngine.h"

#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>

namespace fs = std::filesystem;

namespace clara {

namespace {
constexpr uint32_t kSparkleCodepoint = 0x2726;  // ✦

uint32_t nextUtf8(const char*& p, const char* end) {
  if (p >= end) return 0;
  uint8_t b0 = static_cast<uint8_t>(*p++);
  if (b0 < 0x80) return b0;
  if ((b0 & 0xE0) == 0xC0 && p < end) {
    uint8_t b1 = static_cast<uint8_t>(*p++);
    return ((b0 & 0x1Fu) << 6) | (b1 & 0x3Fu);
  }
  if ((b0 & 0xF0) == 0xE0 && p + 1 < end) {
    uint8_t b1 = static_cast<uint8_t>(*p++);
    uint8_t b2 = static_cast<uint8_t>(*p++);
    return ((b0 & 0x0Fu) << 12) | ((b1 & 0x3Fu) << 6) | (b2 & 0x3Fu);
  }
  if ((b0 & 0xF8) == 0xF0 && p + 2 < end) {
    uint8_t b1 = static_cast<uint8_t>(*p++);
    uint8_t b2 = static_cast<uint8_t>(*p++);
    uint8_t b3 = static_cast<uint8_t>(*p++);
    return ((b0 & 0x07u) << 18) | ((b1 & 0x3Fu) << 12) | ((b2 & 0x3Fu) << 6) | (b3 & 0x3Fu);
  }
  return '?';
}

uint64_t makeKey(FontStyle style, int sizePx, uint32_t cp) {
  return (static_cast<uint64_t>(static_cast<uint8_t>(style)) << 48) |
         (static_cast<uint64_t>(static_cast<uint16_t>(sizePx)) << 32) |
         static_cast<uint64_t>(cp);
}

bool readBinaryFile(const std::string& path, std::vector<uint8_t>& out) {
  FILE* f = std::fopen(path.c_str(), "rb");
  if (!f) return false;
  std::fseek(f, 0, SEEK_END);
  long sz = std::ftell(f);
  if (sz <= 0) {
    std::fclose(f);
    return false;
  }
  std::fseek(f, 0, SEEK_SET);
  out.resize(static_cast<size_t>(sz));
  size_t n = std::fread(out.data(), 1, static_cast<size_t>(sz), f);
  std::fclose(f);
  if (n != static_cast<size_t>(sz)) {
    out.clear();
    return false;
  }
  return true;
}

std::string joinPath(const std::string& dir, const std::string& file) {
  if (dir.empty()) return file;
  if (dir.back() == '/' || dir.back() == '\\') return dir + file;
  return dir + "/" + file;
}

std::string toLowerStr(std::string s) {
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

bool endsWithCi(const std::string& s, const std::string& suf) {
  if (s.size() < suf.size()) return false;
  return toLowerStr(s.substr(s.size() - suf.size())) == toLowerStr(suf);
}

void parseFontStemWeight(const std::string& stem, std::string& outFamily, int& outRole /*0=reg,1=bold,2=italic*/) {
  outRole = 0;
  static const struct {
    const char* suf;
    int role;
  } kSuffixes[] = {
      {"-BoldItalic", 1}, {"_BoldItalic", 1}, {"-Bold", 1}, {"_Bold", 1}, {" Bold", 1},
      {"-Italic", 2},     {"_Italic", 2},     {" Italic", 2}, {"-Oblique", 2},
      {"-Regular", 0},    {"_Regular", 0},    {" Regular", 0},
  };
  for (const auto& s : kSuffixes) {
    if (endsWithCi(stem, s.suf)) {
      outFamily = stem.substr(0, stem.size() - std::strlen(s.suf));
      outRole = s.role;
      return;
    }
  }
  outFamily = stem;
}
}  // namespace

FontEngine::FontEngine() = default;
FontEngine::~FontEngine() = default;

bool FontEngine::loadFaceFromFile(const std::string& path, FontFace& out) {
  out.loaded = false;
  out.info.reset();
  out.ttfData.clear();
  if (path.empty() || !readBinaryFile(path, out.ttfData)) {
    return false;
  }
  out.info = std::make_unique<stbtt_fontinfo>();
  if (!stbtt_InitFont(out.info.get(), out.ttfData.data(),
                      stbtt_GetFontOffsetForIndex(out.ttfData.data(), 0))) {
    std::fprintf(stderr, "[FONT] Invalid TTF %s\n", path.c_str());
    out.info.reset();
    out.ttfData.clear();
    return false;
  }
  stbtt_GetFontVMetrics(out.info.get(), &out.ascent, &out.descent, &out.lineGap);
  out.loaded = true;
  return true;
}

bool FontEngine::init(const std::string& fontsDir, const std::string& userFontsDir) {
  cache_.clear();
  familySpecs_.clear();
  familyNames_.clear();
  ready_ = false;

  std::string notoReg = joinPath(fontsDir, "NotoSans-Regular.ttf");
  loadFaceFromFile(notoReg, fallbackFace_);

  auto tryAddBuiltin = [&](const std::string& name, const char* reg, const char* bold, const char* italic) {
    std::string r = joinPath(fontsDir, reg);
    if (!fs::exists(r)) return;
    FontFamilySpec spec;
    spec.name = name;
    spec.regularPath = r;
    std::string b = joinPath(fontsDir, bold);
    spec.boldPath = fs::exists(b) ? b : r;
    std::string it = joinPath(fontsDir, italic);
    spec.italicPath = fs::exists(it) ? it : r;
    familySpecs_.push_back(std::move(spec));
  };

  tryAddBuiltin("Noto Sans", "NotoSans-Regular.ttf", "NotoSans-Bold.ttf", "NotoSans-Italic.ttf");
  tryAddBuiltin("Ubuntu", "Ubuntu-Regular.ttf", "Ubuntu-Bold.ttf", "Ubuntu-Regular.ttf");
  tryAddBuiltin("DejaVu Sans", "DejaVuSans.ttf", "DejaVuSans.ttf", "DejaVuSans.ttf");
  tryAddBuiltin("Noto Serif", "NotoSerif-Regular.ttf", "NotoSerif-Bold.ttf", "NotoSerif-Italic.ttf");

  // Discover custom fonts dropped into Kobo /fonts/ (or userFontsDir)
  if (!userFontsDir.empty()) {
    std::error_code ec;
    if (fs::is_directory(userFontsDir, ec)) {
      std::vector<fs::path> found;
      for (const auto& entry : fs::directory_iterator(userFontsDir, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        std::string ext = toLowerStr(entry.path().extension().string());
        if (ext == ".ttf" || ext == ".otf") found.push_back(entry.path());
      }
      std::sort(found.begin(), found.end());
      for (const auto& p : found) {
        std::string famName;
        int role = 0;
        parseFontStemWeight(p.stem().string(), famName, role);
        if (famName.empty()) continue;

        auto it = std::find_if(familySpecs_.begin(), familySpecs_.end(),
                               [&](const FontFamilySpec& sp) { return toLowerStr(sp.name) == toLowerStr(famName); });
        if (it == familySpecs_.end()) {
          FontFamilySpec spec;
          spec.name = famName;
          spec.regularPath = p.string();
          if (role == 1) spec.boldPath = p.string();
          else if (role == 2) spec.italicPath = p.string();
          familySpecs_.push_back(std::move(spec));
        } else {
          if (role == 0) it->regularPath = p.string();
          else if (role == 1) it->boldPath = p.string();
          else if (role == 2) it->italicPath = p.string();
        }
      }
    }
  }

  for (auto& sp : familySpecs_) {
    if (sp.boldPath.empty()) sp.boldPath = sp.regularPath;
    if (sp.italicPath.empty()) sp.italicPath = sp.regularPath;
    familyNames_.push_back(sp.name);
  }

  setFamilies(activeUiFamily_, activeReaderFamily_);
  return ready_;
}

bool FontEngine::setFamilies(const std::string& uiFamily, const std::string& readerFamily) {
  auto findSpec = [&](const std::string& name, const std::string& fallbackName) -> const FontFamilySpec* {
    for (const auto& sp : familySpecs_) {
      if (sp.name == name) return &sp;
    }
    for (const auto& sp : familySpecs_) {
      if (sp.name == fallbackName) return &sp;
    }
    return familySpecs_.empty() ? nullptr : &familySpecs_.front();
  };

  const FontFamilySpec* ui = findSpec(uiFamily, "Noto Sans");
  const FontFamilySpec* rd = findSpec(readerFamily, "Noto Serif");

  cache_.clear();
  ready_ = false;
  if (ui) {
    activeUiFamily_ = ui->name;
    if (loadFaceFromFile(ui->regularPath, faces_[0])) ready_ = true;
    if (!loadFaceFromFile(ui->boldPath, faces_[1]) && faces_[0].loaded) {
      loadFaceFromFile(ui->regularPath, faces_[1]);
    }
    if (!loadFaceFromFile(ui->italicPath, faces_[2]) && faces_[0].loaded) {
      loadFaceFromFile(ui->regularPath, faces_[2]);
    }
  }
  if (rd) {
    activeReaderFamily_ = rd->name;
    if (loadFaceFromFile(rd->regularPath, faces_[3])) ready_ = true;
    if (!loadFaceFromFile(rd->boldPath, faces_[4]) && faces_[3].loaded) {
      loadFaceFromFile(rd->regularPath, faces_[4]);
    }
    if (!loadFaceFromFile(rd->italicPath, faces_[5]) && faces_[3].loaded) {
      loadFaceFromFile(rd->regularPath, faces_[5]);
    }
  }
  if (!ready_ && fallbackFace_.loaded) ready_ = true;
  return ready_;
}

void FontEngine::setUiScalePct(int pct) {
  int clamped = std::clamp(pct, 90, 150);
  if (clamped != uiScalePct_) {
    uiScalePct_ = clamped;
    cache_.clear();
  }
}

int FontEngine::effectiveSize(FontStyle style, int sizePx) const {
  if (style == FontStyle::SerifRegular || style == FontStyle::SerifBold || style == FontStyle::SerifItalic) {
    return std::max(10, sizePx);
  }
  return std::max(10, static_cast<int>(std::round(sizePx * uiScalePct_ / 100.0f)));
}

const FontEngine::FontFace& FontEngine::faceFor(FontStyle style) const {
  int idx = static_cast<int>(style);
  if (idx >= 0 && idx < 6 && faces_[idx].loaded) return faces_[idx];
  if (fallbackFace_.loaded) return fallbackFace_;
  if (faces_[0].loaded) return faces_[0];
  for (int i = 0; i < 6; ++i) {
    if (faces_[i].loaded) return faces_[i];
  }
  return faces_[0];
}

float FontEngine::scaleFor(const FontFace& face, int effSizePx) const {
  if (!face.loaded || !face.info) return 1.0f;
  return stbtt_ScaleForPixelHeight(face.info.get(), static_cast<float>(std::max(8, effSizePx)));
}

int FontEngine::lineHeight(FontStyle style, int sizePx) const {
  int eff = effectiveSize(style, sizePx);
  const auto& face = faceFor(style);
  if (!face.loaded) return eff;
  float sc = scaleFor(face, eff);
  int h = static_cast<int>(std::ceil((face.ascent - face.descent + face.lineGap) * sc));
  return std::max(eff, h);
}

const FontEngine::CachedGlyph& FontEngine::getGlyph(FontStyle style, int sizePx, uint32_t cp) const {
  int eff = effectiveSize(style, sizePx);
  uint64_t key = makeKey(style, eff, cp);
  auto it = cache_.find(key);
  if (it != cache_.end()) return it->second;

  if (cache_.size() > 8192) {
    cache_.clear();
  }

  CachedGlyph g;
  const auto& face = faceFor(style);
  if (cp == kSparkleCodepoint) {
    g.advance = std::max(10, static_cast<int>(eff * 0.85f));
    return cache_.emplace(key, std::move(g)).first->second;
  }
  if (!face.loaded || !face.info) {
    g.advance = eff / 2;
    return cache_.emplace(key, std::move(g)).first->second;
  }

  int glyphIdx = stbtt_FindGlyphIndex(face.info.get(), static_cast<int>(cp));
  if (glyphIdx == 0 && cp != ' ') {
    // Fallback to loaded NotoSans-Regular (or SansRegular) when active font lacks glyph (e.g. bullets/arrows)
    const auto& fb = fallbackFace_.loaded ? fallbackFace_ : faces_[0];
    if (fb.loaded && fb.info) {
      int fbIdx = stbtt_FindGlyphIndex(fb.info.get(), static_cast<int>(cp));
      if (fbIdx != 0) {
        float sc = scaleFor(fb, eff);
        int adv = 0, lsb = 0;
        stbtt_GetGlyphHMetrics(fb.info.get(), fbIdx, &adv, &lsb);
        g.advance = static_cast<int>(std::round(adv * sc));
        uint8_t* bmp = stbtt_GetGlyphBitmap(fb.info.get(), sc, sc, fbIdx,
                                            &g.width, &g.height, &g.xoff, &g.yoff);
        if (bmp && g.width > 0 && g.height > 0) {
          g.bitmap.assign(bmp, bmp + static_cast<size_t>(g.width) * g.height);
        }
        if (bmp) stbtt_FreeBitmap(bmp, nullptr);
        return cache_.emplace(key, std::move(g)).first->second;
      }
    }
    if (cp == 0x2022) cp = '*';  // bullet fallback
    else if (cp == 0x2014 || cp == 0x2013) cp = '-';
    else if (cp == 0x2018 || cp == 0x2019) cp = '\'';
    else if (cp == 0x201C || cp == 0x201D) cp = '"';
    else if (cp == 0x2026) cp = '.';
    glyphIdx = stbtt_FindGlyphIndex(face.info.get(), static_cast<int>(cp));
  }

  float sc = scaleFor(face, eff);
  int adv = 0, lsb = 0;
  stbtt_GetGlyphHMetrics(face.info.get(), glyphIdx, &adv, &lsb);
  g.advance = static_cast<int>(std::round(adv * sc));

  if (glyphIdx != 0 && cp != ' ' && cp != '\t' && cp != '\n') {
    uint8_t* bmp = stbtt_GetGlyphBitmap(face.info.get(), sc, sc, glyphIdx,
                                        &g.width, &g.height, &g.xoff, &g.yoff);
    if (bmp && g.width > 0 && g.height > 0) {
      g.bitmap.assign(bmp, bmp + static_cast<size_t>(g.width) * g.height);
    }
    if (bmp) stbtt_FreeBitmap(bmp, nullptr);
  }

  return cache_.emplace(key, std::move(g)).first->second;
}

int FontEngine::ascent(FontStyle style, int sizePx) const {
  const auto& face = faceFor(style);
  const int eff = effectiveSize(style, sizePx);
  return face.loaded ? static_cast<int>(std::round(face.ascent * scaleFor(face, eff))) : eff;
}

int FontEngine::glyphAdvance(FontStyle style, int sizePx, uint32_t cp) const {
  return getGlyph(style, sizePx, cp).advance;
}

int FontEngine::measureText(const std::string& text, FontStyle style, int sizePx) const {
  const char* p = text.data();
  const char* end = p + text.size();
  int width = 0;
  while (p < end) {
    uint32_t cp = nextUtf8(p, end);
    if (cp == '\n' || cp == '\r') continue;
    width += getGlyph(style, sizePx, cp).advance;
  }
  return width;
}

std::string FontEngine::truncateWithEllipsis(const std::string& text, FontStyle style, int sizePx, int maxWidth) const {
  if (maxWidth <= 0) return text;
  if (measureText(text, style, sizePx) <= maxWidth) return text;
  const int ellW = measureText("...", style, sizePx);
  if (ellW >= maxWidth) return "...";

  const char* p = text.data();
  const char* end = p + text.size();
  int w = 0;
  const char* lastSafe = p;
  while (p < end) {
    const char* prev = p;
    uint32_t cp = nextUtf8(p, end);
    int gw = getGlyph(style, sizePx, cp).advance;
    if (w + gw + ellW > maxWidth) {
      return std::string(text.data(), lastSafe) + "...";
    }
    w += gw;
    lastSafe = p;
    (void)prev;
  }
  return text;
}

void FontEngine::drawText(Canvas& canvas, int x, int y, const std::string& text, const TextOptions& opts) const {
  const auto& face = faceFor(opts.style);
  if (!face.loaded) return;

  std::string str = opts.maxWidth > 0 ? truncateWithEllipsis(text, opts.style, opts.sizePx, opts.maxWidth) : text;
  int tw = measureText(str, opts.style, opts.sizePx);
  int drawX = x;
  if (opts.align == TextAlign::Center) {
    drawX = opts.maxWidth > 0 ? (x + (opts.maxWidth - tw) / 2) : (x - tw / 2);
  } else if (opts.align == TextAlign::Right) {
    drawX = opts.maxWidth > 0 ? (x + opts.maxWidth - tw) : (x - tw);
  }

  int eff = effectiveSize(opts.style, opts.sizePx);
  float sc = scaleFor(face, eff);
  int baselineY = y + static_cast<int>(std::round(face.ascent * sc));

  const char* p = str.data();
  const char* end = p + str.size();
  int minX = drawX;
  int maxX = drawX + tw + 4;
  int minY = y - 2;
  int maxY = y + lineHeight(opts.style, opts.sizePx) + 4;

  while (p < end) {
    uint32_t cp = nextUtf8(p, end);
    if (cp == '\n' || cp == '\r') continue;
    const auto& g = getGlyph(opts.style, opts.sizePx, cp);
    if (cp == kSparkleCodepoint) {
      int sr = std::max(4, eff * 4 / 11);
      canvas.drawSparkle(drawX + g.advance / 2, baselineY - sr + 1, sr, opts.color);
      drawX += g.advance;
      continue;
    }
    if (!g.bitmap.empty()) {
      int gx0 = drawX + g.xoff;
      int gy0 = baselineY + g.yoff;
      for (int row = 0; row < g.height; ++row) {
        int py = gy0 + row;
        const uint8_t* srcRow = g.bitmap.data() + static_cast<size_t>(row) * g.width;
        for (int col = 0; col < g.width; ++col) {
          uint8_t a = srcRow[col];
          if (a > 0) {
            canvas.blendPixel(gx0 + col, py, opts.color, a);
          }
        }
      }
    }
    drawX += g.advance;
  }

  canvas.markDirty({minX, minY, std::max(1, maxX - minX), std::max(1, maxY - minY)});
}

std::vector<std::string> FontEngine::wrapLines(const std::string& text, FontStyle style, int sizePx, int maxWidth) const {
  std::vector<std::string> lines;
  if (maxWidth <= 20) {
    lines.push_back(text);
    return lines;
  }

  size_t pos = 0;
  while (pos <= text.size()) {
    size_t nl = text.find('\n', pos);
    std::string para = (nl == std::string::npos) ? text.substr(pos) : text.substr(pos, nl - pos);
    if (!para.empty() && para.back() == '\r') para.pop_back();

    if (para.empty()) {
      lines.emplace_back("");
    } else {
      std::string current;
      size_t i = 0;
      while (i < para.size()) {
        while (i < para.size() && para[i] == ' ') ++i;
        if (i >= para.size()) break;
        size_t j = i;
        while (j < para.size() && para[j] != ' ') ++j;
        std::string word = para.substr(i, j - i);
        i = j;

        std::string candidate = current.empty() ? word : (current + " " + word);
        if (measureText(candidate, style, sizePx) <= maxWidth) {
          current = std::move(candidate);
        } else {
          if (!current.empty()) {
            lines.push_back(std::move(current));
            current.clear();
          }
          // If a single word is wider than maxWidth, split by character
          if (measureText(word, style, sizePx) > maxWidth) {
            const char* wp = word.data();
            const char* wend = wp + word.size();
            std::string chunk;
            while (wp < wend) {
              const char* prev = wp;
              nextUtf8(wp, wend);
              std::string ch(prev, wp - prev);
              if (!chunk.empty() && measureText(chunk + ch, style, sizePx) > maxWidth) {
                lines.push_back(std::move(chunk));
                chunk = ch;
              } else {
                chunk += ch;
              }
            }
            current = std::move(chunk);
          } else {
            current = std::move(word);
          }
        }
      }
      if (!current.empty()) lines.push_back(std::move(current));
    }

    if (nl == std::string::npos) break;
    pos = nl + 1;
  }
  return lines;
}

WrapResult FontEngine::drawWrappedText(Canvas& canvas, int x, int y, int maxWidth, int maxHeight,
                                       const std::string& text, const TextOptions& opts, bool dryRun) const {
  WrapResult res;
  auto lines = wrapLines(text, opts.style, opts.sizePx, maxWidth);
  int step = lineHeight(opts.style, opts.sizePx) + opts.lineSpacingExtra;
  int curY = y;

  for (size_t idx = 0; idx < lines.size(); ++idx) {
    if (maxHeight > 0 && (curY + lineHeight(opts.style, opts.sizePx) - y) > maxHeight) {
      res.truncated = true;
      break;
    }
    if (!dryRun && !lines[idx].empty()) {
      TextOptions lineOpts = opts;
      lineOpts.maxWidth = (opts.align == TextAlign::Left) ? 0 : maxWidth;
      drawText(canvas, x, curY, lines[idx], lineOpts);
    }
    curY += step;
    res.lineCount++;
  }
  res.endY = curY;
  return res;
}

}  // namespace clara
