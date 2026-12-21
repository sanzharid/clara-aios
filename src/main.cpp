#include "App.h"
#include "core/Dictionary.h"
#include "core/ClockSettings.h"
#include "net/OtaUpdater.h"
#include "net/Sntp.h"
#include "platform/KoboSleepLogic.h"
#include "platform/KoboWifiLogic.h"
#include "platform/WifiSignal.h"
#include "platform/Platform.h"

#include <csignal>
#include <cstdio>
#include <functional>
#include <memory>

#if defined(CLARA_HOST_PREVIEW)
#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include "gfx/QrCode.h"
#include "miniz.h"
#include "net/FileDropServer.h"

#include <cassert>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace clara {
std::unique_ptr<Platform> createHostPlatform(const std::string& fontsDir,
                                           const std::string& dataDir,
                                           const std::string& booksDir,
                                           const std::string& vaultDir,
                                           const std::string& previewOutDir);
void hostSaveSnapshot(Platform& p, const std::string& name, const uint8_t* grayBuf);
int hostGetSleepCount(Platform& p);
void hostSetOnEnterSleep(Platform& p, std::function<void()> cb);
void hostAdvanceClock(Platform& p, uint64_t ms);
}  // namespace clara

namespace {

std::string sendRawHttpLocal(int port, const std::string& req) {
#if defined(_WIN32)
  WSADATA wd{};
  WSAStartup(MAKEWORD(2, 2), &wd);
  SOCKET s = ::socket(AF_INET, SOCK_STREAM, 0);
  assert(s != INVALID_SOCKET);
#else
  int s = ::socket(AF_INET, SOCK_STREAM, 0);
  assert(s >= 0);
#endif
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(static_cast<uint16_t>(port));
  inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
  int rc = ::connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
  assert(rc == 0);
  size_t off = 0;
  while (off < req.size()) {
    int n = ::send(s, req.data() + off, static_cast<int>(req.size() - off), 0);
    assert(n > 0);
    off += static_cast<size_t>(n);
  }
  std::string resp;
  char buf[4096];
  int n = 0;
  while ((n = ::recv(s, buf, sizeof(buf), 0)) > 0) {
    resp.append(buf, static_cast<size_t>(n));
  }
#if defined(_WIN32)
  ::closesocket(s);
#else
  ::close(s);
#endif
  return resp;
}

void writeSyntheticFlatePdf(const std::string& path) {
  const std::string content = "BT /F1 12 Tf 72 720 Td (Hello from compressed PDF stream!) Tj ET";
  mz_ulong compLen = mz_compressBound(static_cast<mz_ulong>(content.size()));
  std::vector<unsigned char> comp(compLen);
  int zrc = mz_compress(comp.data(), &compLen,
                        reinterpret_cast<const unsigned char*>(content.data()),
                        static_cast<mz_ulong>(content.size()));
  assert(zrc == MZ_OK);

  std::ofstream pdf(path, std::ios::binary);
  pdf << "%PDF-1.4\n1 0 obj\n<< /Length " << compLen << " /Filter /FlateDecode >>\nstream\n";
  pdf.write(reinterpret_cast<const char*>(comp.data()), static_cast<std::streamsize>(compLen));
  pdf << "\nendstream\nendobj\n%%EOF\n";
}

std::string longParagraphs(const std::string& word, int count) {
  std::string out;
  for (int i = 0; i < count; ++i) {
    out += "<p>" + word + " " + std::to_string(i) +
           " opens a paragraph that is long enough to wrap over a few lines on the page, so that line breaking, "
           "justification and page breaks all have some real work to do before the next one begins.</p>\n";
  }
  return out;
}

// An EPUB with the things real books use, and an FB2 in the old Windows Cyrillic encoding.
void writeReaderTestBooks(const std::string& booksDir) {
  size_t pngLen = 0;
  std::vector<unsigned char> pixels(40 * 30, 0x20);
  void* png = tdefl_write_image_to_png_file_in_memory(pixels.data(), 40, 30, 1, &pngLen);
  assert(png);

  mz_zip_archive zip{};
  const std::string path = booksDir + "/Reader Test.epub";
  std::remove(path.c_str());
  assert(mz_zip_writer_init_file(&zip, path.c_str(), 0));
  auto add = [&](const char* name, const std::string& data) {
    assert(mz_zip_writer_add_mem(&zip, name, data.data(), data.size(), MZ_DEFAULT_COMPRESSION));
  };
  add("mimetype", "application/epub+zip");
  add("META-INF/container.xml",
      "<container><rootfiles><rootfile full-path=\"OPS/book.opf\"/></rootfiles></container>");
  add("OPS/book.opf",
      "<package><metadata><dc:title>Caf\xC3\xA9 Stories</dc:title><dc:creator>A. Writer</dc:creator></metadata><manifest>"
      "<item id=\"css\" href=\"s.css\" media-type=\"text/css\"/>"
      "<item id=\"nav\" href=\"nav.xhtml\" media-type=\"application/xhtml+xml\" properties=\"nav\"/>"
      "<item id=\"cover\" href=\"cover.xhtml\" media-type=\"application/xhtml+xml\"/>"
      "<item id=\"c1\" href=\"text/one%20a.xhtml\" media-type=\"application/xhtml+xml\"/>"
      "<item id=\"c2\" href=\"text/two.xhtml\" media-type=\"application/xhtml+xml\"/></manifest>"
      "<spine><itemref idref=\"cover\"/><itemref idref=\"c1\"/><itemref idref=\"c2\"/></spine></package>");
  add("OPS/s.css", "p { margin: 0; text-indent: 1.5em } .it, span.x { font-style: italic } .c { text-align:center; }"
                   "@media amzn { p { font-weight: bold } } .gone { display: none }");
  add("OPS/nav.xhtml",
      "<html><body><nav epub:type=\"toc\"><ol><li><a href=\"text/one%20a.xhtml\">First <i>Tale</i></a><ol>"
      "<li><a href=\"text/one%20a.xhtml#mid\">A Scene</a></li></ol></li>"
      "<li><a href=\"text/two.xhtml\">Second</a></li></ol></nav></body></html>");
  add("OPS/cover.xhtml", "<html><body><svg><image xlink:href=\"img/pic.png\"/></svg></body></html>");
  add("OPS/text/one a.xhtml",
      "<html><head><title>hidden</title></head><body><h1>First Tale</h1><p>Na&#239;ve caf&eacute; &#8220;quotes&#8221;, "
      "<b>bold</b> and <span class=\"it\">slanted</span>text.</p><p class=\"gone\">invisible</p>" +
          longParagraphs("Alpha", 30) + "<h2 id=\"mid\">A Scene</h2><p><img src=\"../img/pic.png\"/></p>" +
          longParagraphs("Beta", 20) + "<ul><li>first item</li><li><p>second item</p></li></ul></body></html>");
  add("OPS/text/two.xhtml", "<html><body><h1>Second</h1>" + longParagraphs("Gamma", 25) + "</body></html>");
  add("OPS/img/pic.png", std::string(static_cast<const char*>(png), pngLen));
  std::string base64;
  for (size_t i = 0; i < pngLen; i += 3) {
    static const char* kDigits = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    const auto* p = static_cast<const unsigned char*>(png);
    const size_t n = std::min<size_t>(3, pngLen - i);
    const unsigned v = (p[i] << 16) | (n > 1 ? p[i + 1] << 8 : 0) | (n > 2 ? p[i + 2] : 0);
    for (size_t k = 0; k < 4; ++k) base64 += k <= n ? kDigits[(v >> (18 - 6 * k)) & 63] : '=';
  }
  mz_free(png);
  assert(mz_zip_writer_finalize_archive(&zip) && mz_zip_writer_end(&zip));

  std::ofstream fb(booksDir + "/Cyrillic.fb2", std::ios::binary);
  fb << "<?xml version=\"1.0\" encoding=\"windows-1251\"?><FictionBook><description><title-info><book-title>"
        "\xCA\xED\xE8\xE3\xE0</book-title><coverpage><image l:href=\"#c.png\"/></coverpage></title-info></description><body>"
        "<section><title><p>Part One</p></title><section><title><p>\xC3\xEB\xE0\xE2\xE0 1</p></title>"
        "<p><emphasis>\xCF\xF0\xE8\xE2\xE5\xF2</emphasis>, \xEC\xE8\xF0.</p></section>"
        "<section><title><p>Two</p></title><p>More text.</p></section></section></body><binary id=\"c.png\" content-type=\"image/png\">"
     << base64 << "</binary></FictionBook>";
}

// Library shelves, read marks, hiding, and the menu that opens when a book is held.
void testLibrary(clara::App& app, clara::Platform& platform, const std::string& dataDir, const std::string& booksDir) {
  using namespace clara;
  std::ofstream(booksDir + "/my api key.txt") << "not-a-book";
  std::ofstream(booksDir + "/Plain Novel.txt") << "It was a dark and stormy night.\n\nThe end came soon.";
  std::ofstream(booksDir + "/readme.md") << "# Readme";
  size_t pngLen = 0;
  const std::vector<unsigned char> pixels(16 * 16, 0x40);
  void* png = tdefl_write_image_to_png_file_in_memory(pixels.data(), 16, 16, 1, &pngLen);
  assert(png);
  auto writeZip = [&](const std::string& name, const std::vector<std::string>& entries) {
    const std::string path = booksDir + "/" + name;
    std::remove(path.c_str());
    mz_zip_archive zip{};
    assert(mz_zip_writer_init_file(&zip, path.c_str(), 0));
    for (const auto& e : entries) assert(mz_zip_writer_add_mem(&zip, e.c_str(), png, pngLen, MZ_NO_COMPRESSION));
    assert(mz_zip_writer_finalize_archive(&zip) && mz_zip_writer_end(&zip));
  };
  writeZip("Plugin Backup.zip", {"main.lua", "meta.lua", "icon.png"});
  writeZip("Short Comic.zip", {"01.png", "02.png", "info.xml"});
  mz_free(png);
  app.library().rescan();

  auto find = [&](const std::string& file) {
    for (auto& b : app.library().books()) {
      if (b.path == booksDir + "/" + file) return &b;
    }
    assert(false);
    return static_cast<BookEntry*>(nullptr);
  };
  auto send = [&](InputEvent::Type type, const std::string& id) {
    app.render();
    for (int y = 2; y < Canvas::HEIGHT; y += 4) {
      for (int x = 2; x < Canvas::WIDTH; x += 4) {
        if (app.hits().hitTest(x, y) != id) continue;
        app.handleEvent({type, x, y});
        app.render();
        return true;
      }
    }
    return false;
  };
  auto tap = [&](const std::string& id) { return send(InputEvent::Tap, id); };
  auto shown = [&](const std::string& id) {
    app.render();
    for (int y = 2; y < Canvas::HEIGHT; y += 4) {
      for (int x = 2; x < Canvas::WIDTH; x += 4) {
        if (app.hits().hitTest(x, y) == id) return true;
      }
    }
    return false;
  };
  // Whether a book is on any page of the shelf that is showing.
  auto listed = [&](const std::string& bookId) {
    for (int i = 0; i < 10; ++i) tap("lib:prev");
    for (int i = 0; i < 10; ++i) {
      if (shown("lib:open:" + bookId)) return true;
      tap("lib:next");
    }
    return false;
  };
  auto shot = [&](const char* name) {
    app.showToast("");
    app.render();
    hostSaveSnapshot(platform, name, app.canvas().data());
  };

  const std::string key = find("my api key.txt")->id, novel = find("Plain Novel.txt")->id;
  const std::string epub = find("Reader Test.epub")->id, fb2 = find("Sample Fiction.fb2")->id;
  const std::string comic = find("Short Comic.zip")->id, backup = find("Plugin Backup.zip")->id;
  auto entry = [&](const std::string& id) { return app.library().findById(id); };

  // Books only by default; other files have their own shelf
  app.navigateTo(ScreenId::Library);
  assert(tap("lib:shelf:0") && tap("lib:status:0"));
  assert(listed(epub) && listed(fb2) && listed(find("Compressed Paper.pdf")->id));
  for (const std::string& id : {key, novel, comic, backup, find("readme.md")->id, find("Web Clip.html")->id}) assert(!listed(id));
  assert(tap("lib:shelf:1") && listed(comic) && !listed(backup) && !listed(epub));
  assert(tap("lib:shelf:2") && listed(key) && listed(backup) && listed(novel) && !listed(comic) && !listed(epub));
  assert(listed(backup));
  shot("48_library_files");

  // A text file that is a book can be moved, and moved back
  assert(listed(novel) && send(InputEvent::LongPress, "lib:open:" + novel));
  assert(!shown("pal:book:read") && tap("pal:book:shelf") && !listed(novel));
  assert(tap("lib:shelf:0") && listed(novel));

  // Read marks: the button on the card, the filters, and the menu
  assert(listed(fb2) && !entry(fb2)->isRead() && tap("lib:read:" + fb2) && entry(fb2)->isRead());
  shot("49_library_books");
  assert(tap("lib:status:2") && listed(fb2) && !listed(novel));
  assert(tap("lib:status:1") && !listed(fb2) && listed(novel));
  assert(tap("lib:status:2") && send(InputEvent::LongPress, "lib:open:" + fb2));
  assert(tap("pal:book:read") && !entry(fb2)->isRead() && !listed(fb2));
  // Finishing a book marks it read; unmarking it holds until it is finished again
  BookEntry probe;
  probe.progressPct = 100.0f;
  assert(probe.isRead());
  probe.setRead(false);
  assert(!probe.isRead() && probe.readMark == 0);
  {
    BookEntry* b = entry(fb2);
    b->progressPct = 100.0f;
    b->setRead(false);
    app.library().saveProgress();
    assert(!b->isRead());
    b->progressPct = 40.0f;
    app.library().saveProgress();
    b->progressPct = 100.0f;
    assert(b->isRead());
    b->progressPct = 10.0f;
    app.library().saveProgress();
  }

  // The menu for a held book has its own actions and none of the unrelated links
  assert(tap("lib:status:0") && listed(epub) && send(InputEvent::LongPress, "lib:open:" + epub));
  for (const char* gone : {"pal:act:xref", "pal:act:lookup", "pal:act:vibe", "pal:act:daemon"}) assert(!shown(gone));
  assert(shown("pal:book:open") && shown("pal:book:read") && !shown("pal:book:shelf") && shown("pal:act:summarize"));
  shot("50_library_menu");

  // Its AI actions are about the held book, not the one that was open last
  app.openBook("master-emissary", 1);
  const std::string openPassage = app.currentReadingPassage();
  app.navigateTo(ScreenId::Library);
  assert(listed(novel) && send(InputEvent::LongPress, "lib:open:" + novel));
  assert(app.currentReadingPassage().find("dark and stormy") != std::string::npos);
  assert(tap("pal:close"));
  app.navigateTo(ScreenId::Reader);
  assert(app.currentReadingPassage() == openPassage);

  // Hiding takes a book off its shelf and out of the count; it can be brought back
  app.navigateTo(ScreenId::Library);
  const size_t count = app.library().visibleBookCount();
  assert(listed(epub) && send(InputEvent::LongPress, "lib:open:" + epub) && tap("pal:book:hide"));
  assert(!listed(epub) && app.library().visibleBookCount() == count - 1);
  assert(std::filesystem::exists(booksDir + "/Reader Test.epub"));
  assert(tap("lib:shelf:3") && listed(epub) && !listed(fb2));
  shot("51_library_hidden");

  // Everything set here survives a restart
  entry(fb2)->setRead(true);
  app.library().saveProgress();
  {
    BookLibrary again;
    again.init(dataDir, booksDir);
    assert(again.findById(epub)->hidden && !again.findById(fb2)->hidden && again.findById(fb2)->isRead());
    assert(again.findById(novel)->shelf() == BookShelf::Books && again.findById(key)->shelf() == BookShelf::Files);
  }
  assert(listed(epub) && send(InputEvent::LongPress, "lib:open:" + epub) && tap("pal:book:hide"));
  assert(!listed(epub));
  shot("52_library_nothing_hidden");
  assert(tap("lib:shelf:0") && listed(epub));

  // Holding an empty spot opens the short general menu; other screens keep the full one
  app.handleEvent({InputEvent::LongPress, 6, 700});
  app.render();
  assert(!shown("pal:book:open") && shown("pal:act:note") && !shown("pal:act:daemon") && tap("pal:close"));
  app.navigateTo(ScreenId::Workspace);
  app.handleEvent({InputEvent::LongPress, 500, 500});
  assert(shown("pal:act:daemon") && shown("pal:act:vibe") && tap("pal:close"));

  // Covers and real titles appear by themselves, one per tick, and are kept for next time
  {
    std::filesystem::remove_all(dataDir + "/covers");
    app.library().rescan();
    assert(find("Reader Test.epub")->title == "Reader Test" && app.library().cover(*find("Reader Test.epub")) == nullptr);
    app.navigateTo(ScreenId::Library);
    assert(tap("lib:shelf:0"));
    for (int page = 0; page < 5; ++page) {
      for (int i = 0; i < 8; ++i) app.tick();
      tap("lib:next");
    }
    const BookCover* c = app.library().cover(*find("Reader Test.epub"));
    assert(c && c->w == 40 && c->h == 30 && c->gray[0] == 0x20 && find("Reader Test.epub")->title == "Café Stories");
    assert(app.library().cover(*find("Cyrillic.fb2"))->w == 40 && find("Cyrillic.fb2")->title == "Книга");
    assert(app.library().cover(*find("Compressed Paper.pdf"))->gray.empty());
    assert(!find("Reader Test.epub")->loaded);
    app.library().makeCover(*find("Short Comic.zip"));
    assert(app.library().cover(*find("Short Comic.zip"))->w == 16);

    BookLibrary again;
    again.init(dataDir, booksDir);
    BookEntry* b = again.findById(epub);
    assert(again.cover(*b) && again.cover(*b)->w == 40 && b->title == "Café Stories");
    std::ofstream(dataDir + "/covers/" + epub + ".cover") << "CLRCOV1\nold\n\n\n9999 9999\n";  // stale or damaged
    again.rescan();
    assert(again.cover(*again.findById(epub)) == nullptr);
  }

  // The book opened last comes first
  app.openBook(fb2);
  app.openBook(epub);
  app.navigateTo(ScreenId::Library);
  app.render();
  assert(app.hits().hitTest(400, 300) == "lib:open:" + epub && app.hits().hitTest(400, 540) == "lib:open:" + fb2);
  for (int i = 0; i < 8; ++i) app.tick();
  shot("54_library_covers");
  {
    BookLibrary again;
    again.init(dataDir, booksDir);
    assert(again.findById(epub)->openOrder > again.findById(fb2)->openOrder && again.findById(fb2)->openOrder > 0);
  }

  // Largest interface text still fits the cards
  app.navigateTo(ScreenId::Library);
  FontEngine& fonts = const_cast<FontEngine&>(app.fonts());
  const int scale = app.store().config().uiFontScalePct;
  fonts.setUiScalePct(145);
  shot("53_library_large_text");
  fonts.setUiScalePct(scale);
  for (const char* name : {"my api key.txt", "Plain Novel.txt", "readme.md", "Plugin Backup.zip", "Short Comic.zip"}) {
    std::filesystem::remove(booksDir + "/" + name);
  }
  app.library().rescan();
  std::printf("LIBRARY_TESTS_PASSED\n");
}

void testReader(clara::App& app, clara::Platform& platform, const std::string& dataDir, const std::string& booksDir,
                const std::function<bool(const std::string&)>& tap) {
  using namespace clara;
  auto shot = [&](const char* name) {
    app.showToast("");
    app.render();
    hostSaveSnapshot(platform, name, app.canvas().data());
  };
  auto hasHit = [&](const char* id) {
    app.render();
    for (int y = 2; y < Canvas::HEIGHT; y += 4) {
      for (int x = 2; x < Canvas::WIDTH; x += 4) {
        if (app.hits().hitTest(x, y) == id) return true;
      }
    }
    return false;
  };
  BookEntry* fb2 = nullptr;
  BookEntry* book = nullptr;
  for (auto& b : app.library().books()) {
    if (b.path.find("Cyrillic.fb2") != std::string::npos) fb2 = &b;
    if (b.path.find("Reader Test.epub") != std::string::npos) book = &b;
  }
  assert(fb2 && book && app.library().ensureLoaded(*fb2) && app.library().ensureLoaded(*book));

  // Encoding, nested sections and titles
  assert(fb2->title == "Книга" && fb2->chapters.size() == 2 && fb2->toc.size() == 3);
  assert(fb2->toc[1].title == "Глава 1" && fb2->toc[1].depth == 1 && fb2->toc[1].offset > 0);
  assert(fb2->chapters[0].text.find("Привет, мир.") != std::string::npos);

  // Formatting, entities, stylesheet, pictures and contents
  assert(book->title == "Café Stories" && book->chapters.size() == 3);
  const BookChapter& one = book->chapters[1];
  assert(one.text.find("Naïve café “quotes”, bold and slantedtext.") != std::string::npos);
  assert(one.text.find("hidden") == std::string::npos && one.text.find("invisible") == std::string::npos);
  assert(one.text.find("•\u00A0second item") != std::string::npos);
  assert(one.blocks[0].kind == BlockKind::Heading && !one.blocks[1].firstLineIndent && one.blocks[2].firstLineIndent);
  auto styled = [&](const std::string& word) {
    const size_t at = one.text.find(word);
    for (const auto& sp : one.spans) {
      if (sp.start == at && sp.end == at + word.size()) return static_cast<int>(sp.style);
    }
    return 0;
  };
  assert(styled("bold") == kSpanBold && styled("slanted") == kSpanItalic);
  assert(book->toc.size() == 3 && book->toc[0].title == "First Tale" && book->toc[1].depth == 1);
  assert(one.text.compare(book->toc[1].offset, 7, "A Scene") == 0);
  int w = 0, h = 0;
  assert(app.library().imageSize(*book, "OPS/img/pic.png", w, h) && w == 40 && h == 30);

  // Layout: no text lost or repeated, everything inside the page, both edges straight when justified
  for (int px : {22, 38, 76}) {
    PageStyle st;
    st.fontPx = px;
    const auto pages = layoutPages(one.text, one.blocks, one.spans, app.fonts(), st,
                                   [&](const std::string& s, int& iw, int& ih) { return app.library().imageSize(*book, s, iw, ih); });
    std::string seen, want;
    for (size_t i = 0; i < pages.size(); ++i) {
      assert(i == 0 || pages[i].start == pages[i - 1].end);
      assert(pages[i].end > pages[i].start && pageForOffset(pages, pages[i].start) == static_cast<int>(i));
      for (const auto& line : pages[i].lines) {
        assert(line.y >= 0 && line.y + line.h <= st.height);
        assert(line.start >= pages[i].start && line.end <= pages[i].end);
        for (const auto& word : line.words) {
          assert(word.x >= 0 && word.x + word.w <= st.width);
          seen += one.text.substr(word.start, word.end - word.start);
        }
      }
      for (const auto& img : pages[i].images) assert(img.rect.y + img.rect.h <= st.height);
    }
    for (size_t i = 0; i < one.text.size(); ++i) {
      if (one.text.compare(i, 3, kImageChar) == 0) i += 2;
      else if (one.text[i] != ' ' && one.text[i] != '\n') want += one.text[i];
    }
    assert(seen == want);
  }

  // Reading: turn pages across chapters and back to the same place
  app.openBook(book->id, 0);
  shot("30_reader_cover");
  assert(tap("reader:next_page") && book->currentChapter == 1 && book->currentOffset == 0);
  shot("31_reader_page");
  assert(tap("reader:next_page") && book->currentChapter == 1 && book->currentOffset > 0);
  assert(tap("reader:prev_page") && book->currentOffset == 0);
  assert(tap("reader:prev_page") && book->currentChapter == 0);
  assert(tap("reader:next_page") && tap("reader:next_page") && tap("reader:next_page"));
  const uint32_t place = book->currentOffset;

  // Text settings never move the place in the book
  assert(tap("reader:menu"));
  shot("32_reader_menu");
  assert(tap("reader:text"));
  for (int i = 0; i < 3; ++i) assert(tap("reader:size_inc"));
  assert(tap("reader:spacing_inc") && tap("reader:margin_inc") && tap("reader:font_next") && tap("reader:align_left"));
  assert(app.store().config().readerFontSize == 58 && !app.store().config().readerJustify);
  assert(book->currentOffset == place);
  assert(tap("reader:font_prev") && tap("reader:align_justify") && tap("reader:spacing_dec") && tap("reader:margin_dec"));
  for (int i = 0; i < 3; ++i) assert(tap("reader:size_dec"));
  shot("33_reader_text_settings");
  assert(tap("reader:page_dark"));
  assert(tap("reader:close_panel"));
  shot("34_reader_dark_page");
  assert(app.canvas().getPixel(3, 700) == 0);
  assert(tap("reader:menu") && tap("reader:text") && tap("reader:page_light") && tap("reader:close_panel"));
  assert(app.store().config().readerFontSize == 38 && app.store().config().readerFontFamily == "Noto Serif");
  assert(book->currentOffset == place);

  // Bookmark this page, jump through the contents, and return
  assert(tap("reader:bookmark") && book->bookmarks.size() == 1 && book->bookmarks[0].offset == place);
  shot("35_reader_bookmarked");
  assert(tap("reader:menu") && tap("reader:contents"));
  shot("36_reader_contents");
  assert(tap("reader:goto:1") && book->currentOffset == book->toc[1].offset);
  shot("37_reader_scene_with_picture");
  assert(tap("reader:menu") && tap("reader:next_chapter") && book->currentChapter == 2);
  assert(tap("reader:return") && book->currentOffset == book->toc[1].offset);
  assert(tap("reader:contents") && tap("reader:tab_bookmarks"));
  shot("38_reader_bookmarks");
  assert(tap("reader:goto:0") && book->currentOffset == place);

  // Dragging the slider previews; letting go jumps
  assert(tap("reader:menu"));
  app.render();
  InputEvent drag;
  drag.type = InputEvent::DragMove;
  for (int y = 972; y < Canvas::HEIGHT && drag.startY == 0; ++y) {
    if (app.hits().hitTest(536, y) == "reader:scrub") drag.startY = y + 20;
  }
  drag.startX = 300;
  drag.x = 850;
  drag.y = drag.startY;
  app.handleEvent(drag);
  assert(book->currentOffset == place);
  drag.type = InputEvent::SwipeRight;  // a quick drag ends as a swipe
  app.handleEvent(drag);
  assert(book->currentChapter == 2 && book->progressPct > 90.0f);
  assert(tap("reader:close_panel"));
  while (book->progressPct < 100.0f) assert(tap("reader:next_page"));

  // AI summaries are about the page they were asked on, and leave the reader there
  {
    const int wasChapter = book->currentChapter;
    const uint32_t wasOffset = book->currentOffset;
    app.openBook(book->id, 1);
    for (int i = 0; i < 4; ++i) assert(tap("reader:next_page"));
    const uint32_t at = book->currentOffset;
    assert(at > 0);  // well into the chapter
    const std::string pageText = app.currentReadingPassage();
    assert(tap("reader:menu") && tap("reader:synthesize"));
    app.waitForAsyncIdle();
    assert(book->currentChapter == 1 && book->currentOffset == at);
    shot("39_reader_summary");
    assert(pageText.compare(0, 200, app.currentReadingPassage(), 0, 200) == 0);  // same first lines on top
    assert(tap("reader:split_close") && app.currentReadingPassage() == pageText);

    app.handleEvent({InputEvent::SwipeUp, 500, 1000, 500, 1400});
    assert(tap("pal:act:summarize"));
    app.waitForAsyncIdle();
    assert(book->currentOffset == at && tap("reader:split_close") && app.currentReadingPassage() == pageText);

    const std::string summary = app.ai().synthesizePassage(book, 1, pageText, true, false).detailText;
    assert(summary.find("opens a paragraph") != std::string::npos);

    // Asked from another screen, the answer stays on that screen
    app.navigateTo(ScreenId::Browser);
    app.render();
    app.handleEvent({InputEvent::LongPress, 500, 500});
    assert(tap("pal:act:summarize"));
    app.waitForAsyncIdle();
    app.render();
    shot("40_browser_summary");
    assert(app.hits().hitTest(536, 700).rfind("reader:", 0) != 0 && tap("pal:clear_res") && tap("pal:close"));
    app.openBook(book->id, wasChapter);
    book->currentOffset = wasOffset;
    app.library().saveProgress();
    app.render();
  }

  // Folding and search
  assert(foldText(" L’Été\u00A0 DÉJÀ ") == "l'ete deja" && foldText("Ёлка МИР") == "елка мир" && foldText("ŽŠ") == foldText("žš"));
  {
    const auto hits = searchBook(*book, "NAIVE cafe \"quotes\"");
    assert(hits.size() == 1 && hits[0].chapter == 1);
    assert(one.text.substr(hits[0].start, hits[0].end - hits[0].start) == "Naïve café “quotes”");
    assert(searchBook(*book, "gamma").size() == 25 && searchBook(*book, "gamma", 7).size() == 7);
    assert(searchBook(*book, "zebra").empty() && searchBook(*book, "  ").empty());
    assert(searchBook(*fb2, "ПРИВЕТ").size() == 1);
  }
  {
    uint32_t a = 0, z = 0;
    const std::string t = "He said “don’t”—twice.";
    assert(wordAround(t, 12, a, z) && t.substr(a, z - a) == "don’t");
    assert(!wordAround(t, 2, a, z) && wordAround(t, 0, a, z) && a == 0 && z == 2);
    assert(wordAround(t, static_cast<uint32_t>(t.size()) - 2, a, z) && t.substr(a, z - a) == "twice");
  }

  // Dictionary, with inflected and irregular forms
  {
    std::string head, def;
    auto base = [&](const char* w) { return lookupWord(w, head, def) ? head : std::string("-"); };
    assert(base("Paragraph") == "paragraph" && def.find("noun") != std::string::npos);
    assert(base("went") == "go" && base("mice") == "mouse" && base("jumped") == "jump" && base("boxes") == "box");
    assert(base("stopped") == "stopped" && def.rfind("Form of “stop”\nverb", 0) == 0 && def.find("nose") != std::string::npos);
    assert(base("saw") == "saw" && def.find("Form of “see”") != std::string::npos);
    assert(base("wolves") == "wolf" && base("smiled") == "smile" && base("dog’s") == "dog");
    assert(base("a") == "a" && base("zymosis") == "zymosis" && base("qqqq") == "-" && base("") == "-" && base("мир") == "-");
  }

  // Hold a word for its definition, drag to select more, highlight it and add a note
  {
    const int wasChapter = book->currentChapter;
    const uint32_t wasOffset = book->currentOffset;
    app.openBook(book->id, 1);
    assert(tap("reader:next_page"));
    const uint32_t at = book->currentOffset;
    app.render();
    app.handleEvent({InputEvent::LongPress, 500, 500});
    assert(hasHit("reader:sel_highlight"));
    shot("41_reader_definition");
    InputEvent move;
    move.type = InputEvent::DragMove;
    move.startX = 500;
    move.startY = 500;
    move.x = 800;
    move.y = 590;
    app.handleEvent(move);
    app.render();
    assert(!hasHit("reader:sel_highlight"));  // the panel is out of the way while dragging
    move.type = InputEvent::DragEnd;
    app.handleEvent(move);
    shot("42_reader_selection");
    assert(tap("reader:sel_highlight") && book->highlights.size() == 1 && book->currentOffset == at);
    const Highlight first = book->highlights[0];
    assert(first.end > first.start + 60 && first.text.size() >= 60);
    shot("43_reader_highlight");

    // Tap it to add a note, then remove a second one that touched nothing
    assert(tap("reader:hl:0") && tap("reader:sel_note"));
    for (char c : std::string("ok")) app.handleEvent({InputEvent::KeyChar, 0, 0, 0, 0, 0, 0, c});
    app.handleEvent({InputEvent::KeyEnter});
    assert(book->highlights.size() == 1 && book->highlights[0].note == "ok");
    app.render();
    app.handleEvent({InputEvent::LongPress, 500, 1000});
    assert(tap("reader:sel_highlight") && book->highlights.size() == 2 && book->highlights[1].start > first.end);
    shot("44_reader_notes");
    assert(tap("reader:hl:1") && tap("reader:sel_highlight") && book->highlights.size() == 1);

    // A selection that overlaps a highlight joins it and keeps its note
    app.render();
    app.handleEvent({InputEvent::LongPress, 500, 700});
    move.type = InputEvent::DragMove;
    move.startY = 700;
    move.y = 540;
    app.handleEvent(move);
    move.type = InputEvent::DragEnd;
    app.handleEvent(move);
    assert(tap("reader:sel_highlight") && book->highlights.size() == 1);
    assert(book->highlights[0].note == "ok" && book->highlights[0].start == first.start && book->highlights[0].end > first.end);

    assert(tap("reader:menu") && tap("reader:contents") && tap("reader:tab_highlights"));
    shot("45_reader_highlight_list");
    assert(tap("reader:highlights_copy"));
    const size_t notes = app.store().notes().size();
    assert(tap("reader:highlights_copy") && app.store().notes().size() == notes);
    assert(tap("reader:goto:0") && book->currentOffset <= first.start);

    // Search from the menu, open a result, go back
    app.render();
    assert(tap("reader:menu") && tap("reader:search"));
    for (char c : std::string("gamma 1")) app.handleEvent({InputEvent::KeyChar, 0, 0, 0, 0, 0, 0, c});
    app.handleEvent({InputEvent::KeyEnter});
    shot("46_reader_search");
    assert(tap("reader:goto:3") && book->currentChapter == 2);
    shot("47_reader_search_result");
    assert(app.currentReadingPassage().find("Gamma 12") != std::string::npos);
    assert(tap("reader:menu"));
    shot("48_reader_menu");
    assert(tap("reader:return") && book->currentChapter == 1);

    // Reading pace: only pages that took a sensible time count
    const float before = book->paceSeconds;
    assert(tap("reader:close_panel") && tap("reader:next_page") && book->paceSeconds == before);
    hostAdvanceClock(platform, 60 * 1000);
    assert(tap("reader:next_page") && book->paceSeconds > before + 59.0f && book->paceBytes > 0.0f);

    app.openBook(book->id, wasChapter);
    book->currentOffset = wasOffset;
    app.library().saveProgress();
    app.render();
  }

  // Place, bookmarks and last book survive a restart; so do entries of books that are missing now
  {
    BookLibrary again;
    again.init(dataDir, booksDir);
    BookEntry* b = again.findById(book->id);
    assert(again.lastBookId() == book->id && b->bookmarks.size() == 1 && b->bookmarks[0].offset == place);
    assert(b->highlights.size() == 1 && b->highlights[0].note == "ok" && b->paceSeconds > 0.0f);
    assert(again.ensureLoaded(*b) && b->currentChapter == 2 && b->currentOffset == book->currentOffset);
    BookLibrary empty;
    empty.init(dataDir, "");
    empty.saveProgress();
    again.rescan();
    assert(again.findById(book->id)->currentChapter == 2);
  }
  // A page number saved by an older version lands in the same file
  {
    const std::string oldDir = dataDir + "/old_state";
    std::filesystem::create_directories(oldDir);
    std::ofstream(oldDir + "/library_state.json")
        << "{\"books\":{\"" << book->id << "\":{\"chapter\":1,\"page\":1,\"progress\":50}}}";
    BookLibrary old;
    old.init(oldDir, booksDir);
    BookEntry* b = old.findById(book->id);
    assert(old.ensureLoaded(*b) && b->currentChapter == 2 && b->currentOffset == 900);
  }
  assert(tap("reader:bookmark") && tap("reader:bookmark") && book->bookmarks.size() == 1);
  app.openBook("master-emissary", 1);
  std::printf("READER_TESTS_PASSED\n");
}


}  // namespace

