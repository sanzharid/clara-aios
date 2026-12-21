#pragma once

#include "core/AiEngine.h"
#include "core/BookLibrary.h"
#include "core/BookSearch.h"
#include "core/DataStore.h"
#include "gfx/Canvas.h"
#include "gfx/FontEngine.h"
#include "gfx/PageLayout.h"
#include "net/FileDropServer.h"
#include "net/OpdsClient.h"
#include "net/OtaUpdater.h"
#include "net/WebBrowser.h"
#include "platform/Platform.h"
#include "ui/UiChrome.h"
#include "vibe/VibeRuntime.h"

#include <atomic>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace clara {

class App {
 public:
  explicit App(Platform& platform);
  ~App();

  bool init();
  void render(RefreshHint hint = RefreshHint::GrayPartial);
  void handleEvent(const InputEvent& ev);
  void tick();
  bool shouldExit() const { return exitRequested_; }
  bool shouldRestart() const { return restartRequested_; }
  void requestExit() { exitRequested_ = true; }

  // Waits until any active background async job completes and runs its UI finish callback.
  void waitForAsyncIdle();
  bool isAsyncBusy() const { return asyncBusy_.load(); }

  const Canvas& canvas() const { return canvas_; }
  const FontEngine& fonts() const { return fonts_; }
  const UiRegistry& hits() const { return hits_; }
  DataStore& store() { return store_; }
  BookLibrary& library() { return library_; }
  AiEngine& ai() { return ai_; }
  WebBrowser& browser() { return browser_; }
  FileDropServer& fileDrop() { return fileDrop_; }
  VibeRuntime& vibeRuntime() { return vibeRuntime_; }

  void navigateTo(ScreenId scr);
  void openBook(const std::string& bookId, int chapterIdx = -1);
  void openNote(const std::string& noteId);
  void openVibeApp(const std::string& appId, bool allowPreviewSkip = false);
  void openVibeSetup(const std::string& appId);
  void openKeyboard(const std::string& title, const std::string& initial,
                    std::function<void(const std::string&)> onSubmit,
                    bool urlMode = false);
  void showToast(const std::string& msg);
  std::string currentReadingPassage();

 private:
  Platform& platform_;
  Canvas canvas_;
  FontEngine fonts_;
  DataStore store_;
  BookLibrary library_;
  AiEngine ai_;
  FileDropServer fileDrop_;
  WebBrowser browser_;
  VibeRuntime vibeRuntime_;
  UiRegistry hits_;

  ScreenId screen_ = ScreenId::Workspace;
  std::vector<ScreenId> navStack_;
  OverlayId overlay_ = OverlayId::None;
  bool sleeping_ = false;
  uint64_t lastActivityMs_ = 0;  // last user input, drives the auto-sleep timer
  bool exitRequested_ = false;
  bool restartRequested_ = false;
  bool needsRedraw_ = true;
  RefreshHint pendingHint_ = RefreshHint::FullFlash;

  // Background AsyncJob runner (prevents blocking UI on Gemini/Browser/OPDS curl calls)
  std::atomic<bool> asyncBusy_{false};
  std::atomic<bool> asyncDone_{false};
  std::string asyncStatus_;
  std::thread asyncThread_;
  std::mutex asyncMutex_;
  std::function<void()> asyncFinishFn_;
  void runAsync(const std::string& statusLabel,
                std::function<void()> workFn,
                std::function<void()> finishOnUiFn);

  // Live status bar (clock, battery, Wi-Fi): re-checked once a minute and
  // redrawn with a small partial refresh only when what it shows changed.
  std::string statusSig_;
  int64_t lastStatusMinute_ = -1;
  uint64_t lastStatusCheckMs_ = 0;
  void refreshStatusBarIfChanged();

  // Bottom bar editor
  int dockEditSlot_ = 0;
  int dockEditPage_ = 0;

  // Time menu
  int timeZonePage_ = 0;

  // Toast
  std::string toastMsg_;
  uint64_t toastUntilMs_ = 0;

  // Workspace page (0 = Core 8 tiles, 1 = Tools 4 tiles)
  int wsPage_ = 0;

  // Reader & Manga state
  std::string activeBookId_ = "master-emissary";
  int splitMode_ = 0;  // 0 = Focus, 1 = 52/48 Split, 2 = Expanded AI
  SynthesisResult activeSynthesis_;
  bool hasSynthesis_ = false;
  bool deepenedSynthesis_ = false;
  std::vector<ReaderPage> readerPages_;  // the current chapter, laid out
  std::string readerPagesKey_;           // book, chapter and settings they were made for

