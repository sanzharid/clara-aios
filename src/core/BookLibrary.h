#pragma once

#include "gfx/FontEngine.h"

#include <cstdint>
#include <string>
#include <vector>

namespace clara {

struct BookChapter {
  std::string title;
  std::string href;
  std::string text;
};

struct BookEntry {
  std::string id;
  std::string title;
  std::string author;
  std::string path;        // empty for built-in showcase book
  std::string format;      // "EPUB" | "KEPUB" | "CBZ" | "PDF" | "FB2" | "HTML" | "RTF" | "TXT" | "MD" | "IMG" | "BUILTIN"
  bool isImageBook = false;
  bool loaded = false;
  int currentChapter = 0;
  int currentPage = 0;
  float progressPct = 0.0f;
  std::vector<BookChapter> chapters;
  std::vector<std::string> imageEntries;                 // for CBZ/ZIP/IMG
  std::vector<std::pair<size_t, size_t>> pdfJpegRanges;  // offset, len for scanned PDF
};

struct PaginatedPage {
  std::vector<std::string> lines;
};

class BookLibrary {
 public:
  void setIncludeSampleBook(bool include) { includeSampleBook_ = include; }
  void init(const std::string& dataDir, const std::string& booksDir);
  void rescan();

  std::vector<BookEntry>& books() { return books_; }
  const std::vector<BookEntry>& books() const { return books_; }
  BookEntry* findById(const std::string& id);

  bool ensureLoaded(BookEntry& book);
  bool decodeMangaPage(const BookEntry& book, int pageIdx,
                       std::vector<uint8_t>& grayOut, int& wOut, int& hOut) const;

  std::vector<PaginatedPage> paginateChapter(const BookChapter& ch, const FontEngine& fonts,
                                             int widthPx, int heightPx, int fontSizePx) const;
  void saveProgress();

 private:
  std::string dataDir_;
  std::string booksDir_;
  std::vector<BookEntry> books_;
  bool includeSampleBook_ = true;

  void seedBuiltinBook();
  void loadProgress();
  bool loadEpub(BookEntry& book);
  bool loadCbzOrZip(BookEntry& book);
  bool loadSingleImage(BookEntry& book);
  bool loadFb2(BookEntry& book);
  bool loadHtml(BookEntry& book);
  bool loadRtf(BookEntry& book);
  bool loadPdf(BookEntry& book);
  bool loadPlainText(BookEntry& book);
};

}  // namespace clara