int main(int argc, char** argv) {
  std::string root = (argc > 1) ? argv[1] : ".";
  std::string fontsDir = root + "/assets/fonts";
  std::string dataDir = root + "/preview_data";
  std::string booksDir = (argc > 2) ? argv[2] : (root + "/preview_books");
  std::string vaultDir = root + "/preview_vault";
  std::string outDir = root + "/preview_out";

  std::filesystem::remove_all(dataDir);
  std::filesystem::remove_all(booksDir + "/Downloads");
  std::filesystem::create_directories(booksDir);
  std::filesystem::create_directories(dataDir);

  // Seed API key + FB2 + RTF + HTML + FlateDecode PDF fixtures
  {
    std::ofstream kf(dataDir + "/gemini_api_key.txt");
    kf << "test-key-for-default-check\n";
  }
  {
    std::ofstream fb(booksDir + "/Sample Fiction.fb2");
    fb << "<FictionBook><description><title-info><book-title>Sample FB2 Novel</book-title>"
          "<author><first-name>Jane</first-name><last-name>Doe</last-name></author></title-info></description>"
          "<body><section><title><p>Chapter One</p></title><p>FictionBook 2 parsing test paragraph.</p></section></body></FictionBook>";
  }
  {
    std::ofstream rt(booksDir + "/Notes Essay.rtf");
    rt << "{\\rtf1\\ansi{\\fonttbl{\\f0 Arial;}}\\pard Hello from RTF format!\\par Second paragraph here.}";
  }
  {
    std::ofstream ht(booksDir + "/Web Clip.html");
    ht << "<html><head><title>HTML Book Clip</title></head><body><p>Saved HTML reading test.</p></body></html>";
  }
  writeSyntheticFlatePdf(booksDir + "/Compressed Paper.pdf");
  writeReaderTestBooks(booksDir);

  {
    // Wi-Fi signal parsing for the status bar
    const std::string wireless =
        "Inter-| sta-|   Quality        |   Discarded packets               | Missed | WE\n"
        " face | tus | link level noise |  nwid  crypt   frag  retry   misc | beacon | 22\n"
        "  eth1: 0000   10.  -90.  -256        0      0      0      0      0        0\n"
        " wlan0: 0000   54.  -56.  -256        0      0      0      0      0        0\n"
        " mlan0: 0000   40.  200.  0           0      0      0      0      0        0\n";
    auto w = clara::parseProcNetWireless(wireless, "wlan0");
    assert(w.valid && w.linkQuality == 54 && w.levelDbm == -56);
    assert(clara::wifiBarsFromSample(w) == 3);
    auto m = clara::parseProcNetWireless(wireless, "mlan0");
    assert(m.valid && m.levelDbm == -56);
    auto e = clara::parseProcNetWireless(wireless, "eth1");
    assert(clara::wifiBarsFromSample(e) == 0);
    assert(!clara::parseProcNetWireless(wireless, "wlan9").valid);
    assert(clara::wifiBarsFromSample(clara::parseProcNetWireless(wireless, "wlan9")) == -1);
    assert(clara::wifiBarsFromDbm(-40) == 4 && clara::wifiBarsFromDbm(-70) == 2 && clara::wifiBarsFromDbm(-95) == 0);
    assert(clara::wifiBarsFromQuality(70) == 4 && clara::wifiBarsFromQuality(10) == 1 && clara::wifiBarsFromQuality(0) == 0);
    assert(clara::parseWpaSignalPollRssi("RSSI=-63\nLINKSPEED=72\nNOISE=9999\n") == -63);
    assert(clara::parseWpaSignalPollRssi("FAIL\n") == 0);
  }

  clara::QrCode qr;
  assert(qr.encode("http://192.168.1.42:8080") && qr.size() == 25);

  auto platform = clara::createHostPlatform(fontsDir, dataDir, booksDir, vaultDir, outDir);
  clara::App app(*platform);
  if (!app.init()) {
    std::fprintf(stderr, "Failed to init Clara AIOS host test\n");
    return 1;
  }

  assert(app.store().config().aiMode == "gemini");
  assert(app.store().config().cloudSyncEnabled == true);
  assert(app.store().config().readerFontSize == 38);
  assert(app.store().config().uiFontScalePct == 120);
  assert(app.store().config().autoContextualizer == false);
  {
    const auto& fams = app.fonts().availableFamilies();
    auto hasFam = [&](const std::string& n) { return std::find(fams.begin(), fams.end(), n) != fams.end(); };
    assert(hasFam("Noto Sans") && hasFam("Ubuntu") && hasFam("DejaVu Sans") && hasFam("Noto Serif"));
  }

  // Taps the middle of the first area registered under a hit id, wherever it is on screen.
  auto tapId = [&](const std::string& id) {
    app.render();
    for (int y = 2; y < clara::Canvas::HEIGHT; y += 4) {
      for (int x = 2; x < clara::Canvas::WIDTH; x += 4) {
        if (app.hits().hitTest(x, y) != id) continue;
        app.handleEvent({clara::InputEvent::Tap, x, y});
        return true;
      }
    }
    return false;
  };
  auto openQuickSettings = [&]() {
    clara::InputEvent ev;
    ev.type = clara::InputEvent::SwipeDown;
    ev.startX = 500;
    ev.startY = 20;
    app.handleEvent(ev);
    app.render();
  };

  // 1. Verify all book formats (EPUB/KEPUB, CBZ, FB2, RTF, HTML, PDF)
  bool checkedKepub = false, checkedFb2 = false, checkedRtf = false, checkedHtml = false, checkedPdf = false, checkedCbz = false;
  std::string cbzId, kepubId;
  for (auto& b : app.library().books()) {
    if (b.format == "KEPUB") {
      assert(app.library().ensureLoaded(b) && !b.chapters.empty());
      checkedKepub = true;
      kepubId = b.id;
    } else if (b.format == "FB2") {
      assert(app.library().ensureLoaded(b) && !b.chapters.empty());
      checkedFb2 = true;
    } else if (b.format == "RTF") {
      assert(app.library().ensureLoaded(b) && b.chapters[0].text.find("Hello from RTF") != std::string::npos);
      checkedRtf = true;
    } else if (b.format == "HTML") {
      assert(app.library().ensureLoaded(b) && b.chapters[0].text.find("Saved HTML") != std::string::npos);
      checkedHtml = true;
    } else if (b.format == "PDF") {
      assert(app.library().ensureLoaded(b) && b.chapters[0].text.find("Hello from compressed PDF") != std::string::npos);
      checkedPdf = true;
    } else if (b.format == "CBZ") {
      assert(app.library().ensureLoaded(b) && b.isImageBook && b.imageEntries.size() >= 10);
      checkedCbz = true;
      cbzId = b.id;
    }
  }
  assert(checkedFb2 && checkedRtf && checkedHtml && checkedPdf);
  (void)checkedKepub;
  (void)kepubId;

  // 2. Render Workspace Page 1 (Core) & Page 2 (Tools)
  clara::hostSaveSnapshot(*platform, "01_workspace_p1", app.canvas().data());
  app.handleEvent({clara::InputEvent::Tap, 960, 130});  // tap Tools pill
  app.render();
  clara::hostSaveSnapshot(*platform, "02_workspace_p2", app.canvas().data());
  app.handleEvent({clara::InputEvent::Tap, 800, 130});  // tap Core pill back
  app.render();

  // 3. Reader Focus (clean by default -> toggle AI Context ON & OFF) + Split-Screen Async Synthesis
  app.openBook("master-emissary", 1);
  app.render();
  clara::hostSaveSnapshot(*platform, "03_reader_focus_clean", app.canvas().data());
  assert(app.hits().hitTest(980, 480) != "reader:pill");
  // The page is clean; the AI buttons live in the menu
  assert(app.hits().hitTest(536, 700) == "reader:menu");
  assert(app.hits().hitTest(100, 700) == "reader:prev_page" && app.hits().hitTest(1000, 1300) == "reader:next_page");

  // Toggle inline AI Context ON and OFF via Quick Settings
  openQuickSettings();
  assert(tapId("qs:toggle_ai_ctx"));
  assert(app.store().config().autoContextualizer == true);
  assert(tapId("qs:close"));
  app.showToast("");
  app.render();
  clara::hostSaveSnapshot(*platform, "03b_reader_focus_ai_on", app.canvas().data());
  openQuickSettings();
  assert(tapId("qs:toggle_ai_ctx") && tapId("qs:close"));
  assert(app.store().config().autoContextualizer == false);

  // Synthesize from the menu -> triggers async synthesis
  assert(tapId("reader:menu") && tapId("reader:synthesize"));
  app.waitForAsyncIdle();
  app.showToast("");
  app.render();
  clara::hostSaveSnapshot(*platform, "04_reader_split_synthesis", app.canvas().data());

  // Tap Deepen Synthesis (async)
  assert(tapId("reader:deepen"));
  app.waitForAsyncIdle();
  assert(tapId("reader:split_close"));
  app.render();

  testReader(app, *platform, dataDir, booksDir, tapId);
  testLibrary(app, *platform, dataDir, booksDir);

  // 4. Knowledge Graph & Backlink pagination
  app.navigateTo(clara::ScreenId::KnowledgeGraph);
  app.render();
  clara::hostSaveSnapshot(*platform, "05_knowledge_graph", app.canvas().data());
  app.handleEvent({clara::InputEvent::Tap, 960, 992});  // Backlink Next >
  app.render();

  // 5. Flashcards SM-2 review + persistence check
  app.navigateTo(clara::ScreenId::Flashcards);
  app.render();
  clara::hostSaveSnapshot(*platform, "06_flashcards_review", app.canvas().data());
  app.handleEvent({clara::InputEvent::Tap, 640, 1225});  // Good (+2d)
  app.render();
  {
    clara::DataStore reloadCheck;
    reloadCheck.init(dataDir, booksDir, vaultDir);
    assert(reloadCheck.flashcards()[0].reps >= 2);
  }
  assert(!app.store().exportAnkiTsv().empty());

  // 6. Daemon Console
  app.navigateTo(clara::ScreenId::DaemonConsole);
  app.render();
  clara::hostSaveSnapshot(*platform, "07_daemon_console", app.canvas().data());

  // 7. Command Palette over Reader Focus
  app.navigateTo(clara::ScreenId::Reader);
  app.render();
  app.handleEvent({clara::InputEvent::SwipeUp, 500, 1000, 500, 1400});
  app.render();
  clara::hostSaveSnapshot(*platform, "08_command_palette", app.canvas().data());
  app.handleEvent({clara::InputEvent::Tap, 890, 1280});  // Esc close
  app.render();

  // 8. Quick Settings + Reader/UI Font scaling + Font Family + AI Context toggle
  openQuickSettings();
  clara::hostSaveSnapshot(*platform, "09_quick_settings", app.canvas().data());
  app.handleEvent({clara::InputEvent::Tap, 940, 588});  // A+ -> 44px
  assert(app.store().config().readerFontSize == 44);
  app.handleEvent({clara::InputEvent::Tap, 795, 588});  // A- -> 38px
  assert(app.store().config().readerFontSize == 38);
  app.handleEvent({clara::InputEvent::Tap, 940, 680});  // UI+ -> 130%
  assert(app.store().config().uiFontScalePct == 130);
  app.handleEvent({clara::InputEvent::Tap, 280, 775});  // UI Font -> Ubuntu
  assert(app.store().config().uiFontFamily == "Ubuntu");
  app.handleEvent({clara::InputEvent::Tap, 536, 878});  // Toggle Book AI Context ON
  assert(app.store().config().autoContextualizer == true);
  app.handleEvent({clara::InputEvent::Tap, 536, 878});  // Toggle Book AI Context back OFF
  assert(app.store().config().autoContextualizer == false);
  app.handleEvent({clara::InputEvent::Tap, 950, 60});   // Close Quick Settings

  // 8b. Workspace snapshot with Ubuntu @ 130% UI scale + Advanced Settings snapshot
  app.navigateTo(clara::ScreenId::Workspace);
  app.render();
  clara::hostSaveSnapshot(*platform, "15_ubuntu_130pct_workspace", app.canvas().data());

  // Restore Noto Sans @ 120% via Quick Settings cycle
  app.handleEvent({clara::InputEvent::Tap, 900, 40});   // Open Quick Settings
  app.render();
  app.handleEvent({clara::InputEvent::Tap, 795, 680});  // UI- -> 120%
  app.handleEvent({clara::InputEvent::Tap, 280, 775});  // DejaVu Sans
  app.handleEvent({clara::InputEvent::Tap, 280, 775});  // Noto Serif
  app.handleEvent({clara::InputEvent::Tap, 280, 775});  // Noto Sans
  assert(app.store().config().uiFontScalePct == 120);
  assert(app.store().config().uiFontFamily == "Noto Sans");
  app.handleEvent({clara::InputEvent::Tap, 950, 60});   // Close Quick Settings

  app.navigateTo(clara::ScreenId::AdvancedSettings);
  app.render();
  clara::hostSaveSnapshot(*platform, "16_advanced_settings", app.canvas().data());

  // 9. Manga CBZ Reader: multi-page turns + HUD + contrast/zoom
  if (checkedCbz) {
    app.openBook(cbzId, 1);
    app.render();
    for (int p = 0; p < 4; ++p) {
      app.handleEvent({clara::InputEvent::Tap, 120, 600});  // RTL next page
      app.render();
    }
    app.handleEvent({clara::InputEvent::Tap, 536, 600});  // Show HUD
    app.render();
    clara::hostSaveSnapshot(*platform, "10_manga_cbz_hud", app.canvas().data());
  }

  // 10. Live Winsock2 FileDropServer HTTP end-to-end test!
  {
    clara::FileDropServer srv;
    assert(srv.start(booksDir, vaultDir, 18080));
    std::string getHome = sendRawHttpLocal(18080, "GET / HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n");
    assert(getHome.find("200 OK") != std::string::npos && getHome.find("Clara AIOS") != std::string::npos);

    std::string boundary = "----ClaraTestBoundary789";
    std::string mpBody = "--" + boundary + "\r\nContent-Disposition: form-data; name=\"dest\"\r\n\r\nDownloads\r\n"
                         "--" + boundary + "\r\nContent-Disposition: form-data; name=\"file\"; filename=\"wifi_dropped.txt\"\r\n"
                         "Content-Type: text/plain\r\n\r\nHello via Wi-Fi File Drop!\r\n--" + boundary + "--\r\n";
    std::string upReq = "POST /upload HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Type: multipart/form-data; boundary=" +
                        boundary + "\r\nContent-Length: " + std::to_string(mpBody.size()) + "\r\nConnection: close\r\n\r\n" + mpBody;
    std::string upResp = sendRawHttpLocal(18080, upReq);
    assert(upResp.find("200 OK") != std::string::npos && upResp.find("wifi_dropped.txt") != std::string::npos);
    assert(srv.consumeUploadsDirty());
    assert(std::filesystem::exists(booksDir + "/Downloads/wifi_dropped.txt"));

    std::string urlBody = "url=https%3A%2F%2Fexample.org%2Feink";
    std::string urlReq = "POST /send-url HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Type: application/x-www-form-urlencoded\r\nContent-Length: " +
                         std::to_string(urlBody.size()) + "\r\nConnection: close\r\n\r\n" + urlBody;
    std::string urlResp = sendRawHttpLocal(18080, urlReq);
    assert(urlResp.find("200 OK") != std::string::npos);
    assert(srv.consumeReceivedUrl() == "https://example.org/eink");

    std::string vaultResp = sendRawHttpLocal(18080, "GET /vault/anki_export.tsv HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n");
    assert(vaultResp.find("200 OK") != std::string::npos);
    srv.stop();
  }

  // 11. Wi-Fi File Drop + OPDS screen (port 8080)
  app.navigateTo(clara::ScreenId::Transfer);
  app.render();
  app.handleEvent({clara::InputEvent::Tap, 180, 730});  // Standard Ebooks OPDS
  app.waitForAsyncIdle();
  app.render();
  clara::hostSaveSnapshot(*platform, "11_wifi_file_drop", app.canvas().data());
  app.fileDrop().stop();

  // 12. Web Browser screen (async bookmark click)
  app.navigateTo(clara::ScreenId::Browser);
  app.render();
  app.handleEvent({clara::InputEvent::Tap, 260, 845});  // First bookmark
  app.waitForAsyncIdle();
  app.render();
  clara::hostSaveSnapshot(*platform, "12_web_browser", app.canvas().data());

  // 13. Library & Manga screen + bounds clamp test
  app.navigateTo(clara::ScreenId::Library);
  app.render();
  clara::hostSaveSnapshot(*platform, "13_library_manga", app.canvas().data());

  // 14. On-Screen Keyboard (with URL mode + tail scroll test)
  app.openKeyboard("Enter URL or search query", "https://en.wikipedia.org/wiki/Electronic_paper", [](const std::string&) {}, true);
  app.handleEvent({clara::InputEvent::KeyChar, 0, 0, 0, 0, 0, 0, '#'});
  app.render();
  clara::hostSaveSnapshot(*platform, "14_keyboard_overlay", app.canvas().data());
  app.handleEvent({clara::InputEvent::Tap, 950, 640});  // Cancel keyboard

  std::printf("ALL_TESTS_PASSED (books=%zu, cbz=%d, nodes=%zu, cards=%zu, notes=%zu)\n",
              app.library().books().size(), checkedCbz ? 1 : 0, app.store().graphNodes().size(),
              app.store().flashcards().size(), app.store().notes().size());

  // 14b. Kobo Wi-Fi Logic Unit Tests (moal Clara 2E + 8821cs Realtek)
  {
    // Case 1: Clara 2E moal (NXP 88W8987) enable
    {
      std::vector<std::string> trace;
      bool ifaceUp = false;
      bool mlanLoaded = false, moalLoaded = false;
      clara::WifiHal hal;
      hal.wifiModule = "moal";
      hal.iface = "mlan0";
      hal.kmodDir = "/drivers/mx6sll-ntx/wifi";
      hal.countryCode = "NL";
      hal.moalModPara = "nxp/wifi_mod_para_sd8987.conf";
      hal.hasNtxIo = true;
      hal.hasMlanKo = true;
      hal.hasSdioWifiPwr = false;
      hal.ntxWifiPower = [&](bool on) { trace.push_back(on ? "ntx:1" : "ntx:0"); return true; };
      hal.isModuleLoaded = [&](const std::string& n) {
        if (n == "mlan") return mlanLoaded;
        if (n == "moal") return moalLoaded;
        return false;
      };
      hal.insmod = [&](const std::string& path, const std::string& p1, const std::string& p2) {
        trace.push_back("insmod:" + path + (p1.empty() ? "" : "|" + p1) + (p2.empty() ? "" : "|" + p2));
        if (path.find("mlan.ko") != std::string::npos) mlanLoaded = true;
        if (path.find("moal.ko") != std::string::npos) { moalLoaded = true; ifaceUp = true; }
        return true;
      };
      hal.ifaceExists = [&](const std::string&) { return ifaceUp; };
      hal.bringIface = [&](const std::string& iface, bool up) {
        trace.push_back((up ? "ifup:" : "ifdown:") + iface);
        return true;
      };
      hal.startUserspaceNet = [&](const std::string& iface, const std::string& drv) {
        trace.push_back("startNet:" + iface + ":" + drv);
      };
      hal.sleepMs = [](int) {};

      assert(clara::executeKoboWifiEnable(hal));
      std::vector<std::string> expected = {
          "ntx:1",
          "insmod:/drivers/mx6sll-ntx/wifi/mlan.ko",
          "insmod:/drivers/mx6sll-ntx/wifi/moal.ko|mod_para=nxp/wifi_mod_para_sd8987.conf|reg_alpha2=NL",
          "ifup:mlan0",
          "startNet:mlan0:nl80211"};
      assert(trace == expected);
    }

    // Case 2: Clara 2E moal disable/unload
    {
      std::vector<std::string> trace;
      bool mlanLoaded = true, moalLoaded = true;
      clara::WifiHal hal;
      hal.wifiModule = "moal";
      hal.iface = "mlan0";
      hal.hasNtxIo = true;
      hal.isModuleLoaded = [&](const std::string& n) {
        if (n == "mlan") return mlanLoaded;
        if (n == "moal") return moalLoaded;
        return false;
      };
      hal.stopUserspaceNet = [&](const std::string& iface) { trace.push_back("stopNet:" + iface); };
      hal.ifaceExists = [&](const std::string&) { return true; };
      hal.bringIface = [&](const std::string& iface, bool up) {
        trace.push_back((up ? "ifup:" : "ifdown:") + iface);
        return true;
      };
      hal.rmmod = [&](const std::string& n) {
        trace.push_back("rmmod:" + n);
        if (n == "moal") moalLoaded = false;
        if (n == "mlan") mlanLoaded = false;
        return true;
      };
      hal.ntxWifiPower = [&](bool on) { trace.push_back(on ? "ntx:1" : "ntx:0"); return true; };
      hal.sleepMs = [](int) {};

      clara::executeKoboWifiDisable(hal, true);
      std::vector<std::string> expected = {"stopNet:mlan0", "ifdown:mlan0", "rmmod:moal", "rmmod:mlan", "ntx:0"};
      assert(trace == expected);
    }

    // Case 3: Realtek 8821cs enable
    {
      std::vector<std::string> trace;
      bool ifaceUp = false, pwrLoaded = false, rtlLoaded = false;
      clara::WifiHal hal;
      hal.wifiModule = "8821cs";
      hal.iface = "wlan0";
      hal.kmodDir = "/drivers/mx6sll-ntx/wifi";
      hal.countryCode = "US";
      hal.hasSdioWifiPwr = true;
      hal.isModuleLoaded = [&](const std::string& n) {
        if (n == "sdio_wifi_pwr") return pwrLoaded;
        if (n == "8821cs") return rtlLoaded;
        return false;
      };
      hal.insmod = [&](const std::string& path, const std::string& p1, const std::string& p2) {
        trace.push_back("insmod:" + path + (p1.empty() ? "" : "|" + p1) + (p2.empty() ? "" : "|" + p2));
        if (path.find("sdio_wifi_pwr.ko") != std::string::npos) pwrLoaded = true;
        if (path.find("8821cs.ko") != std::string::npos) { rtlLoaded = true; ifaceUp = true; }
        return true;
      };
      hal.ifaceExists = [&](const std::string&) { return ifaceUp; };
      hal.bringIface = [&](const std::string& iface, bool up) {
        trace.push_back((up ? "ifup:" : "ifdown:") + iface);
        return true;
      };
      hal.startUserspaceNet = [&](const std::string& iface, const std::string& drv) {
        trace.push_back("startNet:" + iface + ":" + drv);
      };
      hal.sleepMs = [](int) {};

      assert(clara::executeKoboWifiEnable(hal));
      std::vector<std::string> expected = {
          "insmod:/drivers/mx6sll-ntx/wifi/sdio_wifi_pwr.ko",
          "insmod:/drivers/mx6sll-ntx/wifi/8821cs.ko|rtw_country_code=US",
          "ifup:wlan0",
          "startNet:wlan0:nl80211"};
      assert(trace == expected);
    }
  }

  // 14c. OTA SHA-256, ELF Validator & Live HTTP /ota-update Tests
  {
    assert(clara::sha256Hex(reinterpret_cast<const uint8_t*>(""), 0) ==
           "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    assert(clara::sha256Hex(reinterpret_cast<const uint8_t*>("abc"), 3) ==
           "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");

    auto makeSyntheticElf = [](uint16_t machine, uint32_t pType, size_t totalBytes) {
      std::vector<uint8_t> buf(totalBytes, 0);
      buf[0] = 0x7Fu; buf[1] = 'E'; buf[2] = 'L'; buf[3] = 'F';
      buf[4] = 1; buf[5] = 1; buf[6] = 1;  // 32-bit LE
      buf[16] = 2; buf[17] = 0;            // ET_EXEC
      buf[18] = static_cast<uint8_t>(machine & 0xFFu);
      buf[19] = static_cast<uint8_t>((machine >> 8) & 0xFFu);
      buf[28] = 52;                        // e_phoff = 52
      buf[42] = 32;                        // e_phentsize = 32
      buf[44] = 1;                         // e_phnum = 1
      buf[52] = static_cast<uint8_t>(pType & 0xFFu);
      buf[53] = static_cast<uint8_t>((pType >> 8) & 0xFFu);
      return buf;
    };

    std::string elfErr;
    auto goodElf = makeSyntheticElf(40, 1, 140000);  // ARM32 static PT_LOAD
    auto dynElf = makeSyntheticElf(40, 3, 140000);   // ARM32 dynamic PT_INTERP
    auto x86Elf = makeSyntheticElf(62, 1, 140000);   // x86_64
    assert(clara::validateArmStaticElf(goodElf.data(), goodElf.size(), elfErr));
    assert(!clara::validateArmStaticElf(dynElf.data(), dynElf.size(), elfErr));
    assert(!clara::validateArmStaticElf(x86Elf.data(), x86Elf.size(), elfErr));

    std::string otaDir = dataDir + "/ota_live_test";
    std::filesystem::remove_all(otaDir);
    std::filesystem::create_directories(otaDir);
    {
      std::ofstream oldBin(otaDir + "/clara-aios", std::ios::binary);
      oldBin << "OLD_BINARY_SENTINEL";
    }

    // Build valid clara-ota.zip in memory with miniz
    auto buildZip = [](const std::vector<uint8_t>& elf, const std::string& sh) {
      mz_zip_archive zw{};
      assert(mz_zip_writer_init_heap(&zw, 0, 0));
      assert(mz_zip_writer_add_mem(&zw, "clara-aios", elf.data(), elf.size(), MZ_BEST_SPEED));
      const char* fakeFont = "OTTO_TEST_FONT_DATA";
      assert(mz_zip_writer_add_mem(&zw, "fonts/Test.ttf", fakeFont, std::strlen(fakeFont), MZ_BEST_SPEED));
      assert(mz_zip_writer_add_mem(&zw, "clara.sh", sh.data(), sh.size(), MZ_BEST_SPEED));
      void* pBuf = nullptr;
      size_t sz = 0;
      assert(mz_zip_writer_finalize_heap_archive(&zw, &pBuf, &sz));
      std::string out(static_cast<const char*>(pBuf), sz);
      mz_free(pBuf);
      mz_zip_writer_end(&zw);
      return out;
    };

    std::string crlfZip = buildZip(goodElf, "#!/bin/sh\r\necho bad\r\n");
    auto crlfRes = clara::applyOtaPayload(otaDir, reinterpret_cast<const uint8_t*>(crlfZip.data()), crlfZip.size());
    assert(!crlfRes.ok);

    std::string goodZip = buildZip(goodElf, "#!/bin/sh\necho ok\n");
    std::string goodSha = clara::sha256Hex(reinterpret_cast<const uint8_t*>(goodZip.data()), goodZip.size());

    // Live HTTP test against FileDropServer on 127.0.0.1:18080
    clara::FileDropServer otaSrv;
    assert(otaSrv.start(booksDir, vaultDir, 18080, otaDir));

    std::string stResp = sendRawHttpLocal(18080, "GET /ota-status HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n");
    assert(stResp.find("200 OK") != std::string::npos && stResp.find("\"otaReady\":true") != std::string::npos);

    std::string badShaReq = "POST /ota-update HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Type: application/octet-stream\r\n"
                            "X-Clara-Sha256: 0000000000000000000000000000000000000000000000000000000000000000\r\n"
                            "Content-Length: " + std::to_string(goodZip.size()) + "\r\nConnection: close\r\n\r\n" + goodZip;
    std::string badShaResp = sendRawHttpLocal(18080, badShaReq);
    assert(badShaResp.find("400 Bad Request") != std::string::npos);
    assert(!otaSrv.consumeOtaRestartRequested());
    {
      std::ifstream checkOld(otaDir + "/clara-aios", std::ios::binary);
      std::string content((std::istreambuf_iterator<char>(checkOld)), std::istreambuf_iterator<char>());
      assert(content == "OLD_BINARY_SENTINEL");
    }

    std::string okReq = "POST /ota-update HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Type: application/octet-stream\r\n"
                        "X-Clara-Sha256: " + goodSha + "\r\n"
                        "Content-Length: " + std::to_string(goodZip.size()) + "\r\nConnection: close\r\n\r\n" + goodZip;
    std::string okResp = sendRawHttpLocal(18080, okReq);
    assert(okResp.find("200 OK") != std::string::npos && okResp.find("\"ok\":true") != std::string::npos);
    assert(otaSrv.consumeOtaRestartRequested());
    assert(std::filesystem::exists(otaDir + "/clara-aios.bak"));
    assert(std::filesystem::exists(otaDir + "/fonts/Test.ttf"));
    assert(std::filesystem::exists(otaDir + "/clara.sh"));
    assert(std::filesystem::file_size(otaDir + "/clara-aios") == goodElf.size());
    otaSrv.stop();

    // GitHub Releases OTA helper tests
    assert(clara::compareVersions("4.3", "4.2") > 0);
    assert(clara::compareVersions("4.10", "4.3") > 0);
    assert(clara::compareVersions("v4.3-clara-2e", "4.3") == 0);
    assert(clara::compareVersions("4.2.1", "4.2") > 0);
    assert(clara::compareVersions("4.2", "4.3") < 0);

    const std::string mockReleasesJson = R"([
      {"tag_name":"v9.9-clara-2e","name":"Draft","draft":true,"prerelease":false,"assets":[{"name":"clara-ota.zip","browser_download_url":"https://example.com/draft.zip","size":123}]},
      {"tag_name":"v4.4-kindle-pw3","name":"Kindle 4.4","draft":false,"prerelease":false,"assets":[
        {"name":"clara-ota-kindle.zip","browser_download_url":"https://example.com/kindle44.zip","size":3230000},
        {"name":"SHA256SUMS-kindle-pw3.txt","browser_download_url":"https://example.com/sha-kindle.txt","size":160}
      ]},
      {"tag_name":"v4.2-clara-2e","name":"Clara 4.2","draft":false,"prerelease":false,"assets":[
        {"name":"clara-ota.zip","browser_download_url":"https://example.com/clara42.zip","size":3200000},
        {"name":"SHA256SUMS-clara-2e.txt","browser_download_url":"https://example.com/sha-clara42.txt","size":150}
      ]},
      {"tag_name":"v4.3-clara-2e","name":"Clara 4.3","draft":false,"prerelease":false,"assets":[
        {"name":"clara-ota.zip","browser_download_url":"https://example.com/clara43.zip","size":3255000},
        {"name":"SHA256SUMS-clara-2e.txt","browser_download_url":"https://example.com/sha-clara43.txt","size":158}
      ]}
    ])";
    auto koboRel = clara::parseGithubReleasesJson(
        mockReleasesJson, "-clara-2e", "clara-ota.zip", "clara-aios", "SHA256SUMS-clara-2e.txt");
    assert(koboRel.found && koboRel.tag == "v4.3-clara-2e" && koboRel.version == "4.3");
    assert(koboRel.assetName == "clara-ota.zip");
    assert(koboRel.downloadUrl == "https://example.com/clara43.zip");
    assert(koboRel.sha256Url == "https://example.com/sha-clara43.txt");

    auto kindleRel = clara::parseGithubReleasesJson(
        mockReleasesJson, "-kindle-pw3", "clara-ota-kindle.zip", "clara-aios-kindle", "SHA256SUMS-kindle-pw3.txt");
    assert(kindleRel.found && kindleRel.tag == "v4.4-kindle-pw3" && kindleRel.version == "4.4");
    assert(kindleRel.assetName == "clara-ota-kindle.zip");
    assert(kindleRel.downloadUrl == "https://example.com/kindle44.zip");
    assert(kindleRel.sha256Url == "https://example.com/sha-kindle.txt");

    const std::string mockSha =
        "ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789  clara-ota.zip\n"
        "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef *clara-aios\n";
    assert(clara::extractSha256ForAsset(mockSha, "clara-ota.zip") ==
           "abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789");
    assert(clara::extractSha256ForAsset(mockSha, "clara-aios") ==
           "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");
    assert(clara::extractSha256ForAsset(mockSha, "missing.zip").empty());

    std::printf("WIFI_AND_OTA_TESTS_PASSED\n");
  }

  // 15. Kobo Sleep State-Machine Unit Tests (Case A/B/C/D)
  {
    auto makeRecordedHal = [](std::vector<std::string>& trace, int failCount, int failErr) {
      auto attemptPtr = std::make_shared<int>(0);
      clara::SleepHal hal;
      hal.hasStateExtended = true;
      hal.waitEpdcIdle = [&]() { trace.push_back("waitEpdc"); };
      hal.setFrontlightOff = [&]() { trace.push_back("lightOff"); };
      hal.teardownWifi = [&]() { trace.push_back("teardownWifi"); };
      hal.syncFs = [&]() { trace.push_back("sync"); };
      hal.sleepMs = [](int) {};
      hal.drainInputs = [&]() { trace.push_back("drain"); };
      hal.writeStateExtended = [&](bool en) { trace.push_back(en ? "ext:1" : "ext:0"); };
      hal.writePowerStateMem = [&, attemptPtr, failCount, failErr]() -> int {
        trace.push_back("mem");
        if ((*attemptPtr)++ < failCount) return failErr;
        return 0;
      };
      hal.pollUntilWake = [&]() { trace.push_back("poll"); };
      hal.reopenInputs = [&]() { trace.push_back("reopen"); };
      hal.restoreFrontlight = [&]() { trace.push_back("lightOn"); };
      hal.restoreWifiAsync = [&]() { trace.push_back("restoreWifi"); };
      return hal;
    };

    // Case A: Battery + Wi-Fi ON -> exact ordering & single mem write
    {
      std::vector<std::string> trace;
      auto hal = makeRecordedHal(trace, 0, 0);
      hal.usbConnected = false;
      hal.wifiWasConnected = true;
      hal.frontlightWasOn = true;
      auto r = clara::executeKoboSleepSequence(hal);
      assert(r.suspendedToRam && r.memAttempts == 1 && !r.fellBackToPoll);
      std::vector<std::string> expected = {
          "waitEpdc", "lightOff", "teardownWifi", "sync", "drain",
          "ext:1", "sync", "mem", "ext:0", "reopen", "drain", "lightOn", "restoreWifi"};
      assert(trace == expected);
    }

    // Case B: Transient EBUSY x2 then success on 3rd attempt
    {
      std::vector<std::string> trace;
      auto hal = makeRecordedHal(trace, 2, EBUSY);
      hal.frontlightWasOn = true;
      auto r = clara::executeKoboSleepSequence(hal);
      assert(r.suspendedToRam && r.memAttempts == 3 && r.lastErrno == 0 && !r.fellBackToPoll);
      assert(std::count(trace.begin(), trace.end(), "ext:0") == 1);
    }

    // Case C: Persistent EPERM -> fallback to poll, state-extended ALWAYS restored to 0
    {
      std::vector<std::string> trace;
      auto hal = makeRecordedHal(trace, 5, EPERM);
      hal.frontlightWasOn = true;
      auto r = clara::executeKoboSleepSequence(hal);
      assert(!r.suspendedToRam && r.memAttempts == 1 && r.lastErrno == EPERM && r.fellBackToPoll);
      assert(std::count(trace.begin(), trace.end(), "ext:0") == 1);
      assert(std::count(trace.begin(), trace.end(), "poll") == 1);
      assert(std::count(trace.begin(), trace.end(), "lightOn") == 1);
    }

    // Case D: USB connected -> skips /sys/power/state and state-extended, uses safe poll fallback
    {
      std::vector<std::string> trace;
      auto hal = makeRecordedHal(trace, 0, 0);
      hal.usbConnected = true;
      hal.wifiWasConnected = true;
      hal.frontlightWasOn = true;
      auto r = clara::executeKoboSleepSequence(hal);
      assert(!r.suspendedToRam && r.memAttempts == 0 && r.fellBackToPoll);
      assert(std::count(trace.begin(), trace.end(), "mem") == 0);
      assert(std::count(trace.begin(), trace.end(), "ext:1") == 0);
      assert(std::count(trace.begin(), trace.end(), "teardownWifi") == 1);
      assert(std::count(trace.begin(), trace.end(), "poll") == 1);
      assert(std::count(trace.begin(), trace.end(), "restoreWifi") == 1);
    }
  }

  // 16. End-to-End App Sleep/Wake Lifecycle Tests (Quick Settings, PowerShort, Adv Settings)
  {
    app.openBook("master-emissary", 1);
    app.navigateTo(clara::ScreenId::Transfer);  // starts FileDropServer on :8080
    app.render();
    assert(app.fileDrop().isRunning());

    bool checkedDuringSleep = false;
    clara::hostSetOnEnterSleep(*platform, [&]() {
      checkedDuringSleep = true;
      assert(!app.fileDrop().isRunning());
      clara::hostSaveSnapshot(*platform, "17_sleep_screen", app.canvas().data());
    });

    app.handleEvent({clara::InputEvent::Tap, 900, 40});   // Open Quick Settings
    app.render();
    app.handleEvent({clara::InputEvent::Tap, 536, 478});  // Tap Sleep Device
    assert(checkedDuringSleep);
    assert(clara::hostGetSleepCount(*platform) == 1);
    assert(app.fileDrop().isRunning());
    app.fileDrop().stop();

    clara::hostSetOnEnterSleep(*platform, nullptr);

    // Hardware PowerShort from Reader
    app.navigateTo(clara::ScreenId::Reader);
    app.render();
    app.handleEvent({clara::InputEvent::PowerShort});
    assert(clara::hostGetSleepCount(*platform) == 2);

    // Advanced Settings -> Hardware & AI -> verify System Update card & tap Suspend / Sleep Device
    app.navigateTo(clara::ScreenId::AdvancedSettings);
    app.render();
    app.handleEvent({clara::InputEvent::Tap, 780, 134});   // Hardware & AI tab
    app.render();
    assert(app.hits().hitTest(906, 520) == "adv:ota_github");
    assert(app.hits().hitTest(906, 1072) == "adv:sleep");
    clara::hostSaveSnapshot(*platform, "16b_advanced_hw_ota", app.canvas().data());
    app.handleEvent({clara::InputEvent::Tap, 906, 1072});  // Suspend / Sleep Device
    assert(clara::hostGetSleepCount(*platform) == 3);

    // Sleep timer: Quick Settings button cycles 10 -> 15 -> ... -> Never -> 2 and persists
    app.navigateTo(clara::ScreenId::Reader);
    app.render();
    assert(app.store().config().sleepTimeoutMin == 10);
    openQuickSettings();
    assert(app.hits().hitTest(536, 980) == "qs:sleep_timer");
    clara::hostSaveSnapshot(*platform, "17b_quick_settings_sleep_timer", app.canvas().data());
    app.handleEvent({clara::InputEvent::Tap, 536, 980});
    assert(app.store().config().sleepTimeoutMin == 15);
    for (int i = 0; i < 3; ++i) app.handleEvent({clara::InputEvent::Tap, 536, 980});  // 30, 60, Never
    assert(app.store().config().sleepTimeoutMin == 0);
    app.handleEvent({clara::InputEvent::Tap, 536, 980});
    assert(app.store().config().sleepTimeoutMin == 2);
    app.handleEvent({clara::InputEvent::Tap, 950, 60});  // Close Quick Settings
    app.render();

    // Auto-sleep fires only after the idle timeout; any input restarts the countdown
    clara::hostAdvanceClock(*platform, 119 * 1000);
    app.tick();
    assert(clara::hostGetSleepCount(*platform) == 3);
    app.handleEvent({clara::InputEvent::KeyBackspace});  // any input counts as activity
    clara::hostAdvanceClock(*platform, 119 * 1000);
    app.tick();
    assert(clara::hostGetSleepCount(*platform) == 3);
    clara::hostAdvanceClock(*platform, 2 * 1000);
    app.tick();
    assert(clara::hostGetSleepCount(*platform) == 4);
    // Waking restarts the countdown, so it doesn't immediately sleep again
    app.tick();
    assert(clara::hostGetSleepCount(*platform) == 4);

    // "Never" disables auto-sleep
    app.store().config().sleepTimeoutMin = 0;
    clara::hostAdvanceClock(*platform, 3 * 60 * 60 * 1000);
    app.tick();
    assert(clara::hostGetSleepCount(*platform) == 4);
    app.store().config().sleepTimeoutMin = 10;
    app.store().saveConfig();
    std::printf("SLEEP_TESTS_PASSED\n");
  }

  // Time menu: zone rules, zone picker, manual stepping and internet sync
  {
    using clara::ClockField;
    const int64_t winter = 1797883680;  // 2026-12-21 20:08:00 UTC
    const int64_t summer = 1782072480;  // 2026-06-21 20:08:00 UTC
    clara::applyTimeZone("Europe/Amsterdam");
    assert(clara::formatClockTime(winter) == "9:08 PM");
    assert(clara::formatClockTime(summer) == "10:08 PM");
    assert(clara::currentOffsetLabel(summer) == "UTC+2");
    assert(clara::formatClockDate(winter) == "Mon, Dec 21 2026");
    assert(clara::standardOffsetLabel(*clara::findTimeZone("America/St_Johns")) == "UTC-3:30");
    assert(clara::standardOffsetLabel(*clara::findTimeZone("Asia/Kathmandu")) == "UTC+5:45");
    assert(clara::formatClockTime(clara::stepClockField(winter, ClockField::Hour, 1)) == "10:08 PM");
    assert(clara::stepClockField(winter + 25, ClockField::Minute, -1) == winter - 60);
    int64_t t = winter + 10 * 86400;  // Dec 31
    assert(clara::formatClockDate(clara::stepClockField(t, ClockField::Day, 1)) == "Tue, Dec 01 2026");
    t = clara::stepClockField(t, ClockField::Month, -1);
    assert(clara::formatClockDate(t) == "Mon, Nov 30 2026");  // Nov has no 31st
    // Crossing into winter/summer time keeps the wall clock time
    assert(clara::formatClockTime(clara::stepClockField(t, ClockField::Month, -4)) == "9:08 PM");
    assert(clara::formatClockDate(clara::stepClockField(0, ClockField::Year, 1)) == "Mon, Jan 01 2024");

    const uint8_t nonce[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    uint8_t pkt[48] = {0x24, 2};
    std::memcpy(pkt + 24, nonce, 8);
    const uint32_t ntp = static_cast<uint32_t>(winter + 2208988800LL);
    for (int i = 0; i < 4; ++i) pkt[40 + i] = static_cast<uint8_t>(ntp >> (24 - 8 * i));
    int64_t got = 0;
    assert(clara::parseSntpReply(pkt, 48, nonce, got) && got == winter);
    assert(!clara::parseSntpReply(pkt, 47, nonce, got));
    pkt[24] ^= 1;  // reply to someone else's request
    assert(!clara::parseSntpReply(pkt, 48, nonce, got));
    clara::applyTimeZone("");

    auto tap = [&](const std::string& id) {
      app.render();
      for (int y = 2; y < clara::Canvas::HEIGHT; y += 4) {
        for (int x = 2; x < clara::Canvas::WIDTH; x += 4) {
          if (app.hits().hitTest(x, y) != id) continue;
          app.handleEvent({clara::InputEvent::Tap, x, y});
          return true;
        }
      }
      return false;
    };
    app.showToast("");
    app.navigateTo(clara::ScreenId::AdvancedSettings);
    assert(tap("adv:tab:0"));
    app.render();
    clara::hostSaveSnapshot(*platform, "22_advanced_display_time", app.canvas().data());
    assert(tap("adv:time") && tap("time:close"));
    assert(tap("__quick_settings"));
    app.render();
    clara::hostSaveSnapshot(*platform, "22b_quick_settings_time", app.canvas().data());
    assert(tap("qs:time") && tap("time:zone"));
    assert(tap("tz:next"));
    app.render();
    clara::hostSaveSnapshot(*platform, "24_time_zone_picker_2", app.canvas().data());
    assert(tap("tz:prev"));
    assert(tap("tz:set:Europe/Amsterdam"));
    assert(app.store().config().timeZone == "Europe/Amsterdam");
    {
      clara::DataStore reloaded;
      reloaded.init(dataDir, booksDir, vaultDir);
      assert(reloaded.config().timeZone == "Europe/Amsterdam");
    }
    assert(clara::formatClockTime(platform->currentTime()) == "9:08 PM");
    app.render();
    clara::hostSaveSnapshot(*platform, "23_time_settings", app.canvas().data());
    assert(tap("time:zone"));
    app.render();
    clara::hostSaveSnapshot(*platform, "24_time_zone_picker", app.canvas().data());
    assert(tap("tz:back"));
    assert(tap("time:step:hour:+") && tap("time:step:minute:-"));
    assert(clara::formatClockTime(platform->currentTime()) == "10:07 PM");
    assert(tap("time:step:year:+"));
    assert(clara::formatClockDate(platform->currentTime()) == "Tue, Dec 21 2027");
    assert(tap("time:sync"));
    app.waitForAsyncIdle();
    assert(platform->currentTime() == winter);
    assert(tap("time:zone") && tap("tz:set:") && app.store().config().timeZone.empty());
    assert(tap("time:close"));
    app.showToast("");
    std::printf("TIME_SETTINGS_TESTS_PASSED\n");
  }

  // 17. Delete individual items & Clear Generated Data persistence check
  size_t notesBefore = app.store().notes().size();
  assert(notesBefore > 0 && app.store().deleteNote(app.store().notes().front().id));
  assert(app.store().notes().size() == notesBefore - 1);

  size_t trBefore = app.store().transcripts().size();
  assert(trBefore > 0 && app.store().deleteTranscript(0));
  assert(app.store().transcripts().size() == trBefore - 1);

  size_t nodesBefore = app.store().graphNodes().size();
  assert(nodesBefore > 0 && app.store().deleteGraphNode(0));
  assert(app.store().graphNodes().size() == nodesBefore - 1);

  size_t cardsBefore = app.store().flashcards().size();
  assert(cardsBefore > 0 && app.store().deleteFlashcard(0));
  assert(app.store().flashcards().size() == cardsBefore - 1);

  assert(app.store().clearGeneratedData() > 0);
  {
    clara::DataStore verifyCleared;
    verifyCleared.init(dataDir, booksDir, vaultDir);
    assert(verifyCleared.notes().empty());
    assert(verifyCleared.transcripts().empty());
    assert(verifyCleared.graphNodes().empty());
    assert(verifyCleared.flashcards().empty());
    assert(verifyCleared.history().empty());
    assert(verifyCleared.config().hideSampleBook == true);
  }
  app.library().setIncludeSampleBook(false);
  app.library().rescan();

  // Render empty states without crashing
  app.navigateTo(clara::ScreenId::Notebook);
  app.render();
  app.navigateTo(clara::ScreenId::AudioPods);
  app.render();
  app.navigateTo(clara::ScreenId::KnowledgeGraph);
  app.render();
  app.navigateTo(clara::ScreenId::Flashcards);
  app.render();
  std::printf("CLEAR_AND_DELETE_TESTS_PASSED\n");

  // 16. Vibe Studio & Lua 5.4 Sandbox + SkyWatch Flight Radar + :8080/studio tests
  {
    auto apps = clara::VibeRuntime::listApps(dataDir);
    bool foundRadar = false;
    for (const auto& a : apps) {
      if (a.id == "flight-radar") foundRadar = true;
    }
    assert(foundRadar);

    // Sandbox security: io, os.execute, dofile, loadfile must be nil
    clara::VibeRuntime sb;
    assert(sb.loadApp(dataDir, "flight-radar"));
    std::string evalErr;
    assert(sb.runEval("assert(io == nil, 'io leaked'); assert(os.execute == nil, 'os.execute leaked'); assert(dofile == nil, 'dofile leaked'); assert(loadfile == nil, 'loadfile leaked');", evalErr));

    // Watchdog timeout: infinite loop must abort cleanly with error
    bool loopOk = sb.runEval("while true do local x = 1 end", evalErr);
    assert(!loopOk && evalErr.find("limit") != std::string::npos);

    // Verify SDK helpers: haversine_km, json_decode, json_encode, url_encode
    assert(sb.runEval(
        "local d, b = clara.haversine_km(52.3676, 4.9041, 52.3105, 4.7683);"
        "assert(d > 10 and d < 13, 'bad dist: ' .. tostring(d));"
        "assert(b > 220 and b < 250, 'bad bearing: ' .. tostring(b));"
        "local t = clara.json_decode('{\"aircraft\":[{\"call\":\"KLM1\",\"alt\":8200}]}');"
        "assert(t and t.aircraft[1].call == 'KLM1' and t.aircraft[1].alt == 8200);"
        "local js = clara.json_encode({ok=true, n=42});"
        "assert(js:find('42') and js:find('true'));"
        "assert(clara.url_encode('Dam Square NL') == 'Dam%20Square%20NL');",
        evalErr));

    // Render Vibe Studio, Setup, and SkyWatch Flight Radar (demo + selected inspector)
    app.showToast("");
    app.navigateTo(clara::ScreenId::VibeStudio);
    app.render();
    clara::hostSaveSnapshot(*platform, "18_vibe_studio", app.canvas().data());

    app.openVibeSetup("flight-radar");
    app.render();
    clara::hostSaveSnapshot(*platform, "19_vibe_app_setup", app.canvas().data());

    app.openVibeApp("flight-radar", true);
    app.render();
    assert(app.vibeRuntime().lastError().empty());
    clara::hostSaveSnapshot(*platform, "20_vibe_flight_radar", app.canvas().data());

    // Tap closest overhead hero card to inspect flight detail view
    app.handleEvent({clara::InputEvent::Tap, 780, 155});
    app.render();
    assert(app.vibeRuntime().lastError().empty());
    clara::hostSaveSnapshot(*platform, "21_vibe_flight_detail", app.canvas().data());

    // Verify dryRunScript validates a weather-style Lua snippet cleanly
    {
      clara::VibeAppManifest wm;
      wm.id = "weather-dryrun-test";
      wm.name = "Local Weather";
      clara::Canvas scratch;
      std::string dryErr;
      const std::string weatherLua =
          "local temps = {11,12,14,16,15,13}\n"
          "function init() end\n"
          "function render()\n"
          "  clara.clear(clara.WHITE)\n"
          "  clara.kpi(32, 110, 400, 112, 'TEMP', '14 C', 'Partly Cloudy', true)\n"
          "  clara.arrow(620, 166, 36, 225, clara.BLACK, 3)\n"
          "  clara.sparkline(32, 260, 960, 180, temps, clara.BLACK)\n"
          "end\n";
      assert(clara::VibeRuntime::dryRunScript(weatherLua, wm, {}, scratch,
                                              const_cast<clara::FontEngine&>(app.fonts()), dryErr));
    }

    // Companion Web UI (/studio & POST /studio/config)
    clara::FileDropServer studioSrv;
    assert(studioSrv.start(booksDir, vaultDir, 18082, "", dataDir));
    std::string studioGet = sendRawHttpLocal(18082, "GET /studio HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n");
    assert(studioGet.find("200 OK") != std::string::npos &&
           studioGet.find("Clara Vibe Studio") != std::string::npos &&
           studioGet.find("SkyWatch Radar") != std::string::npos);

    std::string formBody = "app_id=flight-radar&f_home_address=Amsterdam%2C+NL&f_radius_km=60&f_units=metric&f_adsb_api_key=demo-sec-123";
    std::string postCfg = "POST /studio/config HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Type: application/x-www-form-urlencoded\r\nContent-Length: " +
                          std::to_string(formBody.size()) + "\r\nConnection: close\r\n\r\n" + formBody;
    std::string cfgResp = sendRawHttpLocal(18082, postCfg);
    assert(cfgResp.find("200 OK") != std::string::npos);
    clara::VibeWebAction va;
    assert(studioSrv.consumeVibeAction(va) && va.type == "config_updated" && va.appId == "flight-radar");
    auto savedCfg = clara::VibeRuntime::loadConfig(dataDir, "flight-radar");
    auto savedSec = clara::VibeRuntime::loadSecrets(dataDir, "flight-radar");
    assert(savedCfg["home_address"] == "Amsterdam, NL");
    assert(savedCfg["radius_km"] == "60");
    assert(savedCfg["units"] == "metric");
    assert(savedSec["adsb_api_key"] == "demo-sec-123");
    studioSrv.stop();

    std::printf("VIBE_STUDIO_TESTS_PASSED\n");
  }

  // 18. Customizable bottom bar
  {
    auto find = [&](const std::string& id, int& fx, int& fy) {
      app.render();
      for (fy = 2; fy < clara::Canvas::HEIGHT; fy += 4) {
        for (fx = 2; fx < clara::Canvas::WIDTH; fx += 4) {
          if (app.hits().hitTest(fx, fy) == id) return true;
        }
      }
      return false;
    };
    auto send = [&](clara::InputEvent::Type type, const std::string& id) {
      int x = 0, y = 0;
      if (!find(id, x, y)) return false;
      app.handleEvent({type, x, y});
      return true;
    };
    auto tap = [&](const std::string& id) { return send(clara::InputEvent::Tap, id); };
    auto visible = [&](const std::string& id) { int x, y; return find(id, x, y); };
    auto snap = [&](const char* name) {
      app.showToast("");
      app.render();
      clara::hostSaveSnapshot(*platform, name, app.canvas().data());
    };
    const auto& slots = app.store().config().dockSlots;
    assert(slots == clara::defaultDockSlots() && slots[2] == "apps");

    // Eight more apps, so both the app list and the editor need a second page.
    for (int i = 1; i <= 8; ++i) {
      const std::string dir = clara::VibeRuntime::appDir(dataDir, "dock-test-" + std::to_string(i));
      std::filesystem::create_directories(dir);
      std::ofstream(dir + "/manifest.json")
          << "{\"id\":\"dock-test-" << i << "\",\"name\":\"" << (i == 1 ? "Weather" : "Test App " + std::to_string(i))
          << "\",\"subtitle\":\"Bottom bar test\"}";
      std::ofstream(dir + "/app.lua") << "function render() clara.clear(clara.WHITE) end\n";
    }

    // The default Apps button lists every app, across pages.
    app.navigateTo(clara::ScreenId::Workspace);
    snap("39_bottom_bar_default");
    assert(tap("dock:slot:2"));
    assert(visible("vibe:new") && visible("vibe:open:flight-radar"));
    snap("40_apps_page_1");
    assert(!visible("vibe:open:dock-test-1"));
    assert(tap("vibe:next_page") && tap("vibe:next_page"));
    assert(visible("vibe:open:dock-test-1"));
    snap("41_apps_page_3");

    // Holding a button edits that button; elsewhere a hold still opens the palette.
    assert(send(clara::InputEvent::LongPress, "dock:slot:0"));
    assert(visible("dockedit:set:knowledge") && !visible("dockedit:set:app:dock-test-1"));
    snap("42_bottom_bar_editor");
    assert(tap("dockedit:next") && tap("dockedit:set:app:dock-test-1"));
    assert(slots[0] == "app:dock-test-1");
    snap("43_bottom_bar_editor_apps");

    // Picking a shortcut that is already in the bar swaps the two buttons.
    assert(tap("dock:slot:1") && tap("dockedit:prev") && tap("dockedit:set:controls"));
    assert(slots[1] == "controls" && slots[4] == "copilot");
    assert(tap("dockedit:close"));
    {
      clara::DataStore reloaded;
      reloaded.init(dataDir, booksDir, vaultDir);
      assert(reloaded.config().dockSlots == slots);
    }
    app.navigateTo(clara::ScreenId::Library);
    snap("44_bottom_bar_custom");

    // An app shortcut opens the app; once deleted, its button asks for a new choice.
    assert(tap("dock:slot:0") && visible("vibe:refine"));
    assert(app.vibeRuntime().manifest().id == "dock-test-1");
    for (int i = 1; i <= 8; ++i) clara::VibeRuntime::deleteApp(dataDir, "dock-test-" + std::to_string(i));
    app.navigateTo(clara::ScreenId::VibeStudio);
    assert(tap("dock:slot:0") && visible("dockedit:reset"));
    snap("45_bottom_bar_deleted_app");

    // Every built-in shortcut opens from the bar without crashing.
    for (const char* id : {"apps", "library", "reader", "copilot", "workspace", "controls", "knowledge", "notebook",
                           "flashcards", "browser", "transfer", "audio", "files", "advanced", "logs"}) {
      app.navigateTo(clara::ScreenId::Workspace);
      assert(send(clara::InputEvent::LongPress, "dock:slot:0"));
      assert(tap(std::string("dockedit:set:") + id) && slots[0] == id);
      assert(tap("dockedit:close") && tap("dock:slot:0"));
      app.render();
    }

    // Quick Settings and Advanced Settings also lead to the editor.
    app.navigateTo(clara::ScreenId::AdvancedSettings);
    assert(tap("adv:tab:0"));
    snap("46_advanced_bottom_bar");
    assert(tap("adv:dock") && tap("dockedit:close"));
    assert(tap("__quick_settings"));
    snap("47_quick_settings_bottom_bar");
    assert(tap("qs:dock") && tap("dockedit:reset") && tap("dockedit:close"));
    assert(slots == clara::defaultDockSlots());

    // Settings saved before the bar was customizable, or damaged, fall back to the default.
    for (const char* json : {"{}", "{\"dockSlots\":\"x\"}", "{\"dockSlots\":[1,null]}"}) {
      const std::string dir = dataDir + "/dock_cfg";
      std::filesystem::create_directories(dir);
      std::ofstream(dir + "/config.json") << json;
      clara::DataStore old;
      old.init(dir, booksDir, vaultDir);
      assert(old.config().dockSlots == clara::defaultDockSlots());
      std::filesystem::remove_all(dir);
    }
    std::printf("BOTTOM_BAR_TESTS_PASSED\n");
  }

  return 0;
}

