#pragma once

#include "core/BookMarkup.h"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace clara {

struct BookChapter {
  std::string title;
  std::string href;
  std::string text;
  std::vector<TextBlock> blocks;
  std::vector<TextSpan> spans;
};

struct TocEntry {
  std::string title;
  int depth = 0;
  int chapter = 0;
  uint32_t offset = 0;
};

struct Bookmark {
  int chapter = 0;
  uint32_t offset = 0;
  std::string snippet;
};

struct Highlight {
  int chapter = 0;
  uint32_t start = 0;
  uint32_t end = 0;
  std::string text;
  std::string note;
};

// Where the Library lists an entry. Files are things that can be opened but are
// rarely books: text, Markdown, web pages, single pictures, ordinary ZIP archives.
enum class BookShelf { Books, Manga, Files };

struct BookEntry {
  std::string id;
  std::string title;
  std::string author;
  std::string path;        // empty for built-in showcase book
  std::string format;      // "EPUB" | "KEPUB" | "CBZ" | "PDF" | "FB2" | "HTML" | "RTF" | "TXT" | "MD" | "IMG" | "BUILTIN"
  BookShelf fileShelf = BookShelf::Books;  // from the file type; see shelf()
  bool keepInBooks = false;                // the reader moved this file to Books
  bool hidden = false;
  int readMark = -1;                       // set by hand: 1 read, 0 unread; -1 follows the progress
  bool isImageBook = false;
  bool loaded = false;
  int currentChapter = 0;
  int currentPage = 0;          // image books; for text books it follows from currentOffset
  uint32_t currentOffset = 0;   // place in the chapter text, independent of font settings
  int legacyPage = -1;          // page number saved by versions that didn't store an offset
  float progressPct = 0.0f;
  int openOrder = 0;            // higher was opened later, 0 never
  std::vector<BookChapter> chapters;
  std::vector<TocEntry> toc;
  std::vector<size_t> chapterStarts;                     // running text size, one more than chapters
  std::vector<Bookmark> bookmarks;                       // in reading order
  std::vector<Highlight> highlights;                     // in reading order, never overlapping
  float paceBytes = 0.0f;                                // text read lately, and how long it took
  float paceSeconds = 0.0f;
  std::map<std::string, std::string> embeddedImages;     // FB2 pictures by id
  std::vector<std::string> imageEntries;                 // for CBZ/ZIP/IMG
  std::vector<std::pair<size_t, size_t>> pdfJpegRanges;  // offset, len for scanned PDF

  BookShelf shelf() const { return keepInBooks ? BookShelf::Books : fileShelf; }
  bool finished() const { return progressPct >= 99.5f; }
  bool isRead() const { return readMark < 0 ? finished() : readMark == 1; }
  void setRead(bool read) { readMark = read ? 1 : (finished() ? 0 : -1); }
};

// A small cover for lists; empty when the book has none.
struct BookCover {
  int w = 0;
  int h = 0;
  std::vector<uint8_t> gray;
};

// Reading progress (0..100) at a place in a text book, and back.
float bookPercentAt(const BookEntry& book, int chapter, size_t offset);
void bookPlaceAt(const BookEntry& book, float percent, int& chapter, uint32_t& offset);
// The contents entry a place belongs to, or -1 before the first one.
int tocIndexAt(const BookEntry& book, int chapter, size_t offset);

class BookLibrary {
 public:
  void setIncludeSampleBook(bool include) { includeSampleBook_ = include; }
  void init(const std::string& dataDir, const std::string& booksDir);
  void rescan();

  std::vector<BookEntry>& books() { return books_; }
  const std::vector<BookEntry>& books() const { return books_; }
  BookEntry* findById(const std::string& id);
  // The first book that isn't hidden, or "" when there is none.
  std::string firstBookId() const;
  // Books and manga, without files and hidden ones.
  size_t visibleBookCount() const;

  bool ensureLoaded(BookEntry& book);
  bool decodeMangaPage(const BookEntry& book, int pageIdx,
                       std::vector<uint8_t>& grayOut, int& wOut, int& hOut) const;

  // Size and pixels of a picture inside an EPUB, FB2 or HTML book.
  bool imageSize(const BookEntry& book, const std::string& source, int& w, int& h) const;
  bool decodeBookImage(const BookEntry& book, const std::string& source,
                       std::vector<uint8_t>& grayOut, int& wOut, int& hOut) const;

  void saveProgress();
  const std::string& lastBookId() const { return lastBookId_; }
  void setLastBookId(const std::string& id);  // also makes it the most recently opened

  static constexpr int kCoverW = 124;
  static constexpr int kCoverH = 182;
  // The cover if it is ready. Reads the saved one, which also brings the real title and
  // author of a book that wasn't opened yet. Null when makeCover() has to run first.
  const BookCover* cover(BookEntry& book);
  // Takes the cover out of the book and saves it. Can take a second for a big picture.
  void makeCover(BookEntry& book);

 private:
  std::string dataDir_;
  std::string booksDir_;
  std::vector<BookEntry> books_;
  bool includeSampleBook_ = true;
  std::string lastBookId_;
  mutable std::map<std::string, std::pair<int, int>> imageSizes_;
  std::map<std::string, BookCover> covers_;

  std::string coverPath(const BookEntry& book) const;
  void saveCover(const BookEntry& book, const BookCover& cover) const;
  bool findCover(BookEntry& book, std::string& encoded) const;

  bool loadContent(BookEntry& book);
  void finalizeBook(BookEntry& book);
  bool readBookImage(const BookEntry& book, const std::string& source, std::string& out) const;
  void seedBuiltinBook();
  void scanBooksDir();
  void loadProgress();
  bool loadEpub(BookEntry& book);
  bool loadCbzOrZip(BookEntry& book);
  bool loadSingleImage(BookEntry& book);
  bool loadFb2(BookEntry& book, std::string* coverId = nullptr);
  bool loadHtml(BookEntry& book);
  bool loadRtf(BookEntry& book);
  bool loadPdf(BookEntry& book);
  bool loadPlainText(BookEntry& book);
};

}  // namespace clara
