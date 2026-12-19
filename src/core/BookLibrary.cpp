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

std::string decodeEntities(const std::string& in) {
  std::string out;
  out.reserve(in.size());
  for (size_t i = 0; i < in.size(); ++i) {
    if (in[i] == '&') {
      size_t semi = in.find(';', i + 1);
      if (semi != std::string::npos && semi - i <= 10) {
        std::string ent = in.substr(i + 1, semi - i - 1);
        if (ent == "amp") { out.push_back('&'); i = semi; continue; }
        if (ent == "lt") { out.push_back('<'); i = semi; continue; }
        if (ent == "gt") { out.push_back('>'); i = semi; continue; }
        if (ent == "quot") { out.push_back('"'); i = semi; continue; }
        if (ent == "apos" || ent == "#39") { out.push_back('\''); i = semi; continue; }
        if (ent == "nbsp") { out.push_back(' '); i = semi; continue; }
        if (ent == "mdash" || ent == "#8212") { out += "—"; i = semi; continue; }
        if (ent == "ndash" || ent == "#8211") { out += "–"; i = semi; continue; }
        if (ent == "rsquo" || ent == "#8217") { out.push_back('\''); i = semi; continue; }
        if (ent == "lsquo" || ent == "#8216") { out.push_back('\''); i = semi; continue; }
        if (ent == "rdquo" || ent == "#8221") { out.push_back('"'); i = semi; continue; }
        if (ent == "ldquo" || ent == "#8220") { out.push_back('"'); i = semi; continue; }
        if (ent == "hellip" || ent == "#8230") { out += "..."; i = semi; continue; }
        if (!ent.empty() && ent[0] == '#') {
          unsigned long code = 0;
          if (ent.size() > 1 && (ent[1] == 'x' || ent[1] == 'X')) {
            code = std::strtoul(ent.c_str() + 2, nullptr, 16);
          } else {
            code = std::strtoul(ent.c_str() + 1, nullptr, 10);
          }
          if (code >= 32 && code < 127) {
            out.push_back(static_cast<char>(code));
            i = semi;
            continue;
          }
        }
      }
    }
    out.push_back(in[i]);
  }
  return out;
}

std::string stripHtmlToText(const std::string& html) {
  std::string out;
  out.reserve(html.size() / 2);
  bool inTag = false;
  bool skipTag = false;
  std::string tagBuf;
  bool lastWasSpace = true;

  for (size_t i = 0; i < html.size(); ++i) {
    char c = html[i];
    if (c == '<') {
      inTag = true;
      tagBuf.clear();
      continue;
    }
    if (inTag) {
      if (c == '>') {
        inTag = false;
        std::string t = toLower(trim(tagBuf));
        if (t.rfind("script", 0) == 0 || t.rfind("style", 0) == 0 || t.rfind("head", 0) == 0 ||
            t.rfind("binary", 0) == 0) {
          skipTag = true;
        } else if (t.rfind("/script", 0) == 0 || t.rfind("/style", 0) == 0 || t.rfind("/head", 0) == 0 ||
                   t.rfind("/binary", 0) == 0) {
          skipTag = false;
        } else if (!skipTag) {
          if (t.rfind("p", 0) == 0 || t.rfind("/p", 0) == 0 ||
              t.rfind("div", 0) == 0 || t.rfind("/div", 0) == 0 ||
              t.rfind("br", 0) == 0 || t.rfind("h1", 0) == 0 ||
              t.rfind("h2", 0) == 0 || t.rfind("h3", 0) == 0 ||
              t.rfind("/h1", 0) == 0 || t.rfind("/h2", 0) == 0 || t.rfind("/h3", 0) == 0 ||
              t.rfind("li", 0) == 0 || t.rfind("empty-line", 0) == 0) {
            if (!out.empty() && out.back() != '\n') {
              out.push_back('\n');
              lastWasSpace = true;
            }
          }
        }
      } else if (tagBuf.size() < 48) {
        tagBuf.push_back(c);
      }
      continue;
    }
    if (skipTag) continue;
    if (c == '\r' || c == '\n' || c == '\t' || c == ' ') {
      if (!lastWasSpace) {
        out.push_back(' ');
        lastWasSpace = true;
      }
    } else {
      out.push_back(c);
      lastWasSpace = false;
    }
  }

  std::string decoded = decodeEntities(out);
  std::string clean;
  std::istringstream iss(decoded);
  std::string line;
  while (std::getline(iss, line)) {
    std::string tr = trim(line);
    if (tr.empty()) continue;
    if (!clean.empty()) clean += "\n\n";
    clean += tr;
  }
  return clean;
}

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
        return trim(decodeEntities(stripHtmlToText(xml.substr(gt + 1, closeLt - (gt + 1)))));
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
    out.push_back({prefix + " 1", "", "(Empty document)"});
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
    out.push_back({prefix + " " + std::to_string(idx++), "", text.substr(pos, end - pos)});
    pos = end;
    while (pos < text.size() && (text[pos] == '\n' || text[pos] == '\r')) ++pos;
  }
  return out;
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

}  // namespace