#elif defined(CLARA_WIN32_EMULATOR)
#include <filesystem>

namespace clara {
std::unique_ptr<Platform> createWin32EmulatorPlatform(const std::string& fontsDir,
                                                    const std::string& dataDir,
                                                    const std::string& booksDir,
                                                    const std::string& vaultDir,
                                                    const std::string& shotsDir);
}  // namespace clara

int main(int argc, char** argv) {
  std::string root = (argc > 1) ? argv[1] : ".";
  std::string fontsDir = root + "/assets/fonts";
  std::string dataDir = root + "/emu_data";
  std::string booksDir = (argc > 2) ? argv[2] : (root + "/preview_books");
  std::string vaultDir = root + "/emu_vault";
  std::string shotsDir = root + "/emulator_shots";

  std::filesystem::create_directories(dataDir);
  std::filesystem::create_directories(booksDir);
  // Reuse user's Kobo Gemini API key if not present yet in emu_data
  if (!std::filesystem::exists(dataDir + "/gemini_api_key.txt") &&
      std::filesystem::exists("D:/.clara/gemini_api_key.txt")) {
    std::error_code ec;
    std::filesystem::copy_file("D:/.clara/gemini_api_key.txt", dataDir + "/gemini_api_key.txt", ec);
  }

  auto platform = clara::createWin32EmulatorPlatform(fontsDir, dataDir, booksDir, vaultDir, shotsDir);
  clara::App app(*platform);
  if (!app.init()) {
    std::fprintf(stderr, "Failed to initialize Clara AIOS PC Emulator\n");
    return 1;
  }

  while (!app.shouldExit()) {
    clara::InputEvent ev = platform->pollEvent(25);
    if (ev.type != clara::InputEvent::None) {
      app.handleEvent(ev);
    }
    app.tick();
  }
  platform->shutdown();
  return 0;
}

