#include "core/BookMarkup.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>

namespace clara {

namespace {

constexpr uint16_t kCp1251[128] = {
    0x0402, 0x0403, 0x201A, 0x0453, 0x201E, 0x2026, 0x2020, 0x2021, 0x20AC, 0x2030, 0x0409, 0x2039,
    0x040A, 0x040C, 0x040B, 0x040F, 0x0452, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
    0xFFFD, 0x2122, 0x0459, 0x203A, 0x045A, 0x045C, 0x045B, 0x045F, 0x00A0, 0x040E, 0x045E, 0x0408,
    0x00A4, 0x0490, 0x00A6, 0x00A7, 0x0401, 0x00A9, 0x0404, 0x00AB, 0x00AC, 0x00AD, 0x00AE, 0x0407,
    0x00B0, 0x00B1, 0x0406, 0x0456, 0x0491, 0x00B5, 0x00B6, 0x00B7, 0x0451, 0x2116, 0x0454, 0x00BB,
    0x0458, 0x0405, 0x0455, 0x0457, 0x0410, 0x0411, 0x0412, 0x0413, 0x0414, 0x0415, 0x0416, 0x0417,
    0x0418, 0x0419, 0x041A, 0x041B, 0x041C, 0x041D, 0x041E, 0x041F, 0x0420, 0x0421, 0x0422, 0x0423,
    0x0424, 0x0425, 0x0426, 0x0427, 0x0428, 0x0429, 0x042A, 0x042B, 0x042C, 0x042D, 0x042E, 0x042F,
    0x0430, 0x0431, 0x0432, 0x0433, 0x0434, 0x0435, 0x0436, 0x0437, 0x0438, 0x0439, 0x043A, 0x043B,
    0x043C, 0x043D, 0x043E, 0x043F, 0x0440, 0x0441, 0x0442, 0x0443, 0x0444, 0x0445, 0x0446, 0x0447,
    0x0448, 0x0449, 0x044A, 0x044B, 0x044C, 0x044D, 0x044E, 0x044F
};

constexpr uint16_t kCp1252[128] = {
    0x20AC, 0xFFFD, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039,
    0x0152, 0xFFFD, 0x017D, 0xFFFD, 0xFFFD, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
    0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0xFFFD, 0x017E, 0x0178, 0x00A0, 0x00A1, 0x00A2, 0x00A3,
    0x00A4, 0x00A5, 0x00A6, 0x00A7, 0x00A8, 0x00A9, 0x00AA, 0x00AB, 0x00AC, 0x00AD, 0x00AE, 0x00AF,
    0x00B0, 0x00B1, 0x00B2, 0x00B3, 0x00B4, 0x00B5, 0x00B6, 0x00B7, 0x00B8, 0x00B9, 0x00BA, 0x00BB,
    0x00BC, 0x00BD, 0x00BE, 0x00BF, 0x00C0, 0x00C1, 0x00C2, 0x00C3, 0x00C4, 0x00C5, 0x00C6, 0x00C7,
    0x00C8, 0x00C9, 0x00CA, 0x00CB, 0x00CC, 0x00CD, 0x00CE, 0x00CF, 0x00D0, 0x00D1, 0x00D2, 0x00D3,
    0x00D4, 0x00D5, 0x00D6, 0x00D7, 0x00D8, 0x00D9, 0x00DA, 0x00DB, 0x00DC, 0x00DD, 0x00DE, 0x00DF,
    0x00E0, 0x00E1, 0x00E2, 0x00E3, 0x00E4, 0x00E5, 0x00E6, 0x00E7, 0x00E8, 0x00E9, 0x00EA, 0x00EB,
    0x00EC, 0x00ED, 0x00EE, 0x00EF, 0x00F0, 0x00F1, 0x00F2, 0x00F3, 0x00F4, 0x00F5, 0x00F6, 0x00F7,
    0x00F8, 0x00F9, 0x00FA, 0x00FB, 0x00FC, 0x00FD, 0x00FE, 0x00FF
};

constexpr uint16_t kKoi8r[128] = {
    0x2500, 0x2502, 0x250C, 0x2510, 0x2514, 0x2518, 0x251C, 0x2524, 0x252C, 0x2534, 0x253C, 0x2580,
    0x2584, 0x2588, 0x258C, 0x2590, 0x2591, 0x2592, 0x2593, 0x2320, 0x25A0, 0x2219, 0x221A, 0x2248,
    0x2264, 0x2265, 0x00A0, 0x2321, 0x00B0, 0x00B2, 0x00B7, 0x00F7, 0x2550, 0x2551, 0x2552, 0x0451,
    0x2553, 0x2554, 0x2555, 0x2556, 0x2557, 0x2558, 0x2559, 0x255A, 0x255B, 0x255C, 0x255D, 0x255E,
    0x255F, 0x2560, 0x2561, 0x0401, 0x2562, 0x2563, 0x2564, 0x2565, 0x2566, 0x2567, 0x2568, 0x2569,
    0x256A, 0x256B, 0x256C, 0x00A9, 0x044E, 0x0430, 0x0431, 0x0446, 0x0434, 0x0435, 0x0444, 0x0433,
    0x0445, 0x0438, 0x0439, 0x043A, 0x043B, 0x043C, 0x043D, 0x043E, 0x043F, 0x044F, 0x0440, 0x0441,
    0x0442, 0x0443, 0x0436, 0x0432, 0x044C, 0x044B, 0x0437, 0x0448, 0x044D, 0x0449, 0x0447, 0x044A,
    0x042E, 0x0410, 0x0411, 0x0426, 0x0414, 0x0415, 0x0424, 0x0413, 0x0425, 0x0418, 0x0419, 0x041A,
    0x041B, 0x041C, 0x041D, 0x041E, 0x041F, 0x042F, 0x0420, 0x0421, 0x0422, 0x0423, 0x0416, 0x0412,
    0x042C, 0x042B, 0x0417, 0x0428, 0x042D, 0x0429, 0x0427, 0x042A
};

struct NamedEntity {
  const char* name;
  uint32_t cp;
};

constexpr NamedEntity kEntities[] = {
    {"amp", '&'}, {"lt", '<'}, {"gt", '>'}, {"quot", '"'}, {"apos", '\''},
    {"ndash", 0x2013}, {"mdash", 0x2014}, {"horbar", 0x2015}, {"lsquo", 0x2018}, {"rsquo", 0x2019},
    {"sbquo", 0x201A}, {"ldquo", 0x201C}, {"rdquo", 0x201D}, {"bdquo", 0x201E}, {"dagger", 0x2020},
    {"Dagger", 0x2021}, {"bull", 0x2022}, {"hellip", 0x2026}, {"permil", 0x2030}, {"prime", 0x2032},
    {"Prime", 0x2033}, {"lsaquo", 0x2039}, {"rsaquo", 0x203A}, {"euro", 0x20AC}, {"trade", 0x2122},
    {"larr", 0x2190}, {"uarr", 0x2191}, {"rarr", 0x2192}, {"darr", 0x2193}, {"harr", 0x2194},
    {"minus", 0x2212}, {"infin", 0x221E}, {"asymp", 0x2248}, {"ne", 0x2260}, {"le", 0x2264},
    {"ge", 0x2265}, {"ensp", 0x2002}, {"emsp", 0x2003}, {"thinsp", 0x2009}, {"zwnj", 0x200C},
    {"zwj", 0x200D}, {"OElig", 0x152}, {"oelig", 0x153}, {"Scaron", 0x160}, {"scaron", 0x161},
    {"Yuml", 0x178}, {"fnof", 0x192}, {"circ", 0x2C6}, {"tilde", 0x2DC},
    {"alpha", 0x3B1}, {"beta", 0x3B2}, {"gamma", 0x3B3}, {"delta", 0x3B4}, {"epsilon", 0x3B5},
    {"theta", 0x3B8}, {"lambda", 0x3BB}, {"mu", 0x3BC}, {"pi", 0x3C0}, {"sigma", 0x3C3},
    {"phi", 0x3C6}, {"omega", 0x3C9}, {"Delta", 0x394}, {"Sigma", 0x3A3}, {"Omega", 0x3A9},
};

// Names for U+00A0..U+00FF, in order.
constexpr const char* kLatin1Entities[96] = {
    "nbsp", "iexcl", "cent", "pound", "curren", "yen", "brvbar", "sect", "uml", "copy", "ordf", "laquo",
    "not", "shy", "reg", "macr", "deg", "plusmn", "sup2", "sup3", "acute", "micro", "para", "middot",
    "cedil", "sup1", "ordm", "raquo", "frac14", "frac12", "frac34", "iquest", "Agrave", "Aacute", "Acirc",
    "Atilde", "Auml", "Aring", "AElig", "Ccedil", "Egrave", "Eacute", "Ecirc", "Euml", "Igrave", "Iacute",
    "Icirc", "Iuml", "ETH", "Ntilde", "Ograve", "Oacute", "Ocirc", "Otilde", "Ouml", "times", "Oslash",
    "Ugrave", "Uacute", "Ucirc", "Uuml", "Yacute", "THORN", "szlig", "agrave", "aacute", "acirc", "atilde",
    "auml", "aring", "aelig", "ccedil", "egrave", "eacute", "ecirc", "euml", "igrave", "iacute", "icirc",
    "iuml", "eth", "ntilde", "ograve", "oacute", "ocirc", "otilde", "ouml", "divide", "oslash", "ugrave",
    "uacute", "ucirc", "uuml", "yacute", "thorn", "yuml"};

bool isSpace(char c) { return c == ' ' || c == '\n' || c == '\r' || c == '\t' || c == '\f' || c == '\v'; }

std::string lower(std::string s) {
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

std::string strip(const std::string& s) {
  size_t b = 0, e = s.size();
  while (b < e && isSpace(s[b])) ++b;
  while (e > b && isSpace(s[e - 1])) --e;
  return s.substr(b, e - b);
}

// A few damaged bytes don't make a UTF-8 file something else.
bool looksLikeUtf8(const std::string& s) {
  size_t good = 0, bad = 0;
  for (size_t i = 0; i < s.size();) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    const size_t more = c < 0x80 ? 0 : (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : 9;
    bool ok = more != 9 && i + more < s.size();
    for (size_t k = 1; ok && k <= more; ++k) ok = (static_cast<unsigned char>(s[i + k]) & 0xC0) == 0x80;
    if (!ok) ++bad;
    else if (more > 0) ++good;
    i += ok ? more + 1 : 1;
  }
  return bad == 0 || good > bad * 4;
}

std::string fromCodepage(const std::string& raw, const uint16_t (&table)[128]) {
  std::string out;
  out.reserve(raw.size() * 2);
  for (char ch : raw) {
    unsigned char c = static_cast<unsigned char>(ch);
    if (c < 0x80) out.push_back(ch);
    else appendUtf8(out, table[c - 0x80]);
  }
  return out;
}

// Decodes the entity starting at in[i] == '&'. Returns its length, 0 if it is not one.
size_t readEntity(const std::string& in, size_t i, uint32_t& cp) {
  size_t semi = i + 1;
  while (semi < in.size() && semi - i <= 12 && in[semi] != ';' && !isSpace(in[semi]) && in[semi] != '<') ++semi;
  if (semi >= in.size() || in[semi] != ';' || semi == i + 1) return 0;
  const std::string name = in.substr(i + 1, semi - i - 1);
  cp = 0;
  if (name[0] == '#') {
    const bool hex = name.size() > 1 && (name[1] == 'x' || name[1] == 'X');
    cp = static_cast<uint32_t>(std::strtoul(name.c_str() + (hex ? 2 : 1), nullptr, hex ? 16 : 10));
    // Old books use the Windows-1252 numbers for quotes and dashes.
    if (cp >= 0x80 && cp < 0xA0) cp = kCp1252[cp - 0x80];
    if (cp == 0 || cp > 0x10FFFF) return 0;
    return semi - i + 1;
  }
  for (const auto& e : kEntities) {
    if (name == e.name) cp = e.cp;
  }
  for (uint32_t k = 0; cp == 0 && k < 96; ++k) {
    if (name == kLatin1Entities[k]) cp = 0xA0 + k;
  }
  return cp ? semi - i + 1 : 0;
}

struct Tag {
  std::string name;   // lower case, without a namespace prefix
  std::string inner;  // everything between < and >
  bool closing = false;
  bool selfClosing = false;
};

// Reads the tag, comment or declaration at in[pos] == '<'; returns the index after it.
// The name is empty for comments and declarations.
size_t readTag(const std::string& in, size_t pos, Tag& tag) {
  tag = Tag{};
  if (in.compare(pos, 4, "<!--") == 0) {
    size_t e = in.find("-->", pos + 4);
    return e == std::string::npos ? in.size() : e + 3;
  }
  size_t i = pos + 1;
  char quote = 0;
  while (i < in.size() && (quote || in[i] != '>')) {
    if (quote) {
      if (in[i] == quote) quote = 0;
    } else if ((in[i] == '"' || in[i] == '\'') && in[i - 1] == '=') {
      quote = in[i];
    }
    ++i;
  }
  tag.inner = in.substr(pos + 1, i - pos - 1);
  const size_t next = std::min(in.size(), i + 1);
  if (tag.inner.empty() || tag.inner[0] == '!' || tag.inner[0] == '?') return next;
  if (tag.inner[0] == '/') {
    tag.closing = true;
    tag.inner.erase(0, 1);
  }
  if (!tag.inner.empty() && tag.inner.back() == '/') {
    tag.selfClosing = true;
    tag.inner.pop_back();
  }
  size_t e = 0;
  while (e < tag.inner.size() && !isSpace(tag.inner[e])) ++e;
  tag.name = lower(tag.inner.substr(0, e));
  size_t colon = tag.name.rfind(':');
  if (colon != std::string::npos) tag.name.erase(0, colon + 1);
  return next;
}

bool oneOf(const std::string& s, std::initializer_list<const char*> list) {
  for (const char* x : list) {
    if (s == x) return true;
  }
  return false;
}

void mergeRule(CssRule& into, const CssRule& r) {
  if (r.bold >= 0) into.bold = r.bold;
  if (r.italic >= 0) into.italic = r.italic;
  if (r.indent >= 0) into.indent = r.indent;
  if (r.noGap >= 0) into.noGap = r.noGap;
  if (r.hidden >= 0) into.hidden = r.hidden;
  if (r.super >= 0) into.super = r.super;
  if (r.align >= 0) into.align = r.align;
}

CssRule parseDeclarations(const std::string& body) {
  CssRule r;
  int gapTop = -1, gapBottom = -1;
  size_t pos = 0;
  while (pos < body.size()) {
    size_t semi = body.find(';', pos);
    if (semi == std::string::npos) semi = body.size();
    size_t colon = body.find(':', pos);
    if (colon != std::string::npos && colon < semi) {
      const std::string prop = lower(strip(body.substr(pos, colon - pos)));
      std::string val = lower(strip(body.substr(colon + 1, semi - colon - 1)));
      size_t bang = val.find('!');
      if (bang != std::string::npos) val = strip(val.substr(0, bang));
      const bool zero = !val.empty() && std::strtod(val.c_str(), nullptr) == 0.0 &&
                        (std::isdigit(static_cast<unsigned char>(val[0])) || val[0] == '.');
      if (prop == "font-weight") {
        r.bold = (val.rfind("bold", 0) == 0 || std::atoi(val.c_str()) >= 600) ? 1 : 0;
      } else if (prop == "font-style") {
        r.italic = (val == "italic" || val == "oblique") ? 1 : 0;
      } else if (prop == "text-align") {
        if (val == "center") r.align = static_cast<int8_t>(BlockAlign::Center);
        else if (val == "right" || val == "end") r.align = static_cast<int8_t>(BlockAlign::Right);
        // Left and justified text both follow the reader's own alignment setting.
        else r.align = static_cast<int8_t>(BlockAlign::Auto);
      } else if (prop == "text-indent") {
        r.indent = std::strtod(val.c_str(), nullptr) > 0.0 ? 1 : 0;
      } else if (prop == "margin") {
        gapTop = gapBottom = zero ? 0 : 1;
      } else if (prop == "margin-top") {
        gapTop = zero ? 0 : 1;
      } else if (prop == "margin-bottom") {
        gapBottom = zero ? 0 : 1;
      } else if (prop == "display") {
        r.hidden = val == "none" ? 1 : 0;
      } else if (prop == "vertical-align") {
        r.super = val == "super" ? 1 : val == "sub" ? 2 : 0;
      }
    }
    pos = semi + 1;
  }
  if (gapTop >= 0 || gapBottom >= 0) r.noGap = (gapTop <= 0 && gapBottom <= 0) ? 1 : 0;
  return r;
}

// Element styles that apply before any stylesheet.
struct Element {
  std::string name;
  uint8_t span = 0;
  uint8_t heading = 0;
  uint8_t inset = 0;
  BlockAlign align = BlockAlign::Auto;
  bool indent = false;
  bool noGap = false;
  bool pre = false;
  bool hidden = false;
  bool block = false;
  int listNumber = -1;  // next number inside <ol>, -1 for bullets
};

class MarkupParser {
 public:
  MarkupParser(const CssSheet& css, bool fb2) : css_(css), fb2_(fb2) {}

  MarkupResult run(const std::string& in) {
    stack_.push_back({});
    size_t pos = 0;
    Tag tag;
    while (pos < in.size()) {
      if (in[pos] == '<') {
        if (in.compare(pos, 9, "<![CDATA[") == 0) {
          size_t e = in.find("]]>", pos + 9);
          if (e == std::string::npos) e = in.size();
          for (size_t i = pos + 9; i < e; ++i) addByte(in[i]);
          pos = std::min(in.size(), e + 3);
          continue;
        }
        pos = readTag(in, pos, tag);
        if (tag.name.empty()) continue;
        if (!tag.closing && !tag.selfClosing && oneOf(tag.name, {"script", "style", "binary"})) {
          const std::string close = "</" + tag.name;
          pos = in.find(close, pos);
          if (pos == std::string::npos) break;
          continue;
        }
        if (tag.closing) closeTag(tag.name);
        else openTag(tag);
        continue;
      }
      if (in[pos] == '&') {
        uint32_t cp = 0;
        if (size_t n = readEntity(in, pos, cp)) {
          addCodepoint(cp);
          pos += n;
          continue;
        }
      }
      addByte(in[pos++]);
    }
    flush();
    for (const auto& id : pendingIds_) out_.anchors.emplace(id, static_cast<uint32_t>(out_.text.size()));
    return std::move(out_);
  }

 private:
  const CssSheet& css_;
  bool fb2_;
  MarkupResult out_;
  std::vector<Element> stack_;
  std::vector<std::string> pendingIds_;
  std::string prefix_;       // list bullet waiting for its text
  bool inBlock_ = false;
  bool wantSpace_ = false;
  bool blankBefore_ = false;
  bool afterBreak_ = true;   // the last block was a heading, picture or divider
  TextBlock cur_;

  const Element& top() const { return stack_.back(); }

  void resolveIds() {
    for (const auto& id : pendingIds_) out_.anchors.emplace(id, static_cast<uint32_t>(out_.text.size()));
    pendingIds_.clear();
  }

  void beginBlock() {
    if (inBlock_) return;
    if (!out_.text.empty()) out_.text += "\n\n";
    resolveIds();
    const Element& e = top();
    cur_ = TextBlock{};
    cur_.start = static_cast<uint32_t>(out_.text.size());
    cur_.kind = e.heading ? BlockKind::Heading : BlockKind::Paragraph;
    cur_.level = e.heading;
    cur_.align = e.align;
    cur_.inset = std::min<uint8_t>(e.inset, 4);
    // Books leave the first paragraph after a heading unindented.
    cur_.firstLineIndent = e.indent && !e.heading && !afterBreak_ && e.align == BlockAlign::Auto;
    cur_.gapBefore = (e.noGap && !e.heading && !afterBreak_) ? 0 : (e.heading ? 14 : 10);
    if (blankBefore_) cur_.gapBefore = std::max<uint8_t>(cur_.gapBefore, 15);
    blankBefore_ = false;
    inBlock_ = true;
    wantSpace_ = false;
    if (!prefix_.empty()) {
      out_.text += prefix_;
      prefix_.clear();
    }
  }

  void flush() {
    wantSpace_ = false;
    if (!inBlock_) return;
    inBlock_ = false;
    std::string& t = out_.text;
    while (t.size() > cur_.start && isSpace(t.back())) t.pop_back();
    // Paragraphs holding only a non-breaking space are vertical space.
    size_t i = cur_.start;
    while (i + 1 < t.size() && t.compare(i, 2, "\xC2\xA0") == 0) i += 2;
    if (i >= t.size()) {
      t.resize(cur_.start);
      while (!t.empty() && t.back() == '\n') t.pop_back();
      while (!out_.spans.empty() && out_.spans.back().start >= t.size()) out_.spans.pop_back();
      blankBefore_ = true;
      return;
    }
    cur_.end = static_cast<uint32_t>(t.size());
    while (!out_.spans.empty() && out_.spans.back().start >= cur_.end) out_.spans.pop_back();
    if (!out_.spans.empty()) out_.spans.back().end = std::min(out_.spans.back().end, cur_.end);
    afterBreak_ = cur_.kind == BlockKind::Heading;
    out_.blocks.push_back(cur_);
  }

  void append(const char* s, size_t n) {
    const uint32_t from = static_cast<uint32_t>(out_.text.size());
    out_.text.append(s, n);
    if (const uint8_t style = top().span) {
      auto& sp = out_.spans;
      if (!sp.empty() && sp.back().end == from && sp.back().style == style) {
        sp.back().end = from + static_cast<uint32_t>(n);
      } else {
        sp.push_back({from, from + static_cast<uint32_t>(n), style});
      }
    }
  }

  void addVisible(const char* s, size_t n) {
    if (top().hidden) return;
    const bool space = wantSpace_ && inBlock_;
    beginBlock();
    if (space) {
      const char last = out_.text.empty() ? '\n' : out_.text.back();
      if (out_.text.size() > cur_.start && last != '\n' && last != ' ') {
        // The space between plain and styled words belongs to neither.
        const bool inside = !out_.spans.empty() && out_.spans.back().end == out_.text.size() &&
                            out_.spans.back().style == top().span;
        if (inside) append(" ", 1);
        else out_.text += ' ';
      }
    }
    wantSpace_ = false;
    if (!pendingIds_.empty()) resolveIds();
    append(s, n);
  }

  void addByte(char c) {
    if (isSpace(c)) {
      if (top().pre && !top().hidden) {
        if (!inBlock_ || c == '\r') return;
        if (c == '\n') append("\n", 1);
        // Indentation is kept; single spaces can still wrap.
        else if (out_.text.back() == '\n' || out_.text.back() == '\xA0') append("\xC2\xA0", 2);
        else append(" ", 1);
        return;
      }
      wantSpace_ = true;
      return;
    }
    addVisible(&c, 1);
  }

  void addCodepoint(uint32_t cp) {
    if (cp == 0xAD) return;  // soft hyphen
    if (cp < 0x80) {
      if (cp <= ' ') addByte(' ');
      else {
        char c = static_cast<char>(cp);
        addVisible(&c, 1);
      }
      return;
    }
    std::string s;
    appendUtf8(s, cp);
    addVisible(s.data(), s.size());
  }

  void addImage(const std::string& src) {
    if (src.empty() || top().hidden) return;
    flush();
    if (!out_.text.empty()) out_.text += "\n\n";
    resolveIds();
    TextBlock b;
    b.kind = BlockKind::Image;
    b.image = src;
    b.start = static_cast<uint32_t>(out_.text.size());
    out_.text += kImageChar;
    b.end = static_cast<uint32_t>(out_.text.size());
    out_.blocks.push_back(std::move(b));
    afterBreak_ = true;
    blankBefore_ = false;
  }

  void addRule() {
    flush();
    if (out_.blocks.empty()) return;
    TextBlock b;
    b.kind = BlockKind::Rule;
    b.start = b.end = static_cast<uint32_t>(out_.text.size());
    out_.blocks.push_back(std::move(b));
    afterBreak_ = true;
  }

  void applyRule(Element& e, const CssRule& r) {
    if (r.bold >= 0) e.span = static_cast<uint8_t>(r.bold ? (e.span | kSpanBold) : (e.span & ~kSpanBold));
    if (r.italic >= 0) e.span = static_cast<uint8_t>(r.italic ? (e.span | kSpanItalic) : (e.span & ~kSpanItalic));
    if (r.super > 0 && !e.block) e.span = static_cast<uint8_t>(e.span | (r.super == 1 ? kSpanSuper : kSpanSub));
    if (r.indent >= 0) e.indent = r.indent == 1;
    if (r.noGap >= 0 && e.block) e.noGap = r.noGap == 1;
    if (r.align >= 0) e.align = static_cast<BlockAlign>(r.align);
    if (r.hidden == 1) e.hidden = true;
  }

  void openTag(const Tag& tag) {
    const std::string& n = tag.name;
    if (n == "br") {
      if (top().hidden) return;
      wantSpace_ = false;
      if (inBlock_) append("\n", 1);
      return;
    }
    if (n == "empty-line") {
      flush();
      blankBefore_ = true;
      return;
    }
    const std::string id = markupAttr(tag.inner, "id");
    if (!id.empty()) {
      if (inBlock_ && !wantSpace_) out_.anchors.emplace(id, static_cast<uint32_t>(out_.text.size()));
      else pendingIds_.push_back(id);
    }
    if (n == "a") {
      const std::string name = markupAttr(tag.inner, "name");
      if (!name.empty() && name != id) pendingIds_.push_back(name);
    }
    if (n == "hr") {
      if (!top().hidden) addRule();
      return;
    }
    if (n == "img" || n == "image") {
      std::string src = markupAttr(tag.inner, "src");
      if (src.empty()) src = markupAttr(tag.inner, "href");
      addImage(decodeEntities(src));
      return;
    }
    if (oneOf(n, {"meta", "link", "input", "col", "wbr", "area", "base", "source", "track", "param", "embed"})) return;

    // Tags that authors often leave open.
    if (n == "p" || n == "li" || n == "dt" || n == "dd" || n == "tr" || n == "td" || n == "th") {
      for (size_t i = stack_.size(); i-- > 1;) {
        const std::string& open = stack_[i].name;
        if (open == n) {
          closeTag(n);
          break;
        }
        if (oneOf(open, {"ul", "ol", "dl", "table", "div", "body", "section", "blockquote"}) ||
            (n == "p" && open == "li")) break;
      }
    }

    Element e = top();
    e.name = n;
    e.block = false;
    e.listNumber = -1;
    const bool heading = n.size() == 2 && n[0] == 'h' && n[1] >= '1' && n[1] <= '6';
    if (heading || (fb2_ && (n == "title" || n == "subtitle"))) {
      e.block = true;
      e.heading = heading ? static_cast<uint8_t>(n[1] - '0') : (n == "title" ? 2 : 4);
      e.span |= kSpanBold;
      e.align = BlockAlign::Center;
    } else if (oneOf(n, {"p", "div", "section", "article", "header", "footer", "aside", "main", "nav", "body", "html",
                         "figure", "figcaption", "address", "ul", "ol", "dl", "dt", "dd", "li", "table", "caption",
                         "tr", "blockquote", "pre", "center", "poem", "stanza", "v", "epigraph", "cite", "annotation",
                         "text-author", "date", "fieldset"})) {
      // <cite> and <date> are inline in HTML and blocks in FB2.
      e.block = fb2_ || !(n == "cite" || n == "date");
      if (e.block) e.noGap = false;
    }
    if (n == "head" || n == "rt" || n == "rp" || n == "audio" || n == "video" || n == "iframe" || n == "math" ||
        n == "title") {
      if (!(fb2_ && n == "title")) e.hidden = true;
    }
    if (oneOf(n, {"b", "strong", "th", "dt", "caption"})) e.span |= kSpanBold;
    if (oneOf(n, {"i", "em", "emphasis", "dfn", "var"}) || n == "cite" || n == "epigraph" || n == "text-author") {
      e.span |= kSpanItalic;
    }
    if (n == "sup") e.span |= kSpanSuper;
    if (n == "sub") e.span |= kSpanSub;
    if (n == "pre") {
      e.pre = true;
      e.align = BlockAlign::Left;
    }
    if (n == "center" || n == "figcaption" || n == "caption") e.align = BlockAlign::Center;
    if (n == "text-author") e.align = BlockAlign::Right;
    if (n == "li" || n == "v" || n == "tr" || n == "dd" || n == "dt") e.noGap = true;
    if (n == "blockquote" || n == "ul" || n == "ol" || n == "dd" || n == "poem" || n == "epigraph" ||
        (fb2_ && n == "cite")) {
      e.inset = static_cast<uint8_t>(e.inset + 1);
      e.indent = false;
    }
    if (n == "ol") {
      const std::string start = markupAttr(tag.inner, "start");
      e.listNumber = start.empty() ? 1 : std::atoi(start.c_str());
    }

    applyCss(e, tag);
    if (fb2_ && n == "p" && !e.heading) {
      e.noGap = true;
      e.indent = true;
    }

    if (e.block) flush();
    if ((n == "td" || n == "th") && inBlock_) {
      wantSpace_ = true;
      addVisible("|", 1);
      wantSpace_ = true;
    }
    if (n == "li" && !e.hidden) {
      prefix_ = "\xE2\x80\xA2\xC2\xA0";
      Element& list = stack_.back();
      if (list.name == "ol") prefix_ = std::to_string(list.listNumber++) + ".\xC2\xA0";
    }
    if (n == "stanza") blankBefore_ = true;

    if (!tag.selfClosing) stack_.push_back(std::move(e));
    else if (e.block) flush();
  }

  void applyCss(Element& e, const Tag& tag) {
    if (!css_.empty()) {
      auto use = [&](const std::string& key) {
        auto it = css_.find(key);
        if (it != css_.end()) applyRule(e, it->second);
      };
      use(e.name);
      const std::string cls = markupAttr(tag.inner, "class");
      size_t i = 0;
      while (i < cls.size()) {
        while (i < cls.size() && isSpace(cls[i])) ++i;
        size_t j = i;
        while (j < cls.size() && !isSpace(cls[j])) ++j;
        if (j > i) {
          const std::string one = "." + cls.substr(i, j - i);
          use(one);
          use(e.name + one);
        }
        i = j;
      }
    }
    const std::string style = markupAttr(tag.inner, "style");
    if (!style.empty()) applyRule(e, parseDeclarations(style));
  }

  void closeTag(const std::string& name) {
    size_t i = stack_.size();
    while (i > 1 && stack_[i - 1].name != name) --i;
    if (i <= 1) return;
    bool block = false;
    for (size_t k = i - 1; k < stack_.size(); ++k) block = block || stack_[k].block;
    if (block) flush();
    if (name == "li") prefix_.clear();
    if (name == "stanza" || name == "poem") blankBefore_ = true;
    stack_.resize(i - 1);
  }
};

}  // namespace

void appendUtf8(std::string& out, uint32_t cp) {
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

std::string decodeEntities(const std::string& in) {
  std::string out;
  out.reserve(in.size());
  for (size_t i = 0; i < in.size();) {
    uint32_t cp = 0;
    size_t n = in[i] == '&' ? readEntity(in, i, cp) : 0;
    if (n == 0) {
      out.push_back(in[i++]);
      continue;
    }
    if (cp == 0xA0) out.push_back(' ');
    else if (cp != 0xAD) appendUtf8(out, cp);
    i += n;
  }
  return out;
}

std::string toUtf8(const std::string& raw) {
  if (raw.compare(0, 3, "\xEF\xBB\xBF") == 0) return raw.substr(3);
  if (raw.size() >= 2) {
    const unsigned char a = static_cast<unsigned char>(raw[0]), b = static_cast<unsigned char>(raw[1]);
    if ((a == 0xFF && b == 0xFE) || (a == 0xFE && b == 0xFF)) {
      const size_t hi = a == 0xFE ? 0 : 1;
      std::string out;
      out.reserve(raw.size());
      auto unit = [&](size_t i) {
        return static_cast<uint32_t>((static_cast<unsigned char>(raw[i + hi]) << 8) |
                                     static_cast<unsigned char>(raw[i + 1 - hi]));
      };
      for (size_t i = 2; i + 1 < raw.size(); i += 2) {
        uint32_t cp = unit(i);
        if (cp >= 0xD800 && cp < 0xDC00 && i + 3 < raw.size()) {
          cp = 0x10000 + ((cp - 0xD800) << 10) + (unit(i + 2) - 0xDC00);
          i += 2;
        }
        appendUtf8(out, cp);
      }
      return out;
    }
  }
  if (looksLikeUtf8(raw)) return raw;

  const std::string head = lower(raw.substr(0, 1024));
  if (head.find("koi8-r") != std::string::npos) return fromCodepage(raw, kKoi8r);
  if (head.find("windows-1251") != std::string::npos || head.find("cp1251") != std::string::npos) {
    return fromCodepage(raw, kCp1251);
  }
  if (head.find("windows-1252") != std::string::npos || head.find("iso-8859-1") != std::string::npos) {
    return fromCodepage(raw, kCp1252);
  }
  // Undeclared: Cyrillic text is mostly high bytes, Western European text has only a few.
  size_t high = 0, letters = 0;
  for (char ch : raw) {
    const unsigned char c = static_cast<unsigned char>(ch);
    if (c >= 0x80) ++high;
    if (c >= 0x80 || std::isalpha(c)) ++letters;
  }
  return high * 3 > letters ? fromCodepage(raw, kCp1251) : fromCodepage(raw, kCp1252);
}

std::string urlDecode(const std::string& in) {
  std::string out;
  for (size_t i = 0; i < in.size(); ++i) {
    if (in[i] == '%' && i + 2 < in.size() && std::isxdigit(static_cast<unsigned char>(in[i + 1])) &&
        std::isxdigit(static_cast<unsigned char>(in[i + 2]))) {
      out.push_back(static_cast<char>(std::strtoul(in.substr(i + 1, 2).c_str(), nullptr, 16)));
      i += 2;
    } else {
      out.push_back(in[i]);
    }
  }
  return out;
}

std::string decodeBase64(const std::string& in) {
  std::string out;
  out.reserve(in.size() * 3 / 4);
  uint32_t acc = 0;
  int bits = 0;
  for (char c : in) {
    int v;
    if (c >= 'A' && c <= 'Z') v = c - 'A';
    else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
    else if (c >= '0' && c <= '9') v = c - '0' + 52;
    else if (c == '+') v = 62;
    else if (c == '/') v = 63;
    else if (c == '=') break;
    else continue;
    acc = (acc << 6) | static_cast<uint32_t>(v);
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out.push_back(static_cast<char>((acc >> bits) & 0xFF));
    }
  }
  return out;
}

std::string markupAttr(const std::string& tag, const std::string& name) {
  size_t pos = 0;
  while ((pos = tag.find(name, pos)) != std::string::npos) {
    const bool startOk = pos > 0 && (isSpace(tag[pos - 1]) || tag[pos - 1] == ':');
    size_t i = pos + name.size();
    while (i < tag.size() && isSpace(tag[i])) ++i;
    if (startOk && i < tag.size() && tag[i] == '=') {
      ++i;
      while (i < tag.size() && isSpace(tag[i])) ++i;
      if (i >= tag.size()) return {};
      if (tag[i] == '"' || tag[i] == '\'') {
        size_t e = tag.find(tag[i], i + 1);
        return e == std::string::npos ? std::string() : tag.substr(i + 1, e - i - 1);
      }
      size_t e = i;
      while (e < tag.size() && !isSpace(tag[e])) ++e;
      return tag.substr(i, e - i);
    }
    pos += name.size();
  }
  return {};
}

void parseCss(const std::string& cssIn, CssSheet& out) {
  std::string css;
  css.reserve(cssIn.size());
  for (size_t i = 0; i < cssIn.size(); ++i) {
    if (cssIn.compare(i, 2, "/*") == 0) {
      size_t e = cssIn.find("*/", i + 2);
      if (e == std::string::npos) break;
      i = e + 1;
      continue;
    }
    css.push_back(cssIn[i]);
  }
  size_t pos = 0;
  while (pos < css.size()) {
    size_t open = css.find('{', pos);
    if (open == std::string::npos) break;
    std::string selectors = strip(css.substr(pos, open - pos));
    size_t semi = selectors.rfind(';');  // e.g. an @import before the rule
    if (semi != std::string::npos) selectors = strip(selectors.substr(semi + 1));
    size_t close = css.find('}', open);
    if (close == std::string::npos) break;
    if (!selectors.empty() && selectors[0] == '@') {
      // Skip the whole @media / @font-face block, including nested rules.
      int depth = 1;
      size_t i = open + 1;
      while (i < css.size() && depth > 0) {
        if (css[i] == '{') ++depth;
        else if (css[i] == '}') --depth;
        ++i;
      }
      pos = i;
      continue;
    }
    const CssRule rule = parseDeclarations(css.substr(open + 1, close - open - 1));
    size_t s = 0;
    while (s <= selectors.size()) {
      size_t comma = selectors.find(',', s);
      if (comma == std::string::npos) comma = selectors.size();
      const std::string sel = strip(selectors.substr(s, comma - s));
      // Only "tag", ".class" and "tag.class"; a combinator would need the whole tree.
      const bool simple = !sel.empty() && sel.find_first_of(" >+~:[#*") == std::string::npos &&
                          std::count(sel.begin(), sel.end(), '.') <= 1;
      if (simple) {
        size_t dot = sel.find('.');
        const std::string key = dot == std::string::npos ? lower(sel) : lower(sel.substr(0, dot)) + sel.substr(dot);
        mergeRule(out[key], rule);
      }
      s = comma + 1;
    }
    pos = close + 1;
  }
}

MarkupResult parseMarkup(const std::string& markup, const CssSheet& css, bool fb2) {
  return MarkupParser(css, fb2).run(markup);
}

namespace {

bool looksLikeChapterHeading(const std::string& line) {
  if (line.size() > 90 || line.empty()) return false;
  static const char* const kWords[] = {"chapter ", "part ", "book ", "Глава ", "ГЛАВА ", "Часть ", "ЧАСТЬ "};
  const std::string low = lower(line);
  for (const char* w : kWords) {
    const size_t n = std::strlen(w);
    const bool ascii = static_cast<unsigned char>(w[0]) < 0x80;
    if ((ascii ? low : line).compare(0, n, w) != 0) continue;
    // "Part of the reason..." is prose; a number or roman numeral follows in a heading.
    size_t e = n;
    while (e < line.size() && !isSpace(line[e]) && line[e] != '.' && line[e] != ':') ++e;
    const std::string num = low.substr(n, e - n);
    if (!num.empty() && num.find_first_not_of("0123456789ivxlc") == std::string::npos) return true;
  }
  return false;
}

}  // namespace

MarkupResult parsePlainText(const std::string& raw) {
  std::vector<std::string> lines;
  size_t pos = 0;
  while (pos <= raw.size()) {
    size_t nl = raw.find('\n', pos);
    if (nl == std::string::npos) nl = raw.size();
    lines.push_back(strip(raw.substr(pos, nl - pos)));
    pos = nl + 1;
  }

  // A hard-wrapped file has blank lines between paragraphs and many lines of similar length.
  size_t filled = 0, wrapLike = 0, blanks = 0;
  for (const auto& l : lines) {
    if (l.empty()) {
      ++blanks;
      continue;
    }
    ++filled;
    size_t chars = 0;
    for (char c : l) chars += (static_cast<unsigned char>(c) & 0xC0) != 0x80;
    if (chars >= 45 && chars <= 90) ++wrapLike;
  }
  const bool reflow = filled > 8 && wrapLike * 2 > filled && blanks * 15 > filled;

  MarkupResult out;
  std::string para;
  bool blank = false;
  auto emit = [&]() {
    if (para.empty()) return;
    if (!out.text.empty()) out.text += "\n\n";
    TextBlock b;
    b.start = static_cast<uint32_t>(out.text.size());
    out.text += para;
    b.end = static_cast<uint32_t>(out.text.size());
    b.gapBefore = blank ? 10 : 0;
    if (looksLikeChapterHeading(para)) {
      b.kind = BlockKind::Heading;
      b.level = 2;
      b.align = BlockAlign::Center;
      b.gapBefore = 14;
      out.spans.push_back({b.start, b.end, kSpanBold});
    }
    out.blocks.push_back(b);
    para.clear();
    blank = false;
  };
  for (const auto& l : lines) {
    if (l.empty()) {
      emit();
      blank = true;
    } else if (reflow) {
      if (!para.empty()) para += " ";
      para += l;
    } else {
      emit();
      para = l;
    }
  }
  emit();
  return out;
}

std::vector<TocLink> parseNavToc(const std::string& xhtml) {
  std::vector<TocLink> out;
  Tag tag;
  size_t pos = 0;
  bool inToc = false;
  int depth = 0;
  std::string href, label;
  bool inLink = false;
  while (pos < xhtml.size()) {
    if (xhtml[pos] != '<') {
      if (inLink) label.push_back(xhtml[pos]);
      ++pos;
      continue;
    }
    pos = readTag(xhtml, pos, tag);
    if (tag.name == "nav") {
      if (tag.closing) {
        if (inToc) break;
      } else {
        const std::string type = markupAttr(tag.inner, "type");
        inToc = type == "toc" || type.rfind("toc ", 0) == 0;
      }
    } else if (inToc && tag.name == "ol") {
      depth += tag.closing ? -1 : 1;
    } else if (inToc && tag.name == "a") {
      if (!tag.closing) {
        href = markupAttr(tag.inner, "href");
        label.clear();
        inLink = true;
      } else if (inLink) {
        inLink = false;
        const std::string title = parseMarkup(label, {}).text;
        if (!title.empty() && !href.empty()) out.push_back({title, decodeEntities(href), std::max(0, depth - 1)});
      }
    } else if (inLink && tag.closing) {
      label.push_back(' ');
    }
  }
  return out;
}

std::vector<TocLink> parseNcxToc(const std::string& ncx) {
  std::vector<TocLink> out;
  Tag tag;
  size_t pos = 0;
  int depth = 0;
  bool inText = false;
  std::string label;
  while (pos < ncx.size()) {
    if (ncx[pos] != '<') {
      if (inText) label.push_back(ncx[pos]);
      ++pos;
      continue;
    }
    pos = readTag(ncx, pos, tag);
    if (tag.name == "navpoint") {
      depth += tag.closing ? -1 : 1;
    } else if (tag.name == "text") {
      inText = !tag.closing && !tag.selfClosing;
      if (inText) label.clear();
    } else if (tag.name == "content" && !tag.closing && depth > 0) {
      const std::string title = parseMarkup(label, {}).text;
      const std::string src = markupAttr(tag.inner, "src");
      if (!title.empty() && !src.empty()) out.push_back({title, decodeEntities(src), depth - 1});
    }
  }
  return out;
}

}  // namespace clara