void BookLibrary::init(const std::string& dataDir, const std::string& booksDir) {
  dataDir_ = dataDir;
  booksDir_ = booksDir;
  rescan();
  loadProgress();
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

  books_.push_back(std::move(master));
}

void BookLibrary::rescan() {
  books_.clear();
  if (includeSampleBook_) seedBuiltinBook();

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
    } else if (endsWith(low, ".pdf")) {
      b.format = "PDF";
    } else if (endsWith(low, ".fb2")) {
      b.format = "FB2";
    } else if (endsWith(low, ".html") || endsWith(low, ".htm") || endsWith(low, ".xhtml")) {
      b.format = "HTML";
    } else if (endsWith(low, ".rtf")) {
      b.format = "RTF";
    } else if (endsWith(low, ".md")) {
      b.format = "MD";
    } else if (endsWith(low, ".txt")) {
      b.format = "TXT";
    } else if (isImageFilename(low)) {
      b.format = "IMG";
      b.isImageBook = true;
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
                     : (b.isImageBook ? "Manga / Comic" : "Local Library");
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

bool BookLibrary::loadEpub(BookEntry& book) {
  mz_zip_archive zip{};
  if (!mz_zip_reader_init_file(&zip, book.path.c_str(), 0)) return false;

  std::string containerXml, opfPath;
  if (readZipEntry(zip, "META-INF/container.xml", containerXml)) {
    size_t p = containerXml.find("full-path=");
    if (p != std::string::npos) opfPath = extractXmlAttr(containerXml.substr(p), "full-path");
  }
  if (opfPath.empty()) {
    mz_uint num = mz_zip_reader_get_num_files(&zip);
    for (mz_uint i = 0; i < num; ++i) {
      mz_zip_archive_file_stat st{};
      if (mz_zip_reader_file_stat(&zip, i, &st) && endsWith(toLower(st.m_filename), ".opf")) {
        opfPath = st.m_filename;
        break;
      }
    }
  }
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

  std::string opfDir;
  size_t slash = opfPath.find_last_of('/');
  if (slash != std::string::npos) opfDir = opfPath.substr(0, slash);

  std::map<std::string, std::string> manifest;
  std::vector<std::string> spineIds;
  size_t pos = 0;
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
      if (!id.empty() && !href.empty()) manifest[id] = href;
    } else if (lowTag.rfind("itemref ", 0) == 0 || lowTag.rfind("opf:itemref ", 0) == 0) {
      std::string idref = extractXmlAttr(tag, "idref");
      if (!idref.empty()) spineIds.push_back(idref);
    }
    pos = gt + 1;
  }

  book.chapters.clear();
  int chIdx = 1;
  for (const auto& idref : spineIds) {
    auto it = manifest.find(idref);
    if (it == manifest.end()) continue;
    std::string entryPath = normalizeZipPath(opfDir, it->second);
    std::string html;
    if (!readZipEntry(zip, entryPath, html)) continue;
    std::string text = stripHtmlToText(html);
    if (text.size() < 24) continue;
    std::string chTitle = "Section " + std::to_string(chIdx);
    size_t nl = text.find('\n');
    if (nl != std::string::npos && nl > 2 && nl < 70) chTitle = text.substr(0, nl);
    book.chapters.push_back({chTitle, entryPath, std::move(text)});
    ++chIdx;
    if (book.chapters.size() >= 60) break;
  }

  mz_zip_reader_end(&zip);
  if (book.chapters.empty()) {
    book.chapters.push_back({"Document", "", "No readable text sections found in this EPUB."});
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
    book.chapters.push_back({"Archive", "", "No supported JPG/PNG/BMP/GIF pages found in archive."});
  }
  return book.isImageBook;
}

bool BookLibrary::loadSingleImage(BookEntry& book) {
  book.imageEntries = {book.path};
  book.isImageBook = true;
  book.loaded = true;
  return true;
}