#elif defined(CLARA_KINDLE)

namespace clara {
std::unique_ptr<Platform> createKindlePlatform();
}

namespace {
clara::App* gApp = nullptr;
void handleSignal(int /*sig*/) {
  if (gApp) gApp->requestExit();
}
}  // namespace

int main() {
  std::setvbuf(stderr, nullptr, _IOLBF, 0);
  std::setvbuf(stdout, nullptr, _IOLBF, 0);
  std::signal(SIGTERM, handleSignal);
  std::signal(SIGINT, handleSignal);
  std::signal(SIGPIPE, SIG_IGN);
  // Also keeps the version marker in the binary, which release.py checks before publishing.
  std::fprintf(stderr, "[CLARA] %s\n", clara::kClaraVersionMarker);

  auto platform = clara::createKindlePlatform();
  clara::App app(*platform);
  gApp = &app;
  if (!app.init()) {
    std::fprintf(stderr, "[CLARA] Failed to initialize Clara AIOS\n");
    return 1;
  }

  while (!app.shouldExit()) {
    clara::InputEvent ev = platform->pollEvent(40);
    if (ev.type != clara::InputEvent::None) {
      app.handleEvent(ev);
    }
    app.tick();
  }

  gApp = nullptr;
  platform->shutdown();
  return app.shouldRestart() ? 42 : 0;
}