  enum class ReaderPanel { None, Menu, Text, List, Selection };
  ReaderPanel readerPanel_ = ReaderPanel::None;
  enum class ReaderList { Contents, Bookmarks, Highlights, Results };
  ReaderList readerList_ = ReaderList::Contents;
  int contentsPage_ = 0;
  float scrubPct_ = -1.0f;        // progress slider position while a finger drags it
  int readerReturnChapter_ = -1;  // place before the last jump, -1 for none
  uint32_t readerReturnOffset_ = 0;
  bool readerHintShown_ = false;
  uint64_t readerPageSinceMs_ = 0;  // when the page that is showing was opened

  // Text the reader picked with a long press, as offsets into the current chapter
  struct ReaderSelection {
    uint32_t start = 0;
    uint32_t end = 0;
    uint32_t anchorStart = 0;  // the word that stays selected while a finger drags
    uint32_t anchorEnd = 0;
    bool dragging = false;
    bool expanded = false;     // the text in the panel is shown in full
    int highlight = -1;        // the saved highlight this is, or -1
    std::string title;
    std::string body;          // definition, note or answer
  };
  ReaderSelection selection_;
  std::string searchQuery_;
  std::string searchBookId_;
  std::vector<TextMatch> searchResults_;
  TextMatch searchMark_;  // the result that was opened, underlined until the page is turned
  std::string readerImageKey_;    // last decoded picture
  std::vector<uint8_t> readerImage_;
  int readerImageW_ = 0;
  int readerImageH_ = 0;

  bool mangaHudVisible_ = false;
  bool mangaRtl_ = true;
  bool mangaCrispContrast_ = true;
  float mangaZoom_ = 1.0f;
  int mangaPanX_ = 0;
  int mangaPanY_ = 0;
  int mangaDragStartX_ = 0;
  int mangaDragStartY_ = 0;
  bool mangaDragging_ = false;
  bool mangaHintShown_ = false;
  std::vector<uint8_t> cachedMangaGray_;
  int cachedMangaW_ = 0;
  int cachedMangaH_ = 0;
  std::string cachedMangaBookId_;
  int cachedMangaPage_ = -1;

  // Graph state
  int selectedNodeIdx_ = 0;
  int graphCitPage_ = 0;
  float graphPanX_ = 0.0f;
  float graphPanY_ = 0.0f;
  float graphZoom_ = 1.0f;
  bool graphDrawerOpen_ = true;
  int dragStartPanX_ = 0;
  int dragStartPanY_ = 0;
  bool graphDragging_ = false;

  // Flashcards state
  size_t cardIdx_ = 0;
  bool cardAnswerVisible_ = true;

  // Library / Notebook / Audio / Files / Logs / Transfer / Browser state
  int libraryPage_ = 0;
  int libraryShelf_ = 0;   // 0=Books, 1=Manga, 2=Files, 3=Hidden
  int libraryStatus_ = 0;  // 0=All, 1=Unread, 2=Read
  std::string activeNoteId_;
  int noteScroll_ = 0;
  size_t activeTranscriptIdx_ = 0;
  int transcriptScroll_ = 0;
  std::string currentDir_;
  std::vector<std::string> dirEntries_;
  std::vector<bool> dirIsDir_;
  int fileScroll_ = 0;
  int logScroll_ = 0;
  int copilotScroll_ = 0;
  int advTab_ = 0;
  bool confirmClearDemo_ = false;
  GithubReleaseInfo otaAvailableRelease_;
  std::string otaCheckStatus_;
  std::string paletteResultText_;
  std::string paletteBookId_;  // the Library book that was held to open the palette

  std::vector<OpdsCatalogEntry> opdsEntries_;
  std::string opdsStatus_ = "Choose a cloud catalog or drop files via Wi-Fi.";
  int opdsScroll_ = 0;

  int browserPage_ = 0;
  bool browserLinksOpen_ = false;
  int browserLinksScroll_ = 0;

  // Vibe Studio state
  std::vector<VibeAppSummary> vibeApps_;
  int vibePage_ = 0;
  std::string activeVibeAppId_;
  VibeAppManifest setupManifest_;
  std::map<std::string, std::string> setupConfigDraft_;
  std::map<std::string, std::string> setupSecretsDraft_;
  std::string lastVibeError_;
  uint64_t lastVibeFetchMs_ = 0;
  int vibePartialTicks_ = 0;

  // Keyboard state
  std::string kbTitle_;
  std::string kbBuffer_;
  bool kbSymbols_ = false;
  bool kbShift_ = true;
  bool kbUrlMode_ = false;
  std::function<void(const std::string&)> kbOnSubmit_;