bool BookLibrary::loadFb2(BookEntry& book) {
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

  std::string t = extractTagInner(xml, "book-title");
  if (!t.empty()) book.title = t;
  std::string first = extractTagInner(xml, "first-name");
  std::string last = extractTagInner(xml, "last-name");
  if (!first.empty() || !last.empty()) book.author = trim(first + " " + last);

  book.chapters.clear();
  size_t bodyStart = xml.find("<body");
  size_t bodyEnd = xml.find("</body>");
  std::string body = (bodyStart != std::string::npos && bodyEnd != std::string::npos && bodyEnd > bodyStart)
                         ? xml.substr(bodyStart, bodyEnd - bodyStart)
                         : xml;
  size_t pos = 0;
  int idx = 1;
  while (pos < body.size()) {
    size_t sec = body.find("<section", pos);
    if (sec == std::string::npos) break;
    size_t secEnd = body.find("</section>", sec);
    if (secEnd == std::string::npos) break;
    std::string chunk = body.substr(sec, secEnd - sec);
    std::string secTitle = extractTagInner(chunk, "title");
    if (secTitle.empty()) secTitle = "Chapter " + std::to_string(idx);
    std::string prose = stripHtmlToText(chunk);
    if (prose.size() > 12) {
      book.chapters.push_back({secTitle, "", std::move(prose)});
      ++idx;
    }
    pos = secEnd + 10;
    if (book.chapters.size() >= 80) break;
  }
  if (book.chapters.empty()) {
    book.chapters = splitIntoChapters(stripHtmlToText(body), "Chapter");
  }
  book.loaded = true;
  return true;
}

bool BookLibrary::loadHtml(BookEntry& book) {
  std::string html;
  if (!readFileBytes(book.path, html)) return false;
  std::string t = extractTagInner(html, "title");
  if (!t.empty()) book.title = t;
  book.chapters = splitIntoChapters(stripHtmlToText(html), "Section");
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
  if (raw.empty()) raw = "(Empty file)";
  book.chapters = splitIntoChapters(raw, "Part");
  book.loaded = true;
  return true;
}

bool BookLibrary::ensureLoaded(BookEntry& book) {
  if (book.loaded && (!book.chapters.empty() || !book.imageEntries.empty())) return true;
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

std::vector<PaginatedPage> BookLibrary::paginateChapter(const BookChapter& ch, const FontEngine& fonts,
                                                        int widthPx, int heightPx, int fontSizePx) const {
  std::vector<PaginatedPage> pages;
  auto lines = fonts.wrapLines(ch.text, FontStyle::SerifRegular, fontSizePx, widthPx);
  int step = fonts.lineHeight(FontStyle::SerifRegular, fontSizePx) + 10;
  int linesPerPage = std::max(4, heightPx / std::max(1, step));

  PaginatedPage cur;
  for (const auto& l : lines) {
    if (cur.lines.empty() && l.empty()) continue;
    cur.lines.push_back(l);
    if (static_cast<int>(cur.lines.size()) >= linesPerPage) {
      pages.push_back(std::move(cur));
      cur = PaginatedPage{};
    }
  }
  if (!cur.lines.empty()) pages.push_back(std::move(cur));
  if (pages.empty()) pages.push_back({{"(Empty section)"}});
  return pages;
}

void BookLibrary::loadProgress() {
  std::ifstream ifs(fs::path(dataDir_) / "library_state.json", std::ios::binary);
  if (!ifs) return;
  std::ostringstream oss;
  oss << ifs.rdbuf();
  JsonDocument doc;
  if (deserializeJson(doc, oss.str()) != DeserializationError::Ok) return;
  if (!doc["books"].is<JsonObjectConst>()) return;
  JsonObjectConst obj = doc["books"].as<JsonObjectConst>();
  for (auto& b : books_) {
    if (obj[b.id].is<JsonObjectConst>()) {
      b.currentChapter = obj[b.id]["chapter"] | b.currentChapter;
      b.currentPage = obj[b.id]["page"] | b.currentPage;
      b.progressPct = obj[b.id]["progress"] | b.progressPct;
    }
  }
}

void BookLibrary::saveProgress() {
  JsonDocument doc;
  JsonObject obj = doc["books"].to<JsonObject>();
  for (const auto& b : books_) {
    JsonObject bo = obj[b.id].to<JsonObject>();
    bo["chapter"] = b.currentChapter;
    bo["page"] = b.currentPage;
    bo["progress"] = b.progressPct;
  }
  std::string out;
  serializeJsonPretty(doc, out);
  std::error_code ec;
  fs::create_directories(fs::path(dataDir_), ec);
  std::ofstream ofs(fs::path(dataDir_) / "library_state.json", std::ios::binary | std::ios::trunc);
  ofs.write(out.data(), static_cast<std::streamsize>(out.size()));
}

}  // namespace clara