#else

namespace clara {
std::unique_ptr<Platform> createKoboPlatform();
}

namespace {
clara::App* gApp = nullptr;
void handleSignal(int /*sig*/) {
  if (gApp) gApp->requestExit();
}
}  // namespace

int main() {
  std::setvbuf(stderr, nullptr, _IOLBF, 0);
  std::setvbuf(stdout, nullptr, _IOLBF, 0);
  std::signal(SIGTERM, handleSignal);
  std::signal(SIGINT, handleSignal);
  std::signal(SIGPIPE, SIG_IGN);
  // Also keeps the version marker in the binary, which release.py checks before publishing.
  std::fprintf(stderr, "[CLARA] %s\n", clara::kClaraVersionMarker);

  auto platform = clara::createKoboPlatform();
  clara::App app(*platform);
  gApp = &app;
  if (!app.init()) {
    std::fprintf(stderr, "[CLARA] Failed to initialize Clara AIOS\n");
    return 1;
  }

  while (!app.shouldExit()) {
    clara::InputEvent ev = platform->pollEvent(40);
    if (ev.type != clara::InputEvent::None) {
      app.handleEvent(ev);
    }
    app.tick();
  }

  gApp = nullptr;
  platform->shutdown();
  return app.shouldRestart() ? 42 : 0;
}
#endif
