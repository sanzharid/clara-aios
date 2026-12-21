#include "core/BookLibrary.h"
#include "core/ImageDecoder.h"

#include <ArduinoJson.h>
#include "miniz.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>

namespace fs = std::filesystem;

namespace clara {

namespace {

std::string toLower(std::string s) {
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

bool endsWith(const std::string& s, const std::string& suffix) {
  return s.size() >= suffix.size() &&
         s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

std::string trim(std::string s) {
  while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
  size_t b = 0;
  while (b < s.size() && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
  return s.substr(b);
}

bool isImageFilename(const std::string& name) {
  std::string low = toLower(name);
  return endsWith(low, ".jpg") || endsWith(low, ".jpeg") || endsWith(low, ".png") ||
         endsWith(low, ".bmp") || endsWith(low, ".gif");
}

bool naturalLess(const std::string& a, const std::string& b) {
  size_t ia = 0, ib = 0;
  while (ia < a.size() && ib < b.size()) {
    if (std::isdigit(static_cast<unsigned char>(a[ia])) &&
        std::isdigit(static_cast<unsigned char>(b[ib]))) {
      while (ia < a.size() && a[ia] == '0') ++ia;
      while (ib < b.size() && b[ib] == '0') ++ib;
      size_t ja = ia, jb = ib;
      while (ja < a.size() && std::isdigit(static_cast<unsigned char>(a[ja]))) ++ja;
      while (jb < b.size() && std::isdigit(static_cast<unsigned char>(b[jb]))) ++jb;
      size_t lenA = ja - ia, lenB = jb - ib;
      if (lenA != lenB) return lenA < lenB;
      int cmp = a.compare(ia, lenA, b, ib, lenB);
      if (cmp != 0) return cmp < 0;
      ia = ja;
      ib = jb;
    } else {
      unsigned char ca = static_cast<unsigned char>(std::tolower(static_cast<unsigned char>(a[ia])));
      unsigned char cb = static_cast<unsigned char>(std::tolower(static_cast<unsigned char>(b[ib])));
      if (ca != cb) return ca < cb;
      ++ia;
      ++ib;
    }
  }
  return ia == a.size() && ib < b.size();
}

std::string slugForPath(const std::string& s) {
  uint32_t h = 2166136261u;
  for (unsigned char c : s) {
    h ^= c;
    h *= 16777619u;
  }
  char buf[32];
  std::snprintf(buf, sizeof(buf), "book_%08x", h);
  return std::string(buf);
}

bool readFileBytes(const std::string& path, std::string& out) {
  std::ifstream ifs(path, std::ios::binary);
  if (!ifs) return false;
  std::ostringstream oss;
  oss << ifs.rdbuf();
  out = oss.str();
  return true;
}

std::string stripHtmlToText(const std::string& html) { return parseMarkup(html, {}).text; }

std::string extractXmlAttr(const std::string& tag, const std::string& attrName) {
  std::string key = attrName + "=";
  size_t p = tag.find(key);
  if (p == std::string::npos) return {};
  size_t q = p + key.size();
  if (q >= tag.size()) return {};
  char quote = tag[q];
  if (quote != '"' && quote != '\'') return {};
  size_t e = tag.find(quote, q + 1);
  if (e == std::string::npos) return {};
  return tag.substr(q + 1, e - (q + 1));
}

std::string extractTagInner(const std::string& xml, const std::string& tagSuffix) {
  size_t pos = 0;
  while (pos < xml.size()) {
    size_t lt = xml.find('<', pos);
    if (lt == std::string::npos) break;
    size_t gt = xml.find('>', lt);
    if (gt == std::string::npos) break;
    std::string inside = xml.substr(lt + 1, gt - lt - 1);
    std::string name = inside;
    size_t sp = name.find_first_of(" \t\r\n");
    if (sp != std::string::npos) name = name.substr(0, sp);
    if (endsWith(toLower(name), toLower(tagSuffix))) {
      size_t closeLt = xml.find("</", gt + 1);
      if (closeLt != std::string::npos) {
        return trim(stripHtmlToText(xml.substr(gt + 1, closeLt - (gt + 1))));
      }
    }
    pos = gt + 1;
  }
  return {};
}

std::string normalizeZipPath(const std::string& baseDir, const std::string& rel) {
  std::string combined = baseDir.empty() ? rel : (baseDir + "/" + rel);
  std::vector<std::string> parts;
  std::istringstream iss(combined);
  std::string seg;
  while (std::getline(iss, seg, '/')) {
    if (seg.empty() || seg == ".") continue;
    if (seg == "..") {
      if (!parts.empty()) parts.pop_back();
    } else {
      parts.push_back(seg);
    }
  }
  std::string res;
  for (size_t i = 0; i < parts.size(); ++i) {
    if (i > 0) res += "/";
    res += parts[i];
  }
  return res;
}

bool readZipEntry(mz_zip_archive& zip, const std::string& targetPath, std::string& out) {
  int idx = mz_zip_reader_locate_file(&zip, targetPath.c_str(), nullptr, 0);
  if (idx < 0) return false;
  size_t sz = 0;
  void* ptr = mz_zip_reader_extract_to_heap(&zip, static_cast<mz_uint>(idx), &sz, 0);
  if (!ptr) return false;
  out.assign(static_cast<const char*>(ptr), sz);
  mz_free(ptr);
  return true;
}

std::vector<BookChapter> splitIntoChapters(const std::string& text, const std::string& prefix = "Section") {
  std::vector<BookChapter> out;
  if (text.empty()) {
    out.push_back({prefix + " 1", "", "(Empty document)", {}, {}});
    return out;
  }
  size_t pos = 0;
  int idx = 1;
  while (pos < text.size()) {
    size_t end = std::min(text.size(), pos + 8000);
    if (end < text.size()) {
      size_t nl = text.find("\n\n", end);
      if (nl != std::string::npos && nl - pos < 12000) end = nl;
    }
    BookChapter ch;
    ch.title = prefix + " " + std::to_string(idx++);
    ch.text = text.substr(pos, end - pos);
    out.push_back(std::move(ch));
    pos = end;
    while (pos < text.size() && (text[pos] == '\n' || text[pos] == '\r')) ++pos;
  }
  return out;
}

BookChapter chapterFromMarkup(MarkupResult&& m, const std::string& title, const std::string& href) {
  BookChapter ch;
  ch.title = title;
  ch.href = href;
  ch.text = std::move(m.text);
  ch.blocks = std::move(m.blocks);
  ch.spans = std::move(m.spans);
  return ch;
}

BookChapter messageChapter(const std::string& title, const std::string& message) {
  BookChapter ch;
  ch.title = title;
  ch.text = message;
  return ch;
}

std::string blockText(const BookChapter& ch, const TextBlock& b, size_t maxBytes = 120) {
  std::string t = ch.text.substr(b.start, b.end - b.start);
  std::replace(t.begin(), t.end(), '\n', ' ');
  if (t.size() > maxBytes) {
    t.resize(maxBytes);
    while (!t.empty() && (static_cast<unsigned char>(t.back()) & 0xC0) == 0x80) t.pop_back();
    if (!t.empty()) t.pop_back();
    t += "...";
  }
  return t;
}

// Contents for books without their own: every heading of levels 1-3.
void addHeadingsToToc(BookEntry& book, int chapterIdx) {
  const BookChapter& ch = book.chapters[static_cast<size_t>(chapterIdx)];
  for (const auto& b : ch.blocks) {
    if (b.kind == BlockKind::Heading && b.level <= 3) {
      book.toc.push_back({blockText(ch, b), std::max(0, b.level - 1), chapterIdx, b.start});
    }
  }
}

// Splits "dir/file.xhtml#anchor" (relative to baseDir) into an archive path and an anchor.
std::string resolveHref(const std::string& baseDir, const std::string& href, std::string& anchor) {
  size_t hash = href.find('#');
  anchor = hash == std::string::npos ? std::string() : urlDecode(href.substr(hash + 1));
  return normalizeZipPath(baseDir, urlDecode(href.substr(0, hash)));
}

std::string dirOf(const std::string& path) {
  size_t slash = path.find_last_of('/');
  return slash == std::string::npos ? std::string() : path.substr(0, slash);
}

// The text of an FB2 section's own <title>, on one line.
std::string extractTitle(const std::string& section) {
  size_t open = section.find("<title");
  size_t close = section.find("</title>");
  if (open == std::string::npos || close == std::string::npos || close < open) return {};
  std::string t = parseMarkup(section.substr(open, close - open), {}, true).text;
  std::string out;
  for (char c : t) {
    if (c == '\n') c = ' ';
    if (c != ' ' || (!out.empty() && out.back() != ' ')) out.push_back(c);
  }
  return trim(out);
}

std::string extractPdfStreamText(const std::string& stream) {
  std::string out;
  bool inBt = false;
  size_t i = 0;
  while (i < stream.size()) {
    if (!inBt) {
      size_t bt = stream.find("BT", i);
      if (bt == std::string::npos) break;
      bool leftOk = (bt == 0 || std::isspace(static_cast<unsigned char>(stream[bt - 1])));
      bool rightOk = (bt + 2 >= stream.size() || std::isspace(static_cast<unsigned char>(stream[bt + 2])));
      if (leftOk && rightOk) {
        inBt = true;
        i = bt + 2;
      } else {
        i = bt + 2;
      }
      continue;
    }

    if (i + 1 < stream.size() && stream[i] == 'E' && stream[i + 1] == 'T' &&
        (i == 0 || std::isspace(static_cast<unsigned char>(stream[i - 1]))) &&
        (i + 2 >= stream.size() || std::isspace(static_cast<unsigned char>(stream[i + 2])))) {
      inBt = false;
      if (!out.empty() && out.back() != '\n') out.push_back('\n');
      i += 2;
      continue;
    }

    if (stream[i] == '(') {
      ++i;
      int depth = 1;
      std::string lit;
      while (i < stream.size() && depth > 0) {
        char c = stream[i++];
        if (c == '\\' && i < stream.size()) {
          char esc = stream[i++];
          if (esc == 'n') lit.push_back('\n');
          else if (esc == 'r') {}
          else if (esc == 't') lit.push_back(' ');
          else if (esc == '(' || esc == ')' || esc == '\\') lit.push_back(esc);
          else if (esc >= '0' && esc <= '7') {
            int oct = esc - '0';
            for (int k = 0; k < 2 && i < stream.size() && stream[i] >= '0' && stream[i] <= '7'; ++k) {
              oct = oct * 8 + (stream[i++] - '0');
            }
            if (oct >= 32 && oct < 127) lit.push_back(static_cast<char>(oct));
          }
        } else if (c == '(') {
          ++depth;
          lit.push_back(c);
        } else if (c == ')') {
          --depth;
          if (depth > 0) lit.push_back(c);
        } else if (static_cast<unsigned char>(c) >= 32 && static_cast<unsigned char>(c) < 127) {
          lit.push_back(c);
        }
      }
      if (!lit.empty()) out += lit;
      continue;
    }

    if (stream[i] == 'T' && i + 1 < stream.size() && (stream[i + 1] == 'd' || stream[i + 1] == 'D' || stream[i + 1] == '*')) {
      if (!out.empty() && out.back() != ' ' && out.back() != '\n') out.push_back(' ');
      i += 2;
      continue;
    }
    ++i;
  }
  return out;
}

// Most .zip files on a reader are fonts, plugins or backups; a comic is mostly pictures.
bool isComicArchive(const std::string& path) {
  mz_zip_archive zip{};
  if (!mz_zip_reader_init_file(&zip, path.c_str(), 0)) return false;
  int files = 0, images = 0;
  for (mz_uint i = 0; i < mz_zip_reader_get_num_files(&zip); ++i) {
    mz_zip_archive_file_stat st;
    if (!mz_zip_reader_file_stat(&zip, i, &st) || mz_zip_reader_is_file_a_directory(&zip, i)) continue;
    ++files;
    if (isImageFilename(toLower(st.m_filename))) ++images;
  }
  mz_zip_reader_end(&zip);
  return images > 0 && images * 2 >= files;
}

}  // namespace

void BookLibrary::init(const std::string& dataDir, const std::string& booksDir) {
  dataDir_ = dataDir;
  booksDir_ = booksDir;
  rescan();
}

void BookLibrary::seedBuiltinBook() {
  BookEntry master;
  master.id = "master-emissary";
  master.title = "The Master and His Emissary";
  master.author = "Iain McGilchrist";
  master.format = "BUILTIN";
  master.loaded = true;
  master.currentChapter = 1;
  master.progressPct = 42.0f;

  master.chapters = {
      {"Ch. 1: The Divided Brain", "ch1",
       "The brain is divided into two hemispheres that look superficially symmetrical, yet their ways of "
       "attending to the world could hardly be more different. Attention is not merely a cognitive spotlight; "
       "it determines what kind of reality comes into view for us.\n\n"
       "The right hemisphere sustains broad, vigilant, open attention—perceiving context, embodied presence, "
       "and living wholes before breaking them into parts. By contrast, the left hemisphere deploys narrow, "
       "focused attention designed to grasp, categorize, and manipulate isolated fragments.\n\n"
       "Healthy thought depends on a cooperative cycle: experience begins in the holistic breadth of the right "
       "hemisphere, passes to the left for clarification and analysis, and returns to the right to be "
       "re-integrated into lived meaning."},

      {"Ch. 7: The Primacy of the Right Hemisphere", "ch7",
       "Chapter 7: The Primacy of the Right Hemisphere has become, in our technological era, an urgent inquiry "
       "into how we know the world. Holistic perception precedes analytical division, and it is only within "
       "the whole that parts acquire genuine significance.\n\n"
       "Gestalt perception vs. analytical division is the defining tension of cognitive architecture and "
       "human understanding. When the right hemisphere encounters novel gestalt experiences, it holds the "
       "living, unparsed sensory whole together before the left hemisphere categorizes, labels, and abstracts "
       "isolated features into rigid schemas.\n\n"
       "In the concerted interplay between hemispheres, metaphor, tacit knowledge, and embodied context guide "
       "understanding prior to explicit calculation. Yet when technological systems reward speed, fragmentation, "
       "and disembodied metrics, the emissary forgets the master—mistaking the map for the territory and "
       "utility for wisdom.\n\n"
       "Deep reading on calm, reflective surfaces restores the breadth of attention required to synthesize "
       "ideas across chapters, connect insights into a second brain, and engage in active recall rather than "
       "passive consumption."},

      {"Ch. 8: The Triumph of the Left", "ch8",
       "When the left hemisphere operates without the grounding context of the right, certainty replaces "
       "understanding. Representation becomes self-referential, and efficiency eclipses meaning.\n\n"
       "To reclaim balance in an age of ambient computation, tools must serve human contemplation rather than "
       "competing for fragmented attention. Quiet interfaces, explicit citations, and deliberate spaced recall "
       "preserve the sovereignty of the reader."},
  };

  for (auto& ch : master.chapters) {
    MarkupResult m = parsePlainText(ch.title + "\n\n" + ch.text);
    m.blocks.front().kind = BlockKind::Heading;
    m.blocks.front().level = 2;
    m.blocks.front().align = BlockAlign::Center;
    m.spans.insert(m.spans.begin(), {m.blocks.front().start, m.blocks.front().end, kSpanBold});
    ch = chapterFromMarkup(std::move(m), ch.title, ch.href);
  }
  finalizeBook(master);
  books_.push_back(std::move(master));
}

void BookLibrary::rescan() {
  books_.clear();
  imageSizes_.clear();
  covers_.clear();
  if (includeSampleBook_) seedBuiltinBook();
  scanBooksDir();
  loadProgress();
}

void BookLibrary::scanBooksDir() {
  if (booksDir_.empty()) return;
  std::error_code ec;
  if (!fs::is_directory(booksDir_, ec)) return;

  std::vector<fs::path> found;
  int depthLimit = 4;

  auto walk = [&](auto& self, const fs::path& dir, int depth) -> void {
    if (depth > depthLimit) return;
    std::error_code lec;
    for (const auto& entry : fs::directory_iterator(dir, lec)) {
      std::string name = entry.path().filename().string();
      if (name.empty() || name[0] == '.') continue;
      if (name == "System Volume Information" || name == "ClaraVault" || name == "Transcripts") continue;
#ifdef CLARA_KINDLE
      if (name == "system" || name == "extensions" || name == "koreader" ||
          name == "mrpackages" || name == "libkh" || name == "apps" ||
          name == "mesquito" || name == "kpm" || name == "clara" ||
          name == "fonts" || name == "dictionaries" || name == "shortcutbrowser" ||
          name == "amazon-cover-bug" || name == "kindle_hid_passthrough" ||
          name == "KindleForge" || name == "kwordle" || endsWith(toLower(name), ".sdr")) {
        continue;
      }
#endif
      if (entry.is_directory(lec)) {
        self(self, entry.path(), depth + 1);
      } else if (entry.is_regular_file(lec)) {
        std::string low = toLower(name);
        if (endsWith(low, ".kepub.epub") || endsWith(low, ".epub") ||
            endsWith(low, ".cbz") || endsWith(low, ".zip") ||
            endsWith(low, ".fb2") || endsWith(low, ".fb2.zip") ||
            endsWith(low, ".pdf") || endsWith(low, ".html") ||
            endsWith(low, ".htm") || endsWith(low, ".xhtml") ||
            endsWith(low, ".rtf") || endsWith(low, ".txt") ||
            endsWith(low, ".md") || isImageFilename(low)) {
          found.push_back(entry.path());
        }
      }
    }
  };
  walk(walk, fs::path(booksDir_), 0);

  std::sort(found.begin(), found.end());
  for (const auto& p : found) {
    BookEntry b;
    b.path = p.string();
    b.id = slugForPath(b.path);
    std::string fname = p.stem().string();
    std::string low = toLower(p.filename().string());
    if (endsWith(low, ".kepub.epub")) {
      b.format = "KEPUB";
      fname = p.filename().string();
      fname = fname.substr(0, fname.size() - 11);
    } else if (endsWith(low, ".fb2.zip")) {
      b.format = "FB2";
      fname = p.filename().string();
      fname = fname.substr(0, fname.size() - 8);
    } else if (endsWith(low, ".epub")) {
      b.format = "EPUB";
    } else if (endsWith(low, ".cbz") || endsWith(low, ".zip")) {
      b.format = "CBZ";
      b.isImageBook = true;
      b.fileShelf = endsWith(low, ".cbz") || isComicArchive(b.path) ? BookShelf::Manga : BookShelf::Files;
    } else if (endsWith(low, ".pdf")) {
      b.format = "PDF";
    } else if (endsWith(low, ".fb2")) {
      b.format = "FB2";
    } else if (endsWith(low, ".html") || endsWith(low, ".htm") || endsWith(low, ".xhtml")) {
      b.format = "HTML";
      b.fileShelf = BookShelf::Files;
    } else if (endsWith(low, ".rtf")) {
      b.format = "RTF";
    } else if (endsWith(low, ".md")) {
      b.format = "MD";
      b.fileShelf = BookShelf::Files;
    } else if (endsWith(low, ".txt")) {
      b.format = "TXT";
      b.fileShelf = BookShelf::Files;
    } else if (isImageFilename(low)) {
      b.format = "IMG";
      b.isImageBook = true;
      b.fileShelf = BookShelf::Files;
    }

    size_t dash = fname.find(" - ");
    if (dash != std::string::npos) {
      b.title = trim(fname.substr(0, dash));
      b.author = trim(fname.substr(dash + 3));
    } else {
      b.title = fname;
      std::string parentName = p.parent_path().filename().string();
      b.author = (!parentName.empty() && p.parent_path() != fs::path(booksDir_))
                     ? parentName
                     : (b.fileShelf == BookShelf::Manga ? "Manga / Comic" : "Local Library");
    }
    books_.push_back(std::move(b));
  }
}

BookEntry* BookLibrary::findById(const std::string& id) {
  for (auto& b : books_) {
    if (b.id == id) return &b;
  }
  return nullptr;
}

std::string BookLibrary::firstBookId() const {
  for (const auto& b : books_) {
    if (!b.hidden && b.shelf() != BookShelf::Files) return b.id;
  }
  return {};
}

size_t BookLibrary::visibleBookCount() const {
  return static_cast<size_t>(std::count_if(books_.begin(), books_.end(), [](const BookEntry& b) {
    return !b.hidden && b.shelf() != BookShelf::Files;
  }));
}

namespace {
std::string findOpf(mz_zip_archive& zip) {
  std::string container;
  if (readZipEntry(zip, "META-INF/container.xml", container)) {
    const size_t p = container.find("full-path=");
    const std::string path = p != std::string::npos ? extractXmlAttr(container.substr(p), "full-path") : std::string();
    if (!path.empty()) return path;
  }
  const mz_uint num = mz_zip_reader_get_num_files(&zip);
  for (mz_uint i = 0; i < num; ++i) {
    mz_zip_archive_file_stat st{};
    if (mz_zip_reader_file_stat(&zip, i, &st) && endsWith(toLower(st.m_filename), ".opf")) return st.m_filename;
  }
  return {};
}
}  // namespace

bool BookLibrary::loadEpub(BookEntry& book) {
  mz_zip_archive zip{};
  if (!mz_zip_reader_init_file(&zip, book.path.c_str(), 0)) return false;

  const std::string opfPath = findOpf(zip);
  if (opfPath.empty()) {
    mz_zip_reader_end(&zip);
    return false;
  }

  std::string opfXml;
  if (!readZipEntry(zip, opfPath, opfXml)) {
    mz_zip_reader_end(&zip);
    return false;
  }

  std::string opfTitle = extractTagInner(opfXml, "title");
  std::string opfAuthor = extractTagInner(opfXml, "creator");
  if (!opfTitle.empty()) book.title = opfTitle;
  if (!opfAuthor.empty()) book.author = opfAuthor;

  const std::string opfDir = dirOf(opfPath);
  std::map<std::string, std::string> manifest;
  std::vector<std::string> cssPaths;
  std::string navPath, ncxPath;
  std::vector<std::string> spineIds;
  size_t pos = 0;
  std::string anchor;
  while (pos < opfXml.size()) {
    size_t lt = opfXml.find('<', pos);
    if (lt == std::string::npos) break;
    size_t gt = opfXml.find('>', lt);
    if (gt == std::string::npos) break;
    std::string tag = opfXml.substr(lt + 1, gt - lt - 1);
    std::string lowTag = toLower(tag);
    if (lowTag.rfind("item ", 0) == 0 || lowTag.rfind("opf:item ", 0) == 0) {
      std::string id = extractXmlAttr(tag, "id");
      std::string href = extractXmlAttr(tag, "href");
      if (!id.empty() && !href.empty()) {
        const std::string path = resolveHref(opfDir, decodeEntities(href), anchor);
        manifest[id] = path;
        const std::string type = toLower(markupAttr(tag, "media-type"));
        if (type == "text/css") cssPaths.push_back(path);
        if (type == "application/x-dtbncx+xml") ncxPath = path;
        const std::string props = " " + markupAttr(tag, "properties") + " ";
        if (props.find(" nav ") != std::string::npos) navPath = path;
      }
    } else if (lowTag.rfind("itemref ", 0) == 0 || lowTag.rfind("opf:itemref ", 0) == 0) {
      std::string idref = extractXmlAttr(tag, "idref");
      if (!idref.empty()) spineIds.push_back(idref);
    }
    pos = gt + 1;
  }

  CssSheet css;
  for (const auto& path : cssPaths) {
    std::string sheet;
    if (readZipEntry(zip, path, sheet)) parseCss(sheet, css);
  }

  std::vector<TocLink> links;
  std::string tocDir, tocXml;
  if (!navPath.empty() && readZipEntry(zip, navPath, tocXml)) {
    links = parseNavToc(toUtf8(tocXml));
    tocDir = dirOf(navPath);
  }
  if (links.empty() && !ncxPath.empty() && readZipEntry(zip, ncxPath, tocXml)) {
    links = parseNcxToc(toUtf8(tocXml));
    tocDir = dirOf(ncxPath);
  }

  book.chapters.clear();
  book.toc.clear();
  std::map<std::string, int> chapterByPath;
  std::vector<std::unordered_map<std::string, uint32_t>> anchors;
  for (const auto& idref : spineIds) {
    auto it = manifest.find(idref);
    if (it == manifest.end()) continue;
    const std::string& entryPath = it->second;
    std::string html;
    if (!readZipEntry(zip, entryPath, html)) continue;
    html = toUtf8(html);

    // A <style> block in the page itself comes on top of the shared stylesheets.
    CssSheet pageCss;
    size_t st = html.find("<style");
    if (st != std::string::npos) {
      size_t open = html.find('>', st), close = html.find("</style", st);
      if (open != std::string::npos && close != std::string::npos && open < close) {
        pageCss = css;
        parseCss(html.substr(open + 1, close - open - 1), pageCss);
      }
    }
    MarkupResult m = parseMarkup(html, pageCss.empty() ? css : pageCss);
    if (m.blocks.empty()) continue;
    const std::string dir = dirOf(entryPath);
    for (auto& b : m.blocks) {
      if (b.kind == BlockKind::Image) b.image = resolveHref(dir, b.image, anchor);
    }
    chapterByPath.emplace(entryPath, static_cast<int>(book.chapters.size()));
    anchors.push_back(std::move(m.anchors));
    book.chapters.push_back(chapterFromMarkup(std::move(m), "", entryPath));
  }
  mz_zip_reader_end(&zip);

  for (const auto& l : links) {
    auto it = chapterByPath.find(resolveHref(tocDir, l.href, anchor));
    if (it == chapterByPath.end()) continue;
    TocEntry e{l.title, l.depth, it->second, 0};
    const auto& ids = anchors[static_cast<size_t>(it->second)];
    auto a = ids.find(anchor);
    if (!anchor.empty() && a != ids.end()) e.offset = a->second;
    book.toc.push_back(std::move(e));
  }
  if (book.chapters.empty()) {
    book.chapters.push_back(messageChapter("Document", "No readable text sections found in this EPUB."));
  }
  book.loaded = true;
  return true;
}

bool BookLibrary::loadCbzOrZip(BookEntry& book) {
  mz_zip_archive zip{};
  if (!mz_zip_reader_init_file(&zip, book.path.c_str(), 0)) return false;

  book.imageEntries.clear();
  mz_uint num = mz_zip_reader_get_num_files(&zip);
  for (mz_uint i = 0; i < num; ++i) {
    mz_zip_archive_file_stat st{};
    if (!mz_zip_reader_file_stat(&zip, i, &st)) continue;
    if (st.m_is_directory) continue;
    std::string fname = st.m_filename;
    if (fname.find("__MACOSX") != std::string::npos) continue;
    size_t sl = fname.find_last_of('/');
    std::string base = (sl == std::string::npos) ? fname : fname.substr(sl + 1);
    if (base.empty() || base[0] == '.') continue;
    if (isImageFilename(fname)) {
      book.imageEntries.push_back(std::move(fname));
    }
  }
  mz_zip_reader_end(&zip);

  std::sort(book.imageEntries.begin(), book.imageEntries.end(), naturalLess);
  book.isImageBook = !book.imageEntries.empty();
  book.loaded = true;
  if (!book.isImageBook) {
    book.chapters.push_back(messageChapter("Archive", "No supported JPG/PNG/BMP/GIF pages found in archive."));
  }
  return book.isImageBook;
}

bool BookLibrary::loadSingleImage(BookEntry& book) {
  book.imageEntries = {book.path};
  book.isImageBook = true;
  book.loaded = true;
  return true;
}

bool BookLibrary::loadFb2(BookEntry& book, std::string* coverId) {
  std::string xml;
  if (endsWith(toLower(book.path), ".zip")) {
    mz_zip_archive zip{};
    if (!mz_zip_reader_init_file(&zip, book.path.c_str(), 0)) return false;
    mz_uint num = mz_zip_reader_get_num_files(&zip);
    for (mz_uint i = 0; i < num; ++i) {
      mz_zip_archive_file_stat st{};
      if (mz_zip_reader_file_stat(&zip, i, &st) && endsWith(toLower(st.m_filename), ".fb2")) {
        readZipEntry(zip, st.m_filename, xml);
        break;
      }
    }
    mz_zip_reader_end(&zip);
  } else {
    readFileBytes(book.path, xml);
  }
  if (xml.empty()) return false;
  xml = toUtf8(xml);

  std::string t = extractTagInner(xml, "book-title");
  if (!t.empty()) book.title = t;
  std::string first = extractTagInner(xml, "first-name");
  std::string last = extractTagInner(xml, "last-name");
  if (!first.empty() || !last.empty()) book.author = trim(first + " " + last);

  book.chapters.clear();
  book.toc.clear();
  book.embeddedImages.clear();

  // Pictures are stored as base64 after the text.
  for (size_t p = xml.find("<binary"); p != std::string::npos; p = xml.find("<binary", p)) {
    size_t gt = xml.find('>', p);
    size_t end = xml.find("</binary", p);
    if (gt == std::string::npos || end == std::string::npos || gt > end) break;
    const std::string id = markupAttr(xml.substr(p + 1, gt - p - 1), "id");
    if (!id.empty()) book.embeddedImages[id] = decodeBase64(xml.substr(gt + 1, end - gt - 1));
    p = end;
  }

  if (coverId) {  // only the cover is wanted
    const size_t from = xml.find("<coverpage");
    const size_t img = from == std::string::npos ? from : xml.find("<image", from);
    const size_t gt = img == std::string::npos ? img : xml.find('>', img);
    if (gt == std::string::npos) return false;
    const std::string tag = xml.substr(img + 1, gt - img - 1);
    const size_t hash = tag.find('#');
    if (hash == std::string::npos) return false;
    *coverId = tag.substr(hash + 1, tag.find_first_of("\"'", hash) - hash - 1);
    return true;
  }

  // Every <section> starts a chapter. One that only holds a title ("Part One") is
  // shown together with the first chapter inside it.
  std::string carry;
  std::vector<std::pair<std::string, int>> carryTitles;
  auto addChunk = [&](const std::string& chunk, int depth) {
    const std::string title = chunk.compare(0, 8, "<section") == 0 ? extractTitle(chunk) : std::string();
    if (!title.empty()) carryTitles.push_back({title, std::max(0, depth - 1)});
    carry += chunk;
    MarkupResult m = parseMarkup(carry, {}, true);
    const bool onlyTitles = std::all_of(m.blocks.begin(), m.blocks.end(),
                                        [](const TextBlock& b) { return b.kind == BlockKind::Heading; });
    if (onlyTitles) return;
    carry.clear();
    const int idx = static_cast<int>(book.chapters.size());
    size_t from = 0;
    for (const auto& [name, d] : carryTitles) {
      uint32_t offset = 0;
      for (; from < m.blocks.size(); ++from) {
        if (m.blocks[from].kind != BlockKind::Heading) continue;
        offset = m.blocks[from].start;
        // A title can be several lines, each its own paragraph.
        while (from < m.blocks.size() && m.blocks[from].kind == BlockKind::Heading &&
               m.blocks[from].start < offset + name.size()) ++from;
        break;
      }
      book.toc.push_back({name, d, idx, offset});
    }
    carryTitles.clear();
    for (auto& b : m.blocks) {
      if (!b.image.empty() && b.image[0] == '#') b.image.erase(0, 1);
    }
    book.chapters.push_back(chapterFromMarkup(std::move(m), "", ""));
  };

  int bodyIdx = 0;
  for (size_t p = xml.find("<body"); p != std::string::npos; p = xml.find("<body", p), ++bodyIdx) {
    size_t end = xml.find("</body>", p);
    if (end == std::string::npos) end = xml.size();
    const std::string body = xml.substr(p, end - p);
    p = end;
    if (bodyIdx > 0) {  // footnotes
      MarkupResult m = parseMarkup(body, {}, true);
      if (m.blocks.empty()) continue;
      book.toc.push_back({"Notes", 0, static_cast<int>(book.chapters.size()), 0});
      book.chapters.push_back(chapterFromMarkup(std::move(m), "Notes", ""));
      continue;
    }
    size_t cut = 0, pos = 0;
    int depth = 0, cutDepth = 0;
    while (pos < body.size()) {
      const size_t open = body.find("<section", pos);
      const size_t close = body.find("</section>", pos);
      if (open == std::string::npos && close == std::string::npos) break;
      if (open < close) {
        addChunk(body.substr(cut, open - cut), cutDepth);
        cut = open;
        cutDepth = ++depth;
        pos = open + 8;
      } else {
        depth = std::max(0, depth - 1);
        pos = close + 10;
      }
    }
    addChunk(body.substr(cut), cutDepth);
    if (!carry.empty()) {
      MarkupResult m = parseMarkup(carry, {}, true);
      if (!m.blocks.empty()) book.chapters.push_back(chapterFromMarkup(std::move(m), "", ""));
      carry.clear();
    }
  }
  if (book.chapters.empty()) {
    book.chapters.push_back(chapterFromMarkup(parseMarkup(xml, {}, true), "", ""));
  }
  book.loaded = true;
  return true;
}

bool BookLibrary::loadHtml(BookEntry& book) {
  std::string html;
  if (!readFileBytes(book.path, html)) return false;
  html = toUtf8(html);
  std::string t = extractTagInner(html, "title");
  if (!t.empty()) book.title = t;
  MarkupResult m = parseMarkup(html, {});
  if (m.blocks.empty()) m = parsePlainText("(Empty document)");
  book.toc.clear();
  book.chapters = {chapterFromMarkup(std::move(m), "", "")};
  book.loaded = true;
  return true;
}

bool BookLibrary::loadRtf(BookEntry& book) {
  std::string raw;
  if (!readFileBytes(book.path, raw)) return false;

  std::string out;
  int depth = 0;
  int skipDepth = -1;
  for (size_t i = 0; i < raw.size(); ++i) {
    char c = raw[i];
    if (c == '{') {
      ++depth;
      if (skipDepth < 0) {
        std::string ahead = raw.substr(i + 1, std::min<size_t>(16, raw.size() - i - 1));
        if (ahead.rfind("\\fonttbl", 0) == 0 || ahead.rfind("\\colortbl", 0) == 0 ||
            ahead.rfind("\\stylesheet", 0) == 0 || ahead.rfind("\\info", 0) == 0 ||
            ahead.rfind("\\*", 0) == 0) {
          skipDepth = depth;
        }
      }
      continue;
    }
    if (c == '}') {
      if (depth == skipDepth) skipDepth = -1;
      depth = std::max(0, depth - 1);
      continue;
    }
    if (skipDepth >= 0) continue;
    if (c == '\r' || c == '\n') continue;
    if (c == '\\') {
      if (i + 1 >= raw.size()) break;
      char nxt = raw[++i];
      if (nxt == '\\' || nxt == '{' || nxt == '}') {
        out.push_back(nxt);
      } else if (nxt == '\'' && i + 2 < raw.size()) {
        char hex[3] = {raw[i + 1], raw[i + 2], '\0'};
        unsigned long v = std::strtoul(hex, nullptr, 16);
        if (v >= 32 && v < 127) out.push_back(static_cast<char>(v));
        i += 2;
      } else if (nxt == '~') {
        out.push_back(' ');
      } else if (std::isalpha(static_cast<unsigned char>(nxt))) {
        std::string word(1, nxt);
        while (i + 1 < raw.size() && std::isalpha(static_cast<unsigned char>(raw[i + 1]))) {
          word.push_back(raw[++i]);
        }
        if (i + 1 < raw.size() && (raw[i + 1] == '-' || std::isdigit(static_cast<unsigned char>(raw[i + 1])))) {
          ++i;
          while (i + 1 < raw.size() && std::isdigit(static_cast<unsigned char>(raw[i + 1]))) ++i;
        }
        if (i + 1 < raw.size() && raw[i + 1] == ' ') ++i;
        if (word == "par" || word == "line") {
          out += "\n\n";
        } else if (word == "tab") {
          out.push_back(' ');
        }
      }
      continue;
    }
    out.push_back(c);
  }

  book.chapters = splitIntoChapters(trim(out), "Section");
  book.loaded = true;
  return true;
}

bool BookLibrary::loadPdf(BookEntry& book) {
  std::string raw;
  if (!readFileBytes(book.path, raw)) return false;

  std::string extractedText;
  book.pdfJpegRanges.clear();

  size_t pos = 0;
  while (pos < raw.size()) {
    size_t st = raw.find("stream", pos);
    if (st == std::string::npos) break;
    size_t dictStart = (st > 512) ? (st - 512) : 0;
    std::string dict = raw.substr(dictStart, st - dictStart);

    size_t dataStart = st + 6;
    if (dataStart < raw.size() && raw[dataStart] == '\r') ++dataStart;
    if (dataStart < raw.size() && raw[dataStart] == '\n') ++dataStart;

    size_t endSt = raw.find("endstream", dataStart);
    if (endSt == std::string::npos) break;
    size_t dataEnd = endSt;
    while (dataEnd > dataStart && (raw[dataEnd - 1] == '\n' || raw[dataEnd - 1] == '\r')) --dataEnd;

    if (dict.find("/DCTDecode") != std::string::npos && dataEnd > dataStart + 64) {
      book.pdfJpegRanges.push_back({dataStart, dataEnd - dataStart});
    } else if (dict.find("/FlateDecode") != std::string::npos && dataEnd > dataStart) {
      size_t outLen = 0;
      void* dec = tinfl_decompress_mem_to_heap(raw.data() + dataStart, dataEnd - dataStart,
                                               &outLen, TINFL_FLAG_PARSE_ZLIB_HEADER);
      if (!dec) {
        dec = tinfl_decompress_mem_to_heap(raw.data() + dataStart, dataEnd - dataStart, &outLen, 0);
      }
      if (dec) {
        std::string s(static_cast<const char*>(dec), outLen);
        mz_free(dec);
        std::string t = extractPdfStreamText(s);
        if (!t.empty()) {
          extractedText += t;
          extractedText += "\n\n";
        }
      }
    } else if (dataEnd > dataStart && dict.find("/Subtype /Image") == std::string::npos) {
      std::string t = extractPdfStreamText(raw.substr(dataStart, std::min<size_t>(dataEnd - dataStart, 256 * 1024)));
      if (!t.empty()) {
        extractedText += t;
        extractedText += "\n\n";
      }
    }
    pos = endSt + 9;
  }

  std::string clean = trim(extractedText);
  if (clean.size() < 80 && !book.pdfJpegRanges.empty()) {
    book.isImageBook = true;
    book.imageEntries.clear();
    for (size_t i = 0; i < book.pdfJpegRanges.size(); ++i) {
      book.imageEntries.push_back("Page " + std::to_string(i + 1));
    }
    book.loaded = true;
    return true;
  }

  book.isImageBook = false;
  if (clean.empty()) {
    clean = "This PDF uses compressed fonts or vector outlines without extractable text streams.";
  }
  book.chapters = splitIntoChapters(clean, "Page Group");
  book.loaded = true;
  return true;
}

bool BookLibrary::loadPlainText(BookEntry& book) {
  std::string raw;
  if (!readFileBytes(book.path, raw)) return false;
  // One long text; splitting it would force page breaks in the middle of the story.
  MarkupResult m = parsePlainText(toUtf8(raw));
  if (m.blocks.empty()) m = parsePlainText("(Empty file)");
  book.toc.clear();
  book.chapters = {chapterFromMarkup(std::move(m), "", "")};
  book.loaded = true;
  return true;
}

bool BookLibrary::ensureLoaded(BookEntry& book) {
  if (book.loaded && (!book.chapters.empty() || !book.imageEntries.empty())) return true;
  const bool ok = loadContent(book);
  if (book.isImageBook) {
    book.legacyPage = -1;
  } else {
    if (book.chapters.empty()) {
      book.chapters.push_back(messageChapter("Document", "This book could not be opened. The file may be damaged."));
    }
    book.loaded = true;
    finalizeBook(book);
  }
  return ok;
}

void BookLibrary::finalizeBook(BookEntry& book) {
  book.chapterStarts.assign(1, 0);
  const bool ownToc = !book.toc.empty();
  for (size_t i = 0; i < book.chapters.size(); ++i) {
    BookChapter& ch = book.chapters[i];
    if (ch.blocks.empty()) {
      MarkupResult m = parsePlainText(ch.text);
      ch = chapterFromMarkup(std::move(m), ch.title, ch.href);
    }
    book.chapterStarts.push_back(book.chapterStarts.back() + ch.text.size());
    if (!ownToc) {
      const size_t before = book.toc.size();
      addHeadingsToToc(book, static_cast<int>(i));
      if (book.toc.size() == before && !ch.title.empty()) {
        book.toc.push_back({ch.title, 0, static_cast<int>(i), 0});
      }
    }
  }
  std::stable_sort(book.toc.begin(), book.toc.end(), [](const TocEntry& a, const TocEntry& b) {
    return a.chapter != b.chapter ? a.chapter < b.chapter : a.offset < b.offset;
  });
  for (size_t i = 0; i < book.chapters.size(); ++i) {
    BookChapter& ch = book.chapters[i];
    if (!ch.title.empty()) continue;
    const int t = tocIndexAt(book, static_cast<int>(i), ch.text.size());
    ch.title = t >= 0 ? book.toc[static_cast<size_t>(t)].title : book.title;
  }

  if (book.legacyPage >= 0) {
    // Older versions left out near-empty files (covers) and stored a page number.
    // Find the same file again and land within a page or two.
    int seen = -1, idx = 0;
    for (size_t i = 0; i < book.chapters.size() && seen < book.currentChapter; ++i) {
      if (book.chapters[i].text.size() < 24) continue;
      ++seen;
      idx = static_cast<int>(i);
    }
    book.currentChapter = idx;
    book.currentOffset = static_cast<uint32_t>(book.legacyPage) * 900;
    // Plain text used to be cut into parts of about 8000 bytes.
    if (book.chapters.size() == 1) book.currentOffset += static_cast<uint32_t>(std::max(0, book.currentChapter)) * 8000;
    book.legacyPage = -1;
  }
  book.currentChapter = std::clamp(book.currentChapter, 0, static_cast<int>(book.chapters.size()) - 1);
  const size_t len = book.chapters[static_cast<size_t>(book.currentChapter)].text.size();
  if (book.currentOffset >= len) book.currentOffset = len > 0 ? static_cast<uint32_t>(len) - 1 : 0;
}

float bookPercentAt(const BookEntry& book, int chapter, size_t offset) {
  if (book.chapterStarts.empty() || book.chapterStarts.back() == 0) return 0.0f;
  const size_t ch = std::min(static_cast<size_t>(std::max(0, chapter)), book.chapterStarts.size() - 1);
  return std::min(100.0f, 100.0f * static_cast<float>(book.chapterStarts[ch] + offset) /
                              static_cast<float>(book.chapterStarts.back()));
}

void bookPlaceAt(const BookEntry& book, float percent, int& chapter, uint32_t& offset) {
  chapter = 0;
  offset = 0;
  if (book.chapters.empty() || book.chapterStarts.size() < 2) return;
  const size_t total = book.chapterStarts.back();
  const size_t at = std::min(total > 0 ? total - 1 : 0,
                             static_cast<size_t>(std::clamp(percent, 0.0f, 100.0f) / 100.0 * static_cast<double>(total)));
  auto it = std::upper_bound(book.chapterStarts.begin(), book.chapterStarts.end(), at);
  const size_t ch = std::min(book.chapters.size() - 1, static_cast<size_t>(it - book.chapterStarts.begin()) - 1);
  chapter = static_cast<int>(ch);
  offset = static_cast<uint32_t>(at - book.chapterStarts[ch]);
}

int tocIndexAt(const BookEntry& book, int chapter, size_t offset) {
  int found = -1;
  for (size_t i = 0; i < book.toc.size(); ++i) {
    const TocEntry& e = book.toc[i];
    if (e.chapter > chapter || (e.chapter == chapter && e.offset > offset)) break;
    found = static_cast<int>(i);
  }
  return found;
}

bool BookLibrary::readBookImage(const BookEntry& book, const std::string& source, std::string& out) const {
  if (source.empty()) return false;
  if (book.format == "FB2") {
    auto it = book.embeddedImages.find(source);
    if (it == book.embeddedImages.end()) return false;
    out = it->second;
    return true;
  }
  if (book.format == "HTML") {
    if (source.find(':') != std::string::npos) return false;
    return readFileBytes((fs::path(book.path).parent_path() / urlDecode(source)).string(), out);
  }
  mz_zip_archive zip{};
  if (!mz_zip_reader_init_file(&zip, book.path.c_str(), 0)) return false;
  const bool ok = readZipEntry(zip, source, out);
  mz_zip_reader_end(&zip);
  return ok;
}

bool BookLibrary::imageSize(const BookEntry& book, const std::string& source, int& w, int& h) const {
  const std::string key = book.id + "|" + source;
  auto it = imageSizes_.find(key);
  if (it == imageSizes_.end()) {
    std::string raw;
    int iw = 0, ih = 0;
    if (!readBookImage(book, source, raw) ||
        !imageDimensions(reinterpret_cast<const uint8_t*>(raw.data()), raw.size(), iw, ih)) {
      iw = ih = 0;
    }
    it = imageSizes_.emplace(key, std::make_pair(iw, ih)).first;
  }
  w = it->second.first;
  h = it->second.second;
  return w > 0 && h > 0;
}

bool BookLibrary::decodeBookImage(const BookEntry& book, const std::string& source,
                                  std::vector<uint8_t>& grayOut, int& wOut, int& hOut) const {
  std::string raw;
  return readBookImage(book, source, raw) &&
         decodeImageToGray(reinterpret_cast<const uint8_t*>(raw.data()), raw.size(), grayOut, wOut, hOut);
}

bool BookLibrary::loadContent(BookEntry& book) {
  if (book.format == "EPUB" || book.format == "KEPUB") return loadEpub(book);
  if (book.format == "CBZ") return loadCbzOrZip(book);
  if (book.format == "IMG") return loadSingleImage(book);
  if (book.format == "FB2") return loadFb2(book);
  if (book.format == "HTML") return loadHtml(book);
  if (book.format == "RTF") return loadRtf(book);
  if (book.format == "PDF") return loadPdf(book);
  return loadPlainText(book);
}

bool BookLibrary::decodeMangaPage(const BookEntry& book, int pageIdx,
                                  std::vector<uint8_t>& grayOut, int& wOut, int& hOut) const {
  if (!book.isImageBook || pageIdx < 0 || pageIdx >= static_cast<int>(book.imageEntries.size())) {
    return false;
  }
  if (book.format == "IMG") {
    std::string raw;
    if (!readFileBytes(book.path, raw)) return false;
    return decodeImageToGray(reinterpret_cast<const uint8_t*>(raw.data()), raw.size(), grayOut, wOut, hOut);
  }
  if (book.format == "PDF" && pageIdx < static_cast<int>(book.pdfJpegRanges.size())) {
    const auto range = book.pdfJpegRanges[static_cast<size_t>(pageIdx)];
    std::ifstream ifs(book.path, std::ios::binary);
    if (!ifs) return false;
    ifs.seekg(static_cast<std::streamoff>(range.first));
    std::vector<uint8_t> buf(range.second);
    ifs.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(range.second));
    if (!ifs) return false;
    return decodeImageToGray(buf.data(), buf.size(), grayOut, wOut, hOut);
  }
  mz_zip_archive zip{};
  if (!mz_zip_reader_init_file(&zip, book.path.c_str(), 0)) return false;
  std::string encoded;
  bool ok = readZipEntry(zip, book.imageEntries[static_cast<size_t>(pageIdx)], encoded);
  mz_zip_reader_end(&zip);
  if (!ok) return false;
  return decodeImageToGray(reinterpret_cast<const uint8_t*>(encoded.data()), encoded.size(), grayOut, wOut, hOut);
}

void BookLibrary::loadProgress() {
  std::string raw;
  if (!readFileBytes((fs::path(dataDir_) / "library_state.json").string(), raw)) return;
  JsonDocument doc;
  if (deserializeJson(doc, raw) != DeserializationError::Ok) return;
  if (doc["lastBook"].is<const char*>()) lastBookId_ = doc["lastBook"].as<std::string>();
  JsonObjectConst obj = doc["books"].as<JsonObjectConst>();
  for (auto& b : books_) {
    JsonObjectConst bo = obj[b.id].as<JsonObjectConst>();
    if (bo.isNull()) continue;
    b.currentChapter = bo["chapter"] | b.currentChapter;
    b.currentPage = bo["page"] | b.currentPage;
    b.progressPct = bo["progress"] | b.progressPct;
    if (bo["offset"].is<uint32_t>()) b.currentOffset = bo["offset"].as<uint32_t>();
    else if (!b.loaded) b.legacyPage = b.currentPage;
    if (bo["read"].is<bool>()) b.readMark = bo["read"].as<bool>() ? 1 : 0;
    b.hidden = bo["hidden"] | false;
    b.keepInBooks = bo["asBook"] | false;
    b.bookmarks.clear();
    for (JsonObjectConst m : bo["bookmarks"].as<JsonArrayConst>()) {
      b.bookmarks.push_back({m["chapter"] | 0, m["offset"] | 0u, m["text"] | ""});
    }
    b.highlights.clear();
    for (JsonObjectConst h : bo["highlights"].as<JsonArrayConst>()) {
      b.highlights.push_back({h["chapter"] | 0, h["start"] | 0u, h["end"] | 0u, h["text"] | "", h["note"] | ""});
    }
    b.openOrder = bo["opened"] | (b.id == lastBookId_ ? 1 : 0);
    b.paceBytes = bo["paceBytes"] | 0.0f;
    b.paceSeconds = bo["paceSeconds"] | 0.0f;
  }
}

void BookLibrary::saveProgress() {
  const fs::path path = fs::path(dataDir_) / "library_state.json";
  JsonDocument doc;
  // Books that are missing right now (moved, or storage not ready) keep their entry.
  std::string raw;
  if (readFileBytes(path.string(), raw) && deserializeJson(doc, raw) != DeserializationError::Ok) doc.clear();
  if (!doc["books"].is<JsonObject>()) doc["books"].to<JsonObject>();
  if (!lastBookId_.empty()) doc["lastBook"] = lastBookId_;
  JsonObject obj = doc["books"].as<JsonObject>();
  for (auto& b : books_) {
    // Marked unread at the end and now being read again: finishing it counts once more.
    if (b.readMark == 0 && !b.finished()) b.readMark = -1;
    JsonObject bo = obj[b.id].to<JsonObject>();
    bo["chapter"] = b.currentChapter;
    bo["page"] = b.legacyPage >= 0 ? b.legacyPage : b.currentPage;
    if (b.legacyPage < 0) bo["offset"] = b.currentOffset;
    bo["progress"] = b.progressPct;
    if (b.openOrder > 0) bo["opened"] = b.openOrder;
    if (b.readMark >= 0) bo["read"] = b.readMark == 1;
    if (b.hidden) bo["hidden"] = true;
    if (b.keepInBooks) bo["asBook"] = true;
    for (const auto& m : b.bookmarks) {
      JsonObject mo = bo["bookmarks"].add<JsonObject>();
      mo["chapter"] = m.chapter;
      mo["offset"] = m.offset;
      mo["text"] = m.snippet;
    }
    for (const auto& h : b.highlights) {
      JsonObject ho = bo["highlights"].add<JsonObject>();
      ho["chapter"] = h.chapter;
      ho["start"] = h.start;
      ho["end"] = h.end;
      ho["text"] = h.text;
      if (!h.note.empty()) ho["note"] = h.note;
    }
    if (b.paceSeconds > 0.0f) {
      bo["paceBytes"] = b.paceBytes;
      bo["paceSeconds"] = b.paceSeconds;
    }
  }
  std::string out;
  serializeJson(doc, out);
  std::error_code ec;
  fs::create_directories(fs::path(dataDir_), ec);
  // Write next to it and swap, so losing power mid-write can't lose every book's place.
  const fs::path tmp = path.string() + ".tmp";
  {
    std::ofstream ofs(tmp, std::ios::binary | std::ios::trunc);
    ofs.write(out.data(), static_cast<std::streamsize>(out.size()));
    if (!ofs.flush()) return;
  }
  fs::rename(tmp, path, ec);
}

void BookLibrary::setLastBookId(const std::string& id) {
  lastBookId_ = id;
  int latest = 0;
  for (const auto& b : books_) latest = std::max(latest, b.openOrder);
  if (BookEntry* b = findById(id)) b->openOrder = latest + 1;
}

// Saved covers: "CLRCOV1", the book file's stamp, title, author and size, one per line,
// then the pixels.
namespace {

std::string fileStamp(const std::string& path) {
  std::error_code ec;
  const auto size = fs::file_size(path, ec);
  if (ec) return "missing";
  const auto time = fs::last_write_time(path, ec);
  return std::to_string(size) + "." + std::to_string(static_cast<long long>(time.time_since_epoch().count()));
}

std::string oneLine(std::string s) {
  std::replace(s.begin(), s.end(), '\n', ' ');
  std::replace(s.begin(), s.end(), '\r', ' ');
  return s;
}

BookCover shrinkToCover(const std::vector<uint8_t>& gray, int w, int h, int maxW, int maxH) {
  BookCover out;
  const double scale = std::min({1.0, static_cast<double>(maxW) / w, static_cast<double>(maxH) / h});
  out.w = std::max(1, static_cast<int>(w * scale));
  out.h = std::max(1, static_cast<int>(h * scale));
  out.gray.resize(static_cast<size_t>(out.w) * out.h);
  for (int y = 0; y < out.h; ++y) {
    const int y0 = static_cast<int>(static_cast<int64_t>(y) * h / out.h);
    const int y1 = std::max(y0 + 1, static_cast<int>(static_cast<int64_t>(y + 1) * h / out.h));
    for (int x = 0; x < out.w; ++x) {
      const int x0 = static_cast<int>(static_cast<int64_t>(x) * w / out.w);
      const int x1 = std::max(x0 + 1, static_cast<int>(static_cast<int64_t>(x + 1) * w / out.w));
      uint64_t sum = 0;
      for (int j = y0; j < y1; ++j) {
        for (int i = x0; i < x1; ++i) sum += gray[static_cast<size_t>(j) * w + i];
      }
      out.gray[static_cast<size_t>(y) * out.w + x] = static_cast<uint8_t>(sum / (static_cast<uint64_t>(y1 - y0) * (x1 - x0)));
    }
  }
  return out;
}

}  // namespace

std::string BookLibrary::coverPath(const BookEntry& book) const {
  return (fs::path(dataDir_) / "covers" / (book.id + ".cover")).string();
}

void BookLibrary::saveCover(const BookEntry& book, const BookCover& cover) const {
  std::error_code ec;
  fs::create_directories(fs::path(dataDir_) / "covers", ec);
  std::ofstream ofs(coverPath(book), std::ios::binary | std::ios::trunc);
  ofs << "CLRCOV1\n" << fileStamp(book.path) << '\n' << oneLine(book.title) << '\n' << oneLine(book.author) << '\n'
      << cover.w << ' ' << cover.h << '\n';
  ofs.write(reinterpret_cast<const char*>(cover.gray.data()), static_cast<std::streamsize>(cover.gray.size()));
}

const BookCover* BookLibrary::cover(BookEntry& book) {
  auto it = covers_.find(book.id);
  if (it != covers_.end()) return &it->second;
  if (book.path.empty()) return &covers_[book.id];
  std::ifstream ifs(coverPath(book), std::ios::binary);
  std::string magic, stamp, title, author, size;
  if (!std::getline(ifs, magic) || magic != "CLRCOV1" || !std::getline(ifs, stamp) || stamp != fileStamp(book.path) ||
      !std::getline(ifs, title) || !std::getline(ifs, author) || !std::getline(ifs, size)) {
    return nullptr;
  }
  BookCover c;
  if (std::sscanf(size.c_str(), "%d %d", &c.w, &c.h) != 2 || c.w < 0 || c.h < 0 || c.w > kCoverW || c.h > kCoverH) return nullptr;
  c.gray.resize(static_cast<size_t>(c.w) * c.h);
  if (!c.gray.empty() && !ifs.read(reinterpret_cast<char*>(c.gray.data()), static_cast<std::streamsize>(c.gray.size()))) return nullptr;
  if (!title.empty()) book.title = title;
  if (!author.empty()) book.author = author;
  return &(covers_[book.id] = std::move(c));
}

void BookLibrary::makeCover(BookEntry& book) {
  // Saved as "no cover" first: if a damaged picture stops the app, it isn't tried again.
  covers_[book.id] = {};
  saveCover(book, {});
  std::string encoded;
  const bool found = findCover(book, encoded);
  int w = 0, h = 0;
  std::vector<uint8_t> gray;
  const auto* bytes = reinterpret_cast<const uint8_t*>(encoded.data());
  if (found && imageDimensions(bytes, encoded.size(), w, h) && w > 0 && h > 0 &&
      static_cast<int64_t>(w) * h <= 40'000'000 && decodeImageToGray(bytes, encoded.size(), gray, w, h) &&
      gray.size() >= static_cast<size_t>(w) * h) {
    covers_[book.id] = shrinkToCover(gray, w, h, kCoverW, kCoverH);
  }
  saveCover(book, covers_[book.id]);
}

// The encoded cover picture. Also picks up the title and author on the way.
bool BookLibrary::findCover(BookEntry& book, std::string& encoded) const {
  if (book.format == "IMG") return readFileBytes(book.path, encoded);
  if (book.format == "CBZ") {
    BookEntry copy;
    copy.path = book.path;
    BookLibrary reader;
    if (!reader.loadCbzOrZip(copy) || copy.imageEntries.empty()) return false;
    mz_zip_archive zip{};
    if (!mz_zip_reader_init_file(&zip, book.path.c_str(), 0)) return false;
    const bool ok = readZipEntry(zip, copy.imageEntries.front(), encoded);
    mz_zip_reader_end(&zip);
    return ok;
  }
  if (book.format == "FB2") {
    BookEntry copy;
    copy.path = book.path;
    copy.title = book.title;
    copy.author = book.author;
    copy.format = book.format;
    BookLibrary reader;
    std::string id;
    if (!reader.loadFb2(copy, &id)) return false;
    book.title = copy.title;
    book.author = copy.author;
    auto it = copy.embeddedImages.find(id);
    if (it == copy.embeddedImages.end()) return false;
    encoded = it->second;
    return true;
  }
  if (book.format != "EPUB" && book.format != "KEPUB") return false;

  mz_zip_archive zip{};
  if (!mz_zip_reader_init_file(&zip, book.path.c_str(), 0)) return false;
  const std::string opfPath = findOpf(zip);
  std::string opf;
  bool ok = false;
  if (!opfPath.empty() && readZipEntry(zip, opfPath, opf)) {
    const std::string title = extractTagInner(opf, "title"), author = extractTagInner(opf, "creator");
    if (!title.empty()) book.title = title;
    if (!author.empty()) book.author = author;

    // Best first: marked as the cover, named by the old "cover" tag, called something with cover.
    std::string marked, named, called, coverId, firstRef, anchor;
    std::map<std::string, std::string> hrefs;
    for (size_t lt = opf.find('<'); lt != std::string::npos; lt = opf.find('<', lt + 1)) {
      const size_t gt = opf.find('>', lt);
      if (gt == std::string::npos) break;
      const std::string tag = opf.substr(lt + 1, gt - lt - 1);
      std::string name = toLower(tag.substr(0, tag.find_first_of(" \t\r\n/")));
      if (const size_t colon = name.find(':'); colon != std::string::npos) name.erase(0, colon + 1);
      if (name == "meta" && toLower(markupAttr(tag, "name")) == "cover") coverId = markupAttr(tag, "content");
      if (name == "itemref" && firstRef.empty()) firstRef = markupAttr(tag, "idref");
      if (name != "item") continue;
      const std::string id = markupAttr(tag, "id"), href = decodeEntities(markupAttr(tag, "href"));
      hrefs[id] = href;
      if (markupAttr(tag, "media-type").rfind("image/", 0) != 0) continue;
      if ((" " + markupAttr(tag, "properties") + " ").find(" cover-image ") != std::string::npos) marked = href;
      if (called.empty() && toLower(id + " " + href).find("cover") != std::string::npos) called = href;
    }
    if (hrefs.count(coverId)) named = hrefs[coverId];
    const std::string dir = dirOf(opfPath);
    for (const std::string& href : {marked, named, called}) {
      if (ok || href.empty()) continue;
      int w = 0, h = 0;
      ok = readZipEntry(zip, resolveHref(dir, href, anchor), encoded) &&
           imageDimensions(reinterpret_cast<const uint8_t*>(encoded.data()), encoded.size(), w, h);
    }
    // Otherwise the picture on the first page.
    std::string html;
    if (!ok && hrefs.count(firstRef)) {
      const std::string page = resolveHref(dir, hrefs[firstRef], anchor);
      if (readZipEntry(zip, page, html)) {
        for (const auto& b : parseMarkup(toUtf8(html), {}).blocks) {
          if (b.kind != BlockKind::Image) continue;
          ok = readZipEntry(zip, resolveHref(dirOf(page), b.image, anchor), encoded);
          break;
        }
      }
    }
  }
  mz_zip_reader_end(&zip);
  return ok;
}

}  // namespace clara