  void renderWorkspace(const SystemInfo& sys);
  void renderReader(const SystemInfo& sys);
  void renderReaderPage(const BookEntry& b, const SystemInfo& sys);
  void renderReaderSplit(const BookEntry& b, const SystemInfo& sys);
  void renderReaderMenu(const BookEntry& b, const SystemInfo& sys);
  void renderReaderTextPanel();
  void renderReaderList(const BookEntry& b);
  void drawReaderImage(const BookEntry& b, const LayoutImage& img, int x, int y);
  void renderMangaReader(const BookEntry& b, const SystemInfo& sys);
  void renderKnowledgeGraph(const SystemInfo& sys);
  void renderFlashcards(const SystemInfo& sys);
  void renderDaemonConsole(const SystemInfo& sys);

  void renderLibrary(const SystemInfo& sys);
  std::vector<const BookEntry*> libraryListing() const;
  bool coversChanged_ = false;
  void makeNextCover();
  void renderCopilot(const SystemInfo& sys);
  void renderNotebook(const SystemInfo& sys);
  void renderAudioPods(const SystemInfo& sys);
  void renderFileWorkspace(const SystemInfo& sys);
  void renderAdvancedSettings(const SystemInfo& sys);
  void renderLogConsole(const SystemInfo& sys);
  void renderTransfer(const SystemInfo& sys);
  void renderBrowser(const SystemInfo& sys);
  void renderVibeStudio(const SystemInfo& sys);
  void renderVibeAppRun(const SystemInfo& sys);
  void renderVibeAppSetup(const SystemInfo& sys);

  void refreshVibeApps();
  void triggerVibeFetch(bool quiet = false);
  void startVibeGenerate(const std::string& prompt);
  void startVibeRefine(const std::string& appId, const std::string& instruction);

  void renderCommandPalette();
  void openCommandPalette(const std::string& bookId = {});
  BookEntry* paletteBook();
  void runPaletteBookAction(const std::string& action);
  void setBookRead(BookEntry& b, bool read);
  void renderQuickSettings(const SystemInfo& sys);
  void renderAiHistory();
  void renderTimeSettings();
  void renderTimeZonePicker();
  void setDeviceClock(int64_t epoch);
  void selectTimeZone(const std::string& id);
  void syncClockFromInternet();
  std::string timeZoneLabel() const;
  void renderKeyboard();

  // Bottom bar (ui/Dock.cpp)
  ui::DockTab dockTab(const std::string& shortcut) const;
  // Highlights the shortcut for the current screen, or else for parent.
  void drawDock(ScreenId parent);
  void openDockShortcut(int slot);
  void openDockEditor(int slot);
  void assignDockSlot(const std::string& shortcut);
  void renderDockEditor();
  bool handleDockEditorHit(const std::string& id);

  bool handleHit(const std::string& id, int x, int y);
  bool handleOverlayHit(const std::string& id, int x, int y);
  bool handleReaderHit(const std::string& id, int x);
  bool handleReaderGesture(const InputEvent& ev);
  void turnReaderPage(BookEntry& b, int delta);
  void goToReaderPlace(BookEntry& b, int chapter, uint32_t offset, bool rememberReturn);
  void afterReaderMove(BookEntry& b);
  bool toggleReaderBookmark(BookEntry& b);
  int readerListRows(const BookEntry& b) const;
  int readerPillLine(const ReaderPage& page) const;
  int readerLineY(const ReaderPage& page, size_t line) const;
  void trackReadingPace(BookEntry& b);
  std::string readingTimeLeft(const BookEntry& b) const;
  void openReaderSearch();
  // Selection, highlights and notes (ReaderSelection.cpp)
  bool startReaderSelection(int x, int y);
  bool handleSelectionGesture(BookEntry& b, const InputEvent& ev);
  bool handleSelectionHit(BookEntry& b, const std::string& id);
  void describeSelection(const BookEntry& b);
  int saveSelectionAsHighlight(BookEntry& b);
  bool readerWordAt(const BookEntry& b, int x, int y, bool nearest, uint32_t& start, uint32_t& end) const;
  std::vector<Rect> readerTextRects(const BookEntry& b, uint32_t start, uint32_t end) const;
  void renderReaderSelection(const BookEntry& b);
  void copyHighlightsToNotebook(const BookEntry& b);
  int readerPageIndex(const BookEntry& b) const { return pageForOffset(readerPages_, b.currentOffset); }
  void ensureReaderPagination();
  bool ensureMangaPageLoaded(const BookEntry& b);
  void refreshDirListing();
  void runPaletteAction(const std::string& actionId);
  void triggerRedraw(RefreshHint hint = RefreshHint::GrayPartial);
  void stepReaderFontSize(int delta);
  void stepUiFontScale(int delta, bool wrap = false);
  void cycleUiFontFamily();
  void stepReaderFontFamily(int delta);
  void cycleReaderFontFamily();
  void toggleBookAiContext();
  void enterSleepMode();
  void cycleSleepTimeout();
  bool autoSleepAllowed() const;
  void renderSleepScreen(const SystemInfo& sys);
};

}  // namespace clara
