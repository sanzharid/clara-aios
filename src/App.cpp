#include "App.h"
#include "core/ClockSettings.h"
#include "net/OtaUpdater.h"
#include "vibe/BuiltinApps.h"
#include "vibe/VibeStudio.h"

#include <algorithm>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <memory>

namespace fs = std::filesystem;

namespace clara {

App::App(Platform& platform)
    : platform_(platform), ai_(platform_, store_, library_) {}

App::~App() {
  if (asyncThread_.joinable()) asyncThread_.join();
  fileDrop_.stop();
}

bool App::init() {
  if (!platform_.init()) return false;
  std::string userFonts = (fs::path(platform_.booksDir()) / "fonts").string();
  if (!fonts_.init(platform_.fontsDir(), userFonts)) {
    platform_.log("[CLARA] Warning: fonts failed to load from " + platform_.fontsDir());
  }
  store_.init(platform_.dataDir(), platform_.booksDir(), platform_.vaultDir());
  applyTimeZone(store_.config().timeZone);
  platform_.getSystemInfo(true);  // the cached clock text predates the time zone
  fonts_.setUiScalePct(store_.config().uiFontScalePct);
  fonts_.setFamilies(store_.config().uiFontFamily, store_.config().readerFontFamily);
  library_.setIncludeSampleBook(!store_.config().hideSampleBook);
  library_.init(platform_.dataDir(), platform_.booksDir());
  builtin_vibe::ensureBuiltinVibeApps(platform_.dataDir());
  vibeRuntime_.setPlatform(&platform_);
  refreshVibeApps();
  currentDir_ = platform_.booksDir();
  refreshDirListing();

  if (!store_.notes().empty()) {
    activeNoteId_ = store_.notes().front().id;
  }
  if (!library_.findById(activeBookId_) && !library_.books().empty()) {
    activeBookId_ = library_.books().front().id;
  }
  if (auto* b = library_.findById(activeBookId_)) {
    library_.ensureLoaded(*b);
    if (store_.config().autoContextualizer) {
      activeSynthesis_ = ai_.synthesizePassage(b, b->currentChapter, currentReadingPassage(), false, false);
      hasSynthesis_ = true;
    } else {
      hasSynthesis_ = false;
    }
  }
  // Always listen on :8080 when Wi-Fi is up so OTA updates, Vibe Studio & file drops work from any screen
  fileDrop_.start(platform_.booksDir(), platform_.vaultDir(), 8080, platform_.appDir(), platform_.dataDir());

  lastActivityMs_ = platform_.monotonicMs();
  render(RefreshHint::FullFlash);
  return true;
}

void App::triggerRedraw(RefreshHint hint) {
  needsRedraw_ = true;
  if (hint == RefreshHint::FullFlash ||
      (hint == RefreshHint::GrayPartial && pendingHint_ == RefreshHint::FastPartial)) {
    pendingHint_ = hint;
  }
}

namespace {
std::string statusSignature(const SystemInfo& sys) {
  return sys.timeStr + "|" + std::to_string(sys.batteryPct) + "|" + (sys.charging ? "c" : "-") +
         "|" + (sys.wifiConnected ? std::to_string(sys.wifiBars) : std::string("off"));
}
}  // namespace

void App::refreshStatusBarIfChanged() {
  if (sleeping_) return;
  const uint64_t now = platform_.monotonicMs();
  if (lastStatusCheckMs_ != 0 && now - lastStatusCheckMs_ < 1000) return;
  lastStatusCheckMs_ = now;
  // Time zones are whole minutes off UTC, so epoch minutes tick with the clock.
  const int64_t minute = static_cast<int64_t>(std::time(nullptr)) / 60;
  if (minute == lastStatusMinute_) return;
  const bool first = (lastStatusMinute_ < 0);
  lastStatusMinute_ = minute;
  if (first) return;
  const SystemInfo sys = platform_.getSystemInfo(true);
  if (statusSignature(sys) != statusSig_) {
    // FastPartial: the panel only refreshes the few changed pixels (no flash),
    // and such small updates don't count towards the periodic full flash.
    triggerRedraw(RefreshHint::FastPartial);
  }
}

void App::showToast(const std::string& msg) {
  toastMsg_ = msg;
  toastUntilMs_ = platform_.monotonicMs() + 2600;
  triggerRedraw(RefreshHint::FastPartial);
}

void App::runAsync(const std::string& statusLabel,
                   std::function<void()> workFn,
                   std::function<void()> finishOnUiFn) {
  if (asyncBusy_.load()) return;
  if (asyncThread_.joinable()) asyncThread_.join();
  {
    std::lock_guard<std::mutex> lock(asyncMutex_);
    asyncStatus_ = statusLabel;
    asyncFinishFn_ = std::move(finishOnUiFn);
  }
  asyncDone_.store(false);
  asyncBusy_.store(true);
  render(RefreshHint::FastPartial);

  asyncThread_ = std::thread([this, workFn = std::move(workFn)]() {
    if (workFn) workFn();
    asyncDone_.store(true);
  });
}

void App::waitForAsyncIdle() {
  if (asyncThread_.joinable()) asyncThread_.join();
  tick();
}

void App::navigateTo(ScreenId scr) {
  if (screen_ != scr) {
    navStack_.push_back(screen_);
    if (navStack_.size() > 16) navStack_.erase(navStack_.begin());
    screen_ = scr;
  }
  if (scr == ScreenId::Transfer && !fileDrop_.isRunning()) {
    fileDrop_.start(platform_.booksDir(), platform_.vaultDir(), 8080, platform_.appDir(), platform_.dataDir());
  }
  if (scr == ScreenId::VibeStudio) {
    refreshVibeApps();
  }
  if (scr != ScreenId::AdvancedSettings) {
    confirmClearDemo_ = false;
  }
  overlay_ = OverlayId::None;
  triggerRedraw(RefreshHint::FullFlash);
}

void App::openBook(const std::string& bookId, int chapterIdx) {
  BookEntry* b = library_.findById(bookId);
  if (!b) return;
  library_.ensureLoaded(*b);
  activeBookId_ = b->id;
  if (b->isImageBook) {
    mangaZoom_ = 1.0f;
    mangaPanX_ = 0;
    mangaPanY_ = 0;
    mangaHudVisible_ = false;
    cachedMangaBookId_.clear();
    cachedMangaPage_ = -1;
    if (chapterIdx >= 0 && chapterIdx < static_cast<int>(b->imageEntries.size())) {
      b->currentPage = chapterIdx;
    }
    ensureMangaPageLoaded(*b);
    if (!mangaHintShown_) {
      mangaHintShown_ = true;
      showToast("Tap center for controls • Tap sides to turn page");
    }
  } else {
    if (chapterIdx >= 0 && chapterIdx < static_cast<int>(b->chapters.size())) {
      b->currentChapter = chapterIdx;
      b->currentPage = 0;
    }
    cachedBookId_.clear();
    ensureReaderPagination();
    if (store_.config().autoContextualizer) {
      activeSynthesis_ = ai_.synthesizePassage(b, b->currentChapter, currentReadingPassage(), false, false);
      hasSynthesis_ = true;
    } else {
      hasSynthesis_ = false;
    }
    deepenedSynthesis_ = false;
  }
  navigateTo(ScreenId::Reader);
}

void App::openNote(const std::string& noteId) {
  if (store_.findNoteById(noteId)) {
    activeNoteId_ = noteId;
    noteScroll_ = 0;
    navigateTo(ScreenId::Notebook);
  }
}

void App::openKeyboard(const std::string& title, const std::string& initial,
                       std::function<void(const std::string&)> onSubmit,
                       bool urlMode) {
  kbTitle_ = title;
  kbBuffer_ = initial;
  kbSymbols_ = false;
  kbShift_ = initial.empty();
  kbUrlMode_ = urlMode;
  kbOnSubmit_ = std::move(onSubmit);
  overlay_ = OverlayId::Keyboard;
  triggerRedraw(RefreshHint::GrayPartial);
}

void App::stepReaderFontSize(int delta) {
  static constexpr int kSizes[5] = {30, 34, 38, 44, 50};
  int cur = store_.config().readerFontSize;
  int idx = 2;
  int bestDiff = 999;
  for (int i = 0; i < 5; ++i) {
    if (std::abs(cur - kSizes[i]) < bestDiff) {
      bestDiff = std::abs(cur - kSizes[i]);
      idx = i;
    }
  }
  int nextIdx = std::clamp(idx + delta, 0, 4);
  store_.config().readerFontSize = kSizes[nextIdx];
  store_.saveConfig();
  cachedBookId_.clear();
  triggerRedraw(RefreshHint::GrayPartial);
}

void App::stepUiFontScale(int delta, bool wrap) {
  static constexpr int kScales[5] = {100, 110, 120, 130, 145};
  int cur = store_.config().uiFontScalePct;
  int idx = 2;
  int bestDiff = 999;
  for (int i = 0; i < 5; ++i) {
    if (std::abs(cur - kScales[i]) < bestDiff) {
      bestDiff = std::abs(cur - kScales[i]);
      idx = i;
    }
  }
  int nextIdx = wrap ? ((idx + delta + 5) % 5) : std::clamp(idx + delta, 0, 4);
  store_.config().uiFontScalePct = kScales[nextIdx];
  fonts_.setUiScalePct(store_.config().uiFontScalePct);
  store_.saveConfig();
  showToast("UI Text Size: " + std::to_string(store_.config().uiFontScalePct) + "%");
  triggerRedraw(RefreshHint::FullFlash);
}

void App::cycleUiFontFamily() {
  const auto& fams = fonts_.availableFamilies();
  if (fams.empty()) return;
  auto it = std::find(fams.begin(), fams.end(), store_.config().uiFontFamily);
  size_t next = (it == fams.end()) ? 0 : (static_cast<size_t>(it - fams.begin()) + 1) % fams.size();
  store_.config().uiFontFamily = fams[next];
  fonts_.setFamilies(store_.config().uiFontFamily, store_.config().readerFontFamily);
  store_.saveConfig();
  showToast("UI Font: " + store_.config().uiFontFamily);
  triggerRedraw(RefreshHint::FullFlash);
}

void App::cycleReaderFontFamily() {
  const auto& fams = fonts_.availableFamilies();
  if (fams.empty()) return;
  auto it = std::find(fams.begin(), fams.end(), store_.config().readerFontFamily);
  size_t next = (it == fams.end()) ? 0 : (static_cast<size_t>(it - fams.begin()) + 1) % fams.size();
  store_.config().readerFontFamily = fams[next];
  fonts_.setFamilies(store_.config().uiFontFamily, store_.config().readerFontFamily);
  cachedBookId_.clear();
  store_.saveConfig();
  showToast("Book Font: " + store_.config().readerFontFamily);
  triggerRedraw(RefreshHint::FullFlash);
}

void App::toggleBookAiContext() {
  store_.config().autoContextualizer = !store_.config().autoContextualizer;
  store_.saveConfig();
  cachedBookId_.clear();
  if (store_.config().autoContextualizer) {
    if (auto* b = library_.findById(activeBookId_)) {
      if (!b->isImageBook && !hasSynthesis_) {
        activeSynthesis_ = ai_.synthesizePassage(b, b->currentChapter, currentReadingPassage(), false, false);
        hasSynthesis_ = true;
      }
    }
    showToast("Book AI Context: ON");
  } else {
    showToast("Book AI Context: OFF (tap AI anytime)");
  }
  triggerRedraw(RefreshHint::GrayPartial);
}

std::string App::currentReadingPassage() const {
  if (screen_ == ScreenId::Browser) {
    return browser_.currentPage().prose.substr(0, std::min<size_t>(browser_.currentPage().prose.size(), 900));
  }
  const BookEntry* b = nullptr;
  for (const auto& entry : library_.books()) {
    if (entry.id == activeBookId_) {
      b = &entry;
      break;
    }
  }
  if (!b) return {};
  if (b->isImageBook) {
    return "Manga/Comic: " + b->title + " (Page " + std::to_string(b->currentPage + 1) + " of " +
           std::to_string(b->imageEntries.size()) + ")";
  }
  if (b->chapters.empty()) return {};
  int ch = std::clamp(b->currentChapter, 0, static_cast<int>(b->chapters.size()) - 1);
  if (!cachedPages_.empty()) {
    int pg = std::clamp(b->currentPage, 0, static_cast<int>(cachedPages_.size()) - 1);
    std::string out;
    for (const auto& line : cachedPages_[pg].lines) {
      if (!line.empty()) {
        if (!out.empty()) out += " ";
        out += line;
      }
    }
    if (!out.empty()) return out;
  }
  return b->chapters[ch].text.substr(0, std::min<size_t>(b->chapters[ch].text.size(), 900));
}

bool App::ensureMangaPageLoaded(const BookEntry& b) {
  if (!b.isImageBook || b.imageEntries.empty()) return false;
  int pg = std::clamp(b.currentPage, 0, static_cast<int>(b.imageEntries.size()) - 1);
  if (cachedMangaBookId_ == b.id && cachedMangaPage_ == pg && !cachedMangaGray_.empty()) {
    return true;
  }
  cachedMangaGray_.clear();
  if (!library_.decodeMangaPage(b, pg, cachedMangaGray_, cachedMangaW_, cachedMangaH_)) {
    cachedMangaBookId_.clear();
    cachedMangaPage_ = -1;
    return false;
  }
  cachedMangaBookId_ = b.id;
  cachedMangaPage_ = pg;
  return true;
}

void App::ensureReaderPagination() {
  BookEntry* b = library_.findById(activeBookId_);
  if (!b || b->isImageBook) return;
  library_.ensureLoaded(*b);
  int ch = std::clamp(b->currentChapter, 0, static_cast<int>(b->chapters.size()) - 1);
  int fontPx = (splitMode_ == 0) ? store_.config().readerFontSize : std::max(28, store_.config().readerFontSize - 6);
  if (cachedBookId_ == b->id && cachedChapter_ == ch && cachedSplitMode_ == splitMode_ &&
      cachedFontSize_ == fontPx && cachedAutoCtx_ == store_.config().autoContextualizer &&
      cachedReaderFont_ == store_.config().readerFontFamily && !cachedPages_.empty()) {
    return;
  }
  int boxW = Canvas::WIDTH - 104;
  int boxH = (splitMode_ == 0) ? (store_.config().autoContextualizer ? 860 : 960) : 480;
  if (splitMode_ == 0 && store_.config().autoContextualizer && ch == 1 && b->currentPage == 0 &&
      b->id == "master-emissary") {
    boxH = 740;
  }
  cachedPages_ = library_.paginateChapter(b->chapters[ch], fonts_, boxW, boxH, fontPx);
  cachedBookId_ = b->id;
  cachedChapter_ = ch;
  cachedSplitMode_ = splitMode_;
  cachedFontSize_ = fontPx;
  cachedAutoCtx_ = store_.config().autoContextualizer;
  cachedReaderFont_ = store_.config().readerFontFamily;
  if (b->currentPage >= static_cast<int>(cachedPages_.size())) {
    b->currentPage = static_cast<int>(cachedPages_.size()) - 1;
  }
  if (b->currentPage < 0) b->currentPage = 0;
}

void App::refreshDirListing() {
  dirEntries_.clear();
  dirIsDir_.clear();
  std::error_code ec;
  if (!fs::is_directory(currentDir_, ec)) {
    currentDir_ = platform_.booksDir();
  }
  std::vector<std::string> dirs, files;
  for (const auto& entry : fs::directory_iterator(currentDir_, ec)) {
    std::string name = entry.path().filename().string();
    if (name == "." || name == "..") continue;
    if (name == "System Volume Information") continue;
    if (entry.is_directory(ec)) dirs.push_back(name);
    else files.push_back(name);
  }
  std::sort(dirs.begin(), dirs.end());
  std::sort(files.begin(), files.end());
  for (const auto& d : dirs) {
    dirEntries_.push_back(d);
    dirIsDir_.push_back(true);
  }
  for (const auto& f : files) {
    dirEntries_.push_back(f);
    dirIsDir_.push_back(false);
  }
  if (fileScroll_ >= static_cast<int>(dirEntries_.size())) {
    fileScroll_ = std::max(0, static_cast<int>(dirEntries_.size()) - 1);
  }
}

void App::render(RefreshHint hint) {
  canvas_.clear(color::WHITE);
  hits_.clear();
  const SystemInfo sys = platform_.getSystemInfo(false);
  statusSig_ = statusSignature(sys);

  if (sleeping_) {
    renderSleepScreen(sys);
    platform_.present(canvas_.data(), canvas_.dirtyRect(), hint);
    canvas_.resetDirty();
    needsRedraw_ = false;
    return;
  }

  switch (screen_) {
    case ScreenId::Workspace: renderWorkspace(sys); break;
    case ScreenId::Reader: renderReader(sys); break;
    case ScreenId::KnowledgeGraph: renderKnowledgeGraph(sys); break;
    case ScreenId::Flashcards: renderFlashcards(sys); break;
    case ScreenId::DaemonConsole: renderDaemonConsole(sys); break;
    case ScreenId::Library: renderLibrary(sys); break;
    case ScreenId::Copilot: renderCopilot(sys); break;
    case ScreenId::Notebook: renderNotebook(sys); break;
    case ScreenId::AudioPods: renderAudioPods(sys); break;
    case ScreenId::FileWorkspace: renderFileWorkspace(sys); break;
    case ScreenId::AdvancedSettings: renderAdvancedSettings(sys); break;
    case ScreenId::LogConsole: renderLogConsole(sys); break;
    case ScreenId::Transfer: renderTransfer(sys); break;
    case ScreenId::Browser: renderBrowser(sys); break;
    case ScreenId::VibeStudio: renderVibeStudio(sys); break;
    case ScreenId::VibeAppRun: renderVibeAppRun(sys); break;
    case ScreenId::VibeAppSetup: renderVibeAppSetup(sys); break;
  }

  switch (overlay_) {
    case OverlayId::CommandPalette: renderCommandPalette(); break;
    case OverlayId::QuickSettings: renderQuickSettings(sys); break;
    case OverlayId::AiHistory: renderAiHistory(); break;
    case OverlayId::TimeSettings: renderTimeSettings(); break;
    case OverlayId::TimeZonePicker: renderTimeZonePicker(); break;
    case OverlayId::Keyboard: renderKeyboard(); break;
    case OverlayId::None: break;
  }

  if (asyncBusy_.load()) {
    std::string label;
    {
      std::lock_guard<std::mutex> lock(asyncMutex_);
      label = asyncStatus_;
    }
    ui::drawBusyBanner(canvas_, fonts_, label);
  } else if (!toastMsg_.empty() && platform_.monotonicMs() < toastUntilMs_) {
    ui::drawToast(canvas_, fonts_, toastMsg_);
  }

  platform_.present(canvas_.data(), canvas_.dirtyRect(), hint);
  canvas_.resetDirty();
  needsRedraw_ = false;
}

void App::enterSleepMode() {
  if (sleeping_) return;
  // Restart the idle countdown first: waitForAsyncIdle() runs tick(), which checks auto-sleep.
  lastActivityMs_ = platform_.monotonicMs();
  waitForAsyncIdle();
  library_.saveProgress();
  store_.saveConfig();
  bool restartFileDrop = fileDrop_.isRunning();
  if (restartFileDrop) {
    fileDrop_.stop();
  }
  overlay_ = OverlayId::None;
  sleeping_ = true;
  render(RefreshHint::FullFlash);

  platform_.enterSleep();

  sleeping_ = false;
  lastActivityMs_ = platform_.monotonicMs();
  if (restartFileDrop) {
    fileDrop_.start(platform_.booksDir(), platform_.vaultDir(), 8080, platform_.appDir(), platform_.dataDir());
  }
  render(RefreshHint::FullFlash);
}

void App::cycleSleepTimeout() {
  static const int kSteps[] = {2, 5, 10, 15, 30, 60, 0};
  const int cur = store_.config().sleepTimeoutMin;
  int next = kSteps[0];
  for (size_t i = 0; i < sizeof(kSteps) / sizeof(kSteps[0]); ++i) {
    if (kSteps[i] == cur) {
      next = kSteps[(i + 1) % (sizeof(kSteps) / sizeof(kSteps[0]))];
      break;
    }
  }
  store_.config().sleepTimeoutMin = next;
  store_.saveConfig();
  lastActivityMs_ = platform_.monotonicMs();
}

bool App::autoSleepAllowed() const {
  if (sleeping_ || asyncBusy_.load()) return false;
  // Live dashboards (Vibe apps with auto-refresh) are meant to stay on screen.
  if (screen_ == ScreenId::VibeAppRun && vibeRuntime_.manifest().refreshSec >= 10) return false;
  return true;
}

void App::tick() {
  if (asyncDone_.exchange(false)) {
    if (asyncThread_.joinable()) asyncThread_.join();
    std::function<void()> fin;
    {
      std::lock_guard<std::mutex> lock(asyncMutex_);
      fin = std::move(asyncFinishFn_);
      asyncStatus_.clear();
    }
    asyncBusy_.store(false);
    if (fin) fin();
    triggerRedraw(RefreshHint::GrayPartial);
  }
  if (fileDrop_.consumeOtaRestartRequested()) {
    library_.saveProgress();
    store_.saveConfig();
    fileDrop_.stop();
    showToast("✦ OTA Update Installed — Restarting...");
    render(RefreshHint::FullFlash);
    restartRequested_ = true;
    exitRequested_ = true;
    return;
  }
  if (fileDrop_.consumeUploadsDirty()) {
    lastActivityMs_ = platform_.monotonicMs();
    library_.rescan();
    refreshDirListing();
    showToast("New file uploaded via Wi-Fi!");
  }
  VibeWebAction va;
  if (!asyncBusy_.load() && fileDrop_.consumeVibeAction(va)) {
    if (va.type == "generate") {
      startVibeGenerate(va.prompt);
    } else if (va.type == "refine") {
      startVibeRefine(va.appId, va.prompt);
    } else if (va.type == "config_updated") {
      refreshVibeApps();
      if (screen_ == ScreenId::VibeAppRun && activeVibeAppId_ == va.appId) {
        vibeRuntime_.loadApp(platform_.dataDir(), activeVibeAppId_);
        triggerVibeFetch(true);
      } else if (screen_ == ScreenId::VibeAppSetup && setupManifest_.id == va.appId) {
        openVibeSetup(va.appId);
      }
      showToast("Vibe app settings updated from web!");
    }
  }
#if !defined(CLARA_HOST_PREVIEW)
  if (screen_ == ScreenId::VibeAppRun && !asyncBusy_.load() && overlay_ == OverlayId::None &&
      vibeRuntime_.manifest().refreshSec >= 10 && vibeRuntime_.lastError().empty()) {
    uint64_t now = platform_.monotonicMs();
    uint64_t intervalMs = static_cast<uint64_t>(vibeRuntime_.manifest().refreshSec) * 1000ull;
    if (now >= lastVibeFetchMs_ && (now - lastVibeFetchMs_) >= intervalMs) {
      if (platform_.getSystemInfo(false).wifiConnected) {
        triggerVibeFetch(true);
      }
    }
  }
#endif
  if (!toastMsg_.empty() && platform_.monotonicMs() >= toastUntilMs_) {
    toastMsg_.clear();
    triggerRedraw(RefreshHint::FastPartial);
  }
  refreshStatusBarIfChanged();
  if (needsRedraw_) {
    render(pendingHint_);
    pendingHint_ = RefreshHint::FastPartial;
  }
  const int sleepMin = store_.config().sleepTimeoutMin;
  if (sleepMin > 0 && autoSleepAllowed()) {
    const uint64_t now = platform_.monotonicMs();
    if (now >= lastActivityMs_ && now - lastActivityMs_ >= static_cast<uint64_t>(sleepMin) * 60000ull) {
      platform_.log("[SLEEP] Idle for " + std::to_string(sleepMin) + " min -> auto-sleep");
      enterSleepMode();
    }
  }
}

void App::handleEvent(const InputEvent& ev) {
  if (ev.type == InputEvent::None) return;
  lastActivityMs_ = platform_.monotonicMs();

  if (ev.type == InputEvent::PowerLongExit) {
#ifdef CLARA_KINDLE
    platform_.log("[CLARA] Power hold exit -> returning to Kindle Home");
#else
    platform_.log("[CLARA] Power hold exit -> returning to Kobo Nickel");
#endif
    exitRequested_ = true;
    return;
  }

  // The power button and cover must always sleep the device, even mid-request.
  if (ev.type == InputEvent::PowerShort) {
    enterSleepMode();
    return;
  }

  // Drop stale touch/key events while a network async request is running
  if (asyncBusy_.load()) return;

  // Direct PC keyboard input when Keyboard overlay is open (Emulator convenience)
  if (overlay_ == OverlayId::Keyboard) {
    if (ev.type == InputEvent::KeyChar && ev.keyChar >= 32 && ev.keyChar < 127) {
      kbBuffer_.push_back(ev.keyChar);
      triggerRedraw(RefreshHint::FastPartial);
      return;
    }
    if (ev.type == InputEvent::KeyBackspace) {
      if (!kbBuffer_.empty()) kbBuffer_.pop_back();
      triggerRedraw(RefreshHint::FastPartial);
      return;
    }
    if (ev.type == InputEvent::KeyEnter) {
      handleOverlayHit("kb:done", 0, 0);
      return;
    }
  }

  if (ev.type == InputEvent::LongPress) {
    if (overlay_ == OverlayId::None) {
      paletteResultText_.clear();
      overlay_ = OverlayId::CommandPalette;
      triggerRedraw(RefreshHint::GrayPartial);
    }
    return;
  }

  if (ev.type == InputEvent::SwipeDown && ev.startY <= 140 && overlay_ == OverlayId::None) {
    overlay_ = OverlayId::QuickSettings;
    triggerRedraw(RefreshHint::GrayPartial);
    return;
  }
  if (ev.type == InputEvent::SwipeUp && ev.startY >= Canvas::HEIGHT - 170 && overlay_ == OverlayId::None) {
    paletteResultText_.clear();
    overlay_ = OverlayId::CommandPalette;
    triggerRedraw(RefreshHint::GrayPartial);
    return;
  }
  if (ev.type == InputEvent::SwipeRight && ev.startX <= 80 && overlay_ == OverlayId::None) {
    overlay_ = OverlayId::AiHistory;
    triggerRedraw(RefreshHint::GrayPartial);
    return;
  }

  if (overlay_ == OverlayId::QuickSettings && ev.type == InputEvent::SwipeUp) {
    overlay_ = OverlayId::None;
    triggerRedraw(RefreshHint::GrayPartial);
    return;
  }
  if (overlay_ == OverlayId::AiHistory && ev.type == InputEvent::SwipeLeft) {
    overlay_ = OverlayId::None;
    triggerRedraw(RefreshHint::GrayPartial);
    return;
  }

  // Workspace page swipe
  if (screen_ == ScreenId::Workspace && overlay_ == OverlayId::None &&
      (ev.type == InputEvent::SwipeLeft || ev.type == InputEvent::SwipeRight)) {
    wsPage_ = (ev.type == InputEvent::SwipeLeft) ? 1 : 0;
    triggerRedraw(RefreshHint::GrayPartial);
    return;
  }

  // Manga zoom pan
  if (screen_ == ScreenId::Reader && overlay_ == OverlayId::None && mangaZoom_ > 1.01f) {
    BookEntry* b = library_.findById(activeBookId_);
    if (b && b->isImageBook) {
      if (ev.type == InputEvent::DragMove) {
        if (!mangaDragging_) {
          mangaDragging_ = true;
          mangaDragStartX_ = mangaPanX_;
          mangaDragStartY_ = mangaPanY_;
        }
        mangaPanX_ = std::clamp(mangaDragStartX_ + (ev.x - ev.startX), -600, 600);
        mangaPanY_ = std::clamp(mangaDragStartY_ + (ev.y - ev.startY), -800, 800);
        triggerRedraw(RefreshHint::FastPartial);
        return;
      }
      if (ev.type == InputEvent::DragEnd && mangaDragging_) {
        mangaDragging_ = false;
        triggerRedraw(RefreshHint::GrayPartial);
        return;
      }
    }
  }

  // Knowledge Graph canvas panning
  if (screen_ == ScreenId::KnowledgeGraph && overlay_ == OverlayId::None) {
    int canvasBottom = graphDrawerOpen_ ? 930 : 1190;
    if (ev.type == InputEvent::DragMove && ev.startY > 140 && ev.startY < canvasBottom) {
      if (!graphDragging_) {
        graphDragging_ = true;
        dragStartPanX_ = static_cast<int>(graphPanX_);
        dragStartPanY_ = static_cast<int>(graphPanY_);
      }
      graphPanX_ = std::clamp(static_cast<float>(dragStartPanX_ + (ev.x - ev.startX)), -380.0f, 380.0f);
      graphPanY_ = std::clamp(static_cast<float>(dragStartPanY_ + (ev.y - ev.startY)), -320.0f, 320.0f);
      triggerRedraw(RefreshHint::FastPartial);
      return;
    }
    if (ev.type == InputEvent::DragEnd && graphDragging_) {
      graphDragging_ = false;
      triggerRedraw(RefreshHint::GrayPartial);
      return;
    }
  }

  // Slider drag support
  if ((ev.type == InputEvent::DragMove || ev.type == InputEvent::DragEnd) &&
      (screen_ == ScreenId::DaemonConsole || overlay_ == OverlayId::QuickSettings ||
       (screen_ == ScreenId::Reader && mangaHudVisible_))) {
    std::string id = hits_.hitTest(ev.startX, ev.startY);
    if (!id.empty()) {
      handleHit(id, ev.x, ev.y);
      return;
    }
  }

  // Reader & Browser page swipes
  if (screen_ == ScreenId::Reader && overlay_ == OverlayId::None &&
      (ev.type == InputEvent::SwipeLeft || ev.type == InputEvent::SwipeRight)) {
    BookEntry* b = library_.findById(activeBookId_);
    if (b && b->isImageBook) {
      bool next = mangaRtl_ ? (ev.type == InputEvent::SwipeRight) : (ev.type == InputEvent::SwipeLeft);
      handleHit(next ? "manga:next" : "manga:prev", ev.x, ev.y);
    } else {
      handleHit(ev.type == InputEvent::SwipeLeft ? "reader:next_page" : "reader:prev_page", ev.x, ev.y);
    }
    return;
  }
  if (screen_ == ScreenId::Browser && overlay_ == OverlayId::None &&
      (ev.type == InputEvent::SwipeLeft || ev.type == InputEvent::SwipeRight)) {
    handleHit(ev.type == InputEvent::SwipeLeft ? "web:next" : "web:prev", ev.x, ev.y);
    return;
  }
  if (screen_ == ScreenId::VibeAppRun && overlay_ == OverlayId::None &&
      (ev.type == InputEvent::SwipeLeft || ev.type == InputEvent::SwipeRight ||
       ev.type == InputEvent::SwipeUp || ev.type == InputEvent::SwipeDown)) {
    const char* dir = (ev.type == InputEvent::SwipeLeft) ? "left"
                    : (ev.type == InputEvent::SwipeRight) ? "right"
                    : (ev.type == InputEvent::SwipeUp) ? "up" : "down";
    vibeRuntime_.runSwipe(dir);
    std::string msg = vibeRuntime_.consumeToast();
    if (!msg.empty()) showToast(msg);
    if (vibeRuntime_.consumeNeedsSetup()) openVibeSetup(activeVibeAppId_);
    else if (vibeRuntime_.consumeNeedsFetch()) triggerVibeFetch(false);
    else triggerRedraw(RefreshHint::GrayPartial);
    return;
  }

  if (ev.type == InputEvent::Tap) {
    std::string id = hits_.hitTest(ev.x, ev.y);
    if (overlay_ != OverlayId::None) {
      if (!handleOverlayHit(id, ev.x, ev.y)) {
        overlay_ = OverlayId::None;
        triggerRedraw(RefreshHint::GrayPartial);
      }
      return;
    }

    if (!id.empty()) {
      handleHit(id, ev.x, ev.y);
    } else if (screen_ == ScreenId::Reader && ev.y > 90 && ev.y < 1290) {
      if (ev.x < Canvas::WIDTH / 4) handleHit("reader:prev_page", ev.x, ev.y);
      else if (ev.x > (Canvas::WIDTH * 3) / 4) handleHit("reader:next_page", ev.x, ev.y);
    }
  }
}

bool App::handleHit(const std::string& id, int x, int y) {
  if (id == "__back") {
    if (!navStack_.empty()) {
      screen_ = navStack_.back();
      navStack_.pop_back();
    } else {
      screen_ = ScreenId::Workspace;
    }
    triggerRedraw(RefreshHint::FullFlash);
    return true;
  }
  if (id == "__palette") {
    paletteResultText_.clear();
    overlay_ = OverlayId::CommandPalette;
    triggerRedraw(RefreshHint::GrayPartial);
    return true;
  }
  if (id == "__quick_settings") {
    overlay_ = OverlayId::QuickSettings;
    triggerRedraw(RefreshHint::GrayPartial);
    return true;
  }
  if (id == "dock:library") { navigateTo(ScreenId::Library); return true; }
  if (id == "dock:copilot") { navigateTo(ScreenId::Copilot); return true; }
  if (id == "dock:knowledge") { navigateTo(ScreenId::KnowledgeGraph); return true; }
  if (id == "dock:workspace") { navigateTo(ScreenId::Workspace); return true; }
  if (id == "dock:controls") { navigateTo(ScreenId::DaemonConsole); return true; }

  // Workspace tiles & pages
  if (id == "ws:page:0") { wsPage_ = 0; triggerRedraw(RefreshHint::GrayPartial); return true; }
  if (id == "ws:page:1") { wsPage_ = 1; triggerRedraw(RefreshHint::GrayPartial); return true; }
  if (id == "tile:library") { navigateTo(ScreenId::Library); return true; }
  if (id == "tile:copilot") { navigateTo(ScreenId::Copilot); return true; }
  if (id == "tile:graph") { navigateTo(ScreenId::KnowledgeGraph); return true; }
  if (id == "tile:notebook") { navigateTo(ScreenId::Notebook); return true; }
  if (id == "tile:browser") { navigateTo(ScreenId::Browser); return true; }
  if (id == "tile:transfer") { navigateTo(ScreenId::Transfer); return true; }
  if (id == "tile:audio") { navigateTo(ScreenId::AudioPods); return true; }
  if (id == "tile:flashcards") { navigateTo(ScreenId::Flashcards); return true; }
  if (id == "tile:files") { navigateTo(ScreenId::FileWorkspace); return true; }
  if (id == "tile:settings") { navigateTo(ScreenId::DaemonConsole); return true; }
  if (id == "tile:adv") { navigateTo(ScreenId::AdvancedSettings); return true; }
  if (id == "tile:logs") { logScroll_ = 0; navigateTo(ScreenId::LogConsole); return true; }
  if (id == "tile:vibe") { navigateTo(ScreenId::VibeStudio); return true; }
  if (id == "ws:llm_banner") { navigateTo(ScreenId::DaemonConsole); return true; }

  // Vibe Studio & Vibe App Runner actions
  if (id == "vibe:new") {
    openKeyboard("Describe the app you want Gemini to build", "", [this](const std::string& prompt) {
      if (!prompt.empty()) startVibeGenerate(prompt);
    });
    return true;
  }
  if (id == "vibe:idea:radar") {
    openVibeApp("flight-radar", true);
    return true;
  }
  if (id == "vibe:idea:weather") {
    startVibeGenerate("Build a calm Swiss/Braun local weather dashboard using keyless Open-Meteo API with current temperature, wind compass arrow, condition summary, and 24-hour temperature sparkline. Ask for home city/address.");
    return true;
  }
  if (id == "vibe:idea:clock") {
    startVibeGenerate("Build a minimalist Braun world clock & focus timer dashboard showing 4 cities, analog-style circular dial indicator, and date. No API key needed.");
    return true;
  }
  if (id == "vibe:idea:pomo") {
    startVibeGenerate("Build a crisp E-Ink Pomodoro & Deep Work focus tracker with circular progress ring, 25/50 min mode selector, session counter, and calm Swiss typography.");
    return true;
  }
  if (id.rfind("vibe:open:", 0) == 0) {
    openVibeApp(id.substr(10), false);
    return true;
  }
  if (id.rfind("vibe:setup:", 0) == 0) {
    openVibeSetup(id.substr(11));
    return true;
  }
  if (id.rfind("vibe:del:", 0) == 0) {
    std::string delId = id.substr(9);
    if (VibeRuntime::deleteApp(platform_.dataDir(), delId)) {
      refreshVibeApps();
      showToast("Deleted app " + delId);
      triggerRedraw(RefreshHint::GrayPartial);
    }
    return true;
  }
  if (id == "vibe:clear_err") {
    lastVibeError_.clear();
    triggerRedraw(RefreshHint::GrayPartial);
    return true;
  }
  if (id == "vibe:back") {
    navigateTo(ScreenId::VibeStudio);
    return true;
  }
  if (id == "vibe:refresh") {
    triggerVibeFetch(false);
    return true;
  }
  if (id == "vibe:setup") {
    openVibeSetup(activeVibeAppId_);
    return true;
  }
  if (id == "vibe:refine") {
    std::string appId = activeVibeAppId_;
    openKeyboard("How should Gemini refine this app?", "", [this, appId](const std::string& instr) {
      if (!instr.empty()) startVibeRefine(appId, instr);
    });
    return true;
  }
  if (id == "vibe:autofix") {
    std::string err = vibeRuntime_.lastError();
    startVibeRefine(activeVibeAppId_, "Fix this runtime error cleanly while preserving the design: " + err);
    return true;
  }
  if (id.rfind("vibe:field:", 0) == 0) {
    int idx = std::atoi(id.c_str() + 11);
    if (idx >= 0 && idx < static_cast<int>(setupManifest_.fields.size())) {
      VibeField f = setupManifest_.fields[idx];
      if (f.type == "choice" && !f.options.empty()) {
        std::string cur = setupConfigDraft_[f.key].empty() ? f.defaultVal : setupConfigDraft_[f.key];
        auto it = std::find(f.options.begin(), f.options.end(), cur);
        size_t nextIdx = (it == f.options.end()) ? 0 : ((static_cast<size_t>(it - f.options.begin()) + 1) % f.options.size());
        setupConfigDraft_[f.key] = f.options[nextIdx];
        triggerRedraw(RefreshHint::GrayPartial);
      } else {
        bool isSec = (f.type == "secret");
        std::string initVal = isSec ? setupSecretsDraft_[f.key] : setupConfigDraft_[f.key];
        openKeyboard(f.label, initVal, [this, f, isSec](const std::string& val) {
          if (isSec) setupSecretsDraft_[f.key] = val;
          else setupConfigDraft_[f.key] = val;
          triggerRedraw(RefreshHint::GrayPartial);
        });
      }
    }
    return true;
  }
  if (id == "vibe:setup_cancel") {
    navigateTo(ScreenId::VibeStudio);
    return true;
  }
  if (id == "vibe:setup_skip") {
    openVibeApp(setupManifest_.id, true);
    return true;
  }
  if (id == "vibe:setup_save") {
    auto prevCfg = VibeRuntime::loadConfig(platform_.dataDir(), setupManifest_.id);
    if (setupConfigDraft_["home_address"] != prevCfg["home_address"]) {
      setupConfigDraft_.erase("_geo_addr");
      setupConfigDraft_.erase("_geo_lat");
      setupConfigDraft_.erase("_geo_lon");
      setupConfigDraft_.erase("_geo_label");
    }
    VibeRuntime::saveConfig(platform_.dataDir(), setupManifest_.id, setupConfigDraft_);
    VibeRuntime::saveSecrets(platform_.dataDir(), setupManifest_.id, setupSecretsDraft_);
    refreshVibeApps();
    openVibeApp(setupManifest_.id, true);
    return true;
  }
  if (screen_ == ScreenId::VibeAppRun &&
      id.rfind("dock:", 0) != 0 && id.rfind("__", 0) != 0) {
    vibeRuntime_.runTap(id, x, y);
    std::string msg = vibeRuntime_.consumeToast();
    if (!msg.empty()) showToast(msg);
    if (vibeRuntime_.consumeNeedsSetup()) {
      openVibeSetup(activeVibeAppId_);
    } else if (vibeRuntime_.consumeNeedsFetch()) {
      triggerVibeFetch(false);
    } else {
      triggerRedraw(RefreshHint::GrayPartial);
    }
    return true;
  }

  // Manga reader actions
  if (id == "manga:prev" || id == "manga:next") {
    if (auto* b = library_.findById(activeBookId_)) {
      if (b->isImageBook && !b->imageEntries.empty()) {
        int total = static_cast<int>(b->imageEntries.size());
        if (id == "manga:next" && b->currentPage + 1 < total) ++b->currentPage;
        else if (id == "manga:prev" && b->currentPage > 0) --b->currentPage;
        b->progressPct = 100.0f * static_cast<float>(b->currentPage + 1) / static_cast<float>(total);
        mangaPanX_ = 0;
        mangaPanY_ = 0;
        library_.saveProgress();
        ensureMangaPageLoaded(*b);
        triggerRedraw(RefreshHint::FullFlash);
      }
    }
    return true;
  }
  if (id == "manga:scrub") {
    if (auto* b = library_.findById(activeBookId_)) {
      if (b->isImageBook && !b->imageEntries.empty()) {
        int total = static_cast<int>(b->imageEntries.size());
        float t = std::clamp(static_cast<float>(x - 44) / static_cast<float>(Canvas::WIDTH - 88), 0.0f, 1.0f);
        b->currentPage = std::clamp(static_cast<int>(t * static_cast<float>(total - 1) + 0.5f), 0, total - 1);
        b->progressPct = 100.0f * static_cast<float>(b->currentPage + 1) / static_cast<float>(total);
        library_.saveProgress();
        ensureMangaPageLoaded(*b);
        triggerRedraw(RefreshHint::GrayPartial);
      }
    }
    return true;
  }
  if (id == "manga:hud") {
    mangaHudVisible_ = !mangaHudVisible_;
    triggerRedraw(RefreshHint::GrayPartial);
    return true;
  }
  if (id == "manga:rtl") {
    mangaRtl_ = !mangaRtl_;
    showToast(mangaRtl_ ? "Manga direction: Right-to-Left" : "Manga direction: Left-to-Right");
    return true;
  }
  if (id == "manga:contrast") {
    mangaCrispContrast_ = !mangaCrispContrast_;
    triggerRedraw(RefreshHint::GrayPartial);
    return true;
  }
  if (id == "manga:zoom") {
    if (mangaZoom_ < 1.2f) mangaZoom_ = 1.5f;
    else if (mangaZoom_ < 1.8f) mangaZoom_ = 2.0f;
    else { mangaZoom_ = 1.0f; mangaPanX_ = 0; mangaPanY_ = 0; }
    triggerRedraw(RefreshHint::GrayPartial);
    return true;
  }
  if (id == "manga:note") {
    openKeyboard("Note on manga page", "", [this](const std::string& txt) {
      if (txt.empty()) return;
      store_.createOrUpdateNote("", "Manga Notes", "**" + currentReadingPassage() + "**\n\n" + txt, true);
      showToast("Saved manga note");
    });
    return true;
  }

  // Reader actions
  if (id == "reader:font_dec") { stepReaderFontSize(-1); return true; }
  if (id == "reader:font_inc") { stepReaderFontSize(1); return true; }
  if (id == "reader:toggle_ctx") { toggleBookAiContext(); return true; }
  if (id == "reader:prev_page") {
    if (auto* b = library_.findById(activeBookId_)) {
      ensureReaderPagination();
      if (b->currentPage > 0) {
        --b->currentPage;
      } else if (b->currentChapter > 0) {
        --b->currentChapter;
        cachedBookId_.clear();
        ensureReaderPagination();
        b->currentPage = std::max(0, static_cast<int>(cachedPages_.size()) - 1);
      }
      b->progressPct = 100.0f * static_cast<float>(b->currentChapter + 1) /
                       static_cast<float>(std::max<size_t>(1, b->chapters.size()));
      library_.saveProgress();
      if (store_.config().autoContextualizer) {
        activeSynthesis_ = ai_.synthesizePassage(b, b->currentChapter, currentReadingPassage(), false, false);
        hasSynthesis_ = true;
      } else {
        hasSynthesis_ = false;
      }
      deepenedSynthesis_ = false;
      triggerRedraw(RefreshHint::GrayPartial);
    }
    return true;
  }
  if (id == "reader:next_page") {
    if (auto* b = library_.findById(activeBookId_)) {
      ensureReaderPagination();
      if (b->currentPage + 1 < static_cast<int>(cachedPages_.size())) {
        ++b->currentPage;
      } else if (b->currentChapter + 1 < static_cast<int>(b->chapters.size())) {
        ++b->currentChapter;
        b->currentPage = 0;
        cachedBookId_.clear();
        ensureReaderPagination();
      }
      b->progressPct = 100.0f * static_cast<float>(b->currentChapter + 1) /
                       static_cast<float>(std::max<size_t>(1, b->chapters.size()));
      library_.saveProgress();
      if (store_.config().autoContextualizer) {
        activeSynthesis_ = ai_.synthesizePassage(b, b->currentChapter, currentReadingPassage(), false, false);
        hasSynthesis_ = true;
      } else {
        hasSynthesis_ = false;
      }
      deepenedSynthesis_ = false;
      triggerRedraw(RefreshHint::GrayPartial);
    }
    return true;
  }
  if (id == "reader:pill" || id == "reader:synthesize") {
    splitMode_ = 1;
    cachedBookId_.clear();
    ensureReaderPagination();
    BookEntry* b = library_.findById(activeBookId_);
    std::string passage = currentReadingPassage();
    int chIdx = b ? b->currentChapter : 0;
    auto res = std::make_shared<SynthesisResult>();
    std::string label = (store_.config().aiMode == "gemini")
                            ? "✦ Synthesizing with Gemini..."
                            : "✦ Synthesizing with Local RAG...";
    runAsync(label, [this, b, chIdx, passage, res]() {
      *res = ai_.synthesizePassage(b, chIdx, passage, false, true);
    }, [this, res]() {
      activeSynthesis_ = *res;
      hasSynthesis_ = true;
      deepenedSynthesis_ = !activeSynthesis_.detailText.empty();
    });
    return true;
  }
  if (id == "reader:divider") {
    splitMode_ = (splitMode_ + 1) % 3;
    cachedBookId_.clear();
    ensureReaderPagination();
    triggerRedraw(RefreshHint::GrayPartial);
    return true;
  }
  if (id == "reader:deepen") {
    BookEntry* b = library_.findById(activeBookId_);
    std::string passage = currentReadingPassage();
    int chIdx = b ? b->currentChapter : 0;
    auto res = std::make_shared<SynthesisResult>();
    runAsync("✦ Deepening synthesis...", [this, b, chIdx, passage, res]() {
      *res = ai_.synthesizePassage(b, chIdx, passage, true, true);
    }, [this, res]() {
      activeSynthesis_ = *res;
      hasSynthesis_ = true;
      deepenedSynthesis_ = true;
    });
    return true;
  }
  if (id == "reader:cite") {
    if (auto* b = library_.findById(activeBookId_)) {
      store_.addOrConnectNode(
          activeSynthesis_.coreConcept.substr(0, std::min<size_t>(26, activeSynthesis_.coreConcept.size())),
          "Gestalt Perception",
          {b->title + " — " + activeSynthesis_.citationLabel, "book", b->id, b->currentChapter});
      showToast("Added citation to Knowledge Graph");
    }
    return true;
  }
  if (id == "reader:save_notes") {
    std::string noteBody = "## Synthesis (" + activeSynthesis_.citationLabel + ")\n\n" +
                           "**Core Concept:** " + activeSynthesis_.coreConcept + "\n\n" +
                           (activeSynthesis_.detailText.empty() ? currentReadingPassage().substr(0, 260) : activeSynthesis_.detailText);
    store_.createOrUpdateNote("", "Reading Synthesis", noteBody, true);
    showToast("Saved synthesis to Notebook");
    return true;
  }
  if (id == "reader:open_note") {
    openNote(activeSynthesis_.relatedNoteId);
    return true;
  }
  if (id == "reader:ask") {
    openKeyboard("Ask Clara AI about this page", "", [this](const std::string& q) {
      if (q.empty()) return;
      store_.chatMessages().push_back({true, q, ""});
      std::string passage = currentReadingPassage();
      auto reply = std::make_shared<std::string>();
      auto cit = std::make_shared<std::string>();
      runAsync("✦ Asking Clara AI...", [this, q, passage, reply, cit]() {
        bool cloud = false;
        *reply = ai_.chatQuery(q, passage, *cit, cloud);
      }, [this, reply, cit]() {
        store_.chatMessages().push_back({false, *reply, *cit});
        copilotScroll_ = std::max(0, static_cast<int>(store_.chatMessages().size()) - 3);
        navigateTo(ScreenId::Copilot);
      });
    });
    return true;
  }
  if (id == "reader:annotate") {
    openKeyboard("Annotate current passage", "", [this](const std::string& txt) {
      if (txt.empty()) return;
      store_.createOrUpdateNote("", "Reading Reflections",
                                "**Annotation:** " + txt + "\n\n> " + currentReadingPassage().substr(0, 180), true);
      showToast("Annotation saved to Notebook");
    });
    return true;
  }

  // Knowledge Graph
  if (id == "graph:zoom_in") {
    graphZoom_ = std::min(1.6f, graphZoom_ + 0.15f);
    triggerRedraw(RefreshHint::GrayPartial);
    return true;
  }
  if (id == "graph:zoom_out") {
    graphZoom_ = std::max(0.65f, graphZoom_ - 0.15f);
    triggerRedraw(RefreshHint::GrayPartial);
    return true;
  }
  if (id == "graph:toggle_drawer") {
    graphDrawerOpen_ = !graphDrawerOpen_;
    triggerRedraw(RefreshHint::GrayPartial);
    return true;
  }
  if (id == "graph:cit_prev") {
    if (graphCitPage_ > 0) --graphCitPage_;
    triggerRedraw(RefreshHint::GrayPartial);
    return true;
  }
  if (id == "graph:cit_next") {
    if (selectedNodeIdx_ >= 0 && selectedNodeIdx_ < static_cast<int>(store_.graphNodes().size())) {
      int nCits = static_cast<int>(store_.graphNodes()[selectedNodeIdx_].citations.size());
      if ((graphCitPage_ + 1) * 2 < nCits) ++graphCitPage_;
    }
    triggerRedraw(RefreshHint::GrayPartial);
    return true;
  }
  if (id == "graph:capture") {
    openKeyboard("Add concept to Knowledge Graph", "", [this](const std::string& conceptName) {
      if (conceptName.empty()) return;
      std::string parent = (selectedNodeIdx_ >= 0 && selectedNodeIdx_ < static_cast<int>(store_.graphNodes().size()))
                               ? store_.graphNodes()[selectedNodeIdx_].title
                               : "Gestalt Perception";
      store_.addOrConnectNode(conceptName, parent, {"Captured in Graph Explorer", "note", "reading-reflections", 0});
      selectedNodeIdx_ = static_cast<int>(store_.graphNodes().size()) - 1;
      graphCitPage_ = 0;
      showToast("Added node: " + conceptName);
    });
    return true;
  }
  if (id == "graph:delete_node") {
    if (selectedNodeIdx_ >= 0 && selectedNodeIdx_ < static_cast<int>(store_.graphNodes().size())) {
      store_.deleteGraphNode(static_cast<size_t>(selectedNodeIdx_));
      if (store_.graphNodes().empty()) {
        selectedNodeIdx_ = -1;
      } else {
        selectedNodeIdx_ = std::clamp(selectedNodeIdx_, 0, static_cast<int>(store_.graphNodes().size()) - 1);
      }
      graphCitPage_ = 0;
      showToast("Deleted concept node");
      triggerRedraw(RefreshHint::GrayPartial);
    }
    return true;
  }
  if (id.rfind("graph:node:", 0) == 0) {
    int idx = std::atoi(id.c_str() + 11);
    if (idx >= 0 && idx < static_cast<int>(store_.graphNodes().size())) {
      selectedNodeIdx_ = idx;
      graphCitPage_ = 0;
      triggerRedraw(RefreshHint::FastPartial);
    }
    return true;
  }
  if (id.rfind("graph:cit:", 0) == 0) {
    int idx = std::atoi(id.c_str() + 10);
    if (selectedNodeIdx_ >= 0 && selectedNodeIdx_ < static_cast<int>(store_.graphNodes().size())) {
      const auto& cits = store_.graphNodes()[selectedNodeIdx_].citations;
      if (idx >= 0 && idx < static_cast<int>(cits.size())) {
        const auto& c = cits[idx];
        if (c.kind == "book") openBook(c.target, c.chapterIndex);
        else if (c.kind == "note") openNote(c.target);
        else navigateTo(ScreenId::AudioPods);
      }
    }
    return true;
  }

  // Flashcards
  if (id == "fc:toggle_answer") {
    cardAnswerVisible_ = !cardAnswerVisible_;
    triggerRedraw(RefreshHint::FastPartial);
    return true;
  }
  if (id.rfind("fc:rate:", 0) == 0) {
    int rating = std::atoi(id.c_str() + 8);
    if (!store_.flashcards().empty()) {
      store_.reviewFlashcard(cardIdx_, rating);
      cardIdx_ = (cardIdx_ + 1) % store_.flashcards().size();
      cardAnswerVisible_ = false;
      triggerRedraw(RefreshHint::GrayPartial);
    }
    return true;
  }
  if (id == "fc:new_card") {
    openKeyboard("New Flashcard Question", "", [this](const std::string& q) {
      if (q.empty()) return;
      openKeyboard("Answer for new card", "", [this, q](const std::string& a) {
        store_.addFlashcard("CONCEPT: CUSTOM RECALL", q, a.empty() ? "Self-recall prompt" : a, "User Deck");
        cardIdx_ = store_.flashcards().size() - 1;
        cardAnswerVisible_ = true;
        showToast("Flashcard added");
      });
    });
    return true;
  }
  if (id == "fc:export") {
    store_.exportAnkiTsv();
    showToast("Exported Anki TSV to ClaraVault");
    return true;
  }
  if (id == "fc:delete") {
    if (cardIdx_ < store_.flashcards().size()) {
      store_.deleteFlashcard(cardIdx_);
      if (cardIdx_ >= store_.flashcards().size() && !store_.flashcards().empty()) {
        cardIdx_ = store_.flashcards().size() - 1;
      } else if (store_.flashcards().empty()) {
        cardIdx_ = 0;
      }
      cardAnswerVisible_ = false;
      showToast("Deleted flashcard");
      triggerRedraw(RefreshHint::GrayPartial);
    }
    return true;
  }

  // Daemon Console
  if (id == "daemon:cycle_model") {
    store_.cycleModelOrEngine();
    triggerRedraw(RefreshHint::GrayPartial);
    return true;
  }
  if (id == "daemon:sync") {
    int n = store_.syncVault();
    showToast("Synced " + std::to_string(n) + " items to ClaraVault");
    return true;
  }
  if (id == "daemon:eco") {
    store_.config().ecoEinkThrottle = !store_.config().ecoEinkThrottle;
    store_.saveConfig();
    triggerRedraw(RefreshHint::FastPartial);
    return true;
  }
  if (id == "daemon:chk_rag") {
    store_.config().localRagEnabled = !store_.config().localRagEnabled;
    store_.saveConfig();
    triggerRedraw(RefreshHint::FastPartial);
    return true;
  }
  if (id == "daemon:chk_ctx") {
    store_.config().autoContextualizer = !store_.config().autoContextualizer;
    store_.saveConfig();
    triggerRedraw(RefreshHint::FastPartial);
    return true;
  }
  if (id == "daemon:chk_audio") {
    store_.config().audioTranscriber = !store_.config().audioTranscriber;
    store_.saveConfig();
    triggerRedraw(RefreshHint::FastPartial);
    return true;
  }
  if (id == "daemon:chk_cloud") {
    store_.config().cloudSyncEnabled = !store_.config().cloudSyncEnabled;
    store_.saveConfig();
    triggerRedraw(RefreshHint::FastPartial);
    return true;
  }
  if (id == "daemon:temp") {
    float t = std::clamp(static_cast<float>(x - 68) / 430.0f, 0.0f, 1.0f);
    store_.config().temperature = std::round(t * 10.0f) / 10.0f;
    store_.saveConfig();
    triggerRedraw(RefreshHint::FastPartial);
    return true;
  }
  if (id == "daemon:ctx") {
    float t = std::clamp(static_cast<float>(x - 556) / 430.0f, 0.0f, 1.0f);
    int steps[4] = {1024, 2048, 4096, 8192};
    int idx = std::clamp(static_cast<int>(t * 3.99f), 0, 3);
    store_.config().contextWindow = steps[idx];
    store_.saveConfig();
    triggerRedraw(RefreshHint::FastPartial);
    return true;
  }
  if (id == "daemon:refresh") {
    platform_.getSystemInfo(true);
    store_.reloadNotes();
    store_.reloadTranscripts();
    showToast("Agent & RAG index refreshed");
    return true;
  }
  if (id == "daemon:logs") {
    logScroll_ = 0;
    navigateTo(ScreenId::LogConsole);
    return true;
  }
  if (id == "daemon:adv") {
    navigateTo(ScreenId::AdvancedSettings);
    return true;
  }

  // Library
  if (id.rfind("lib:filter:", 0) == 0) {
    libraryFilter_ = std::atoi(id.c_str() + 11);
    libraryPage_ = 0;
    triggerRedraw(RefreshHint::GrayPartial);
    return true;
  }
  if (id == "lib:prev") {
    if (libraryPage_ > 0) --libraryPage_;
    triggerRedraw(RefreshHint::GrayPartial);
    return true;
  }
  if (id == "lib:next") {
    size_t count = 0;
    for (const auto& b : library_.books()) {
      if (libraryFilter_ == 1 && b.isImageBook) continue;
      if (libraryFilter_ == 2 && !b.isImageBook) continue;
      ++count;
    }
    int maxPg = std::max(0, static_cast<int>((count + 3) / 4) - 1);
    if (libraryPage_ < maxPg) ++libraryPage_;
    triggerRedraw(RefreshHint::GrayPartial);
    return true;
  }
  if (id == "lib:rescan") {
    library_.rescan();
    libraryPage_ = 0;
    showToast("Rescanned library");
    return true;
  }
  if (id.rfind("lib:open:", 0) == 0) {
    openBook(id.substr(9));
    return true;
  }

  // Wi-Fi Transfer & Cloud OPDS
  if (id == "xfer:toggle") {
    if (fileDrop_.isRunning()) {
      fileDrop_.stop();
      showToast("Wi-Fi File Drop stopped");
    } else {
      fileDrop_.start(platform_.booksDir(), platform_.vaultDir(), 8080, platform_.appDir(), platform_.dataDir());
      showToast("Wi-Fi File Drop running on :8080");
    }
    triggerRedraw(RefreshHint::GrayPartial);
    return true;
  }
  if (id == "xfer:open_url") {
    std::string u = fileDrop_.consumeReceivedUrl();
    if (!u.empty()) {
      runAsync("Loading sent URL...", [this, u]() {
        browser_.navigate(platform_, u);
      }, [this]() {
        browserPage_ = 0;
        browserLinksOpen_ = false;
        navigateTo(ScreenId::Browser);
      });
    }
    return true;
  }
  if (id == "xfer:opds:standard" || id == "xfer:opds:gutenberg") {
    std::string feedUrl = (id == "xfer:opds:standard")
                              ? "https://standardebooks.org/feeds/opds/all"
                              : "https://www.gutenberg.org/ebooks/search.opds/?sort_order=downloads";
    auto entries = std::make_shared<std::vector<OpdsCatalogEntry>>();
    auto err = std::make_shared<std::string>();
    runAsync("Fetching cloud catalog...", [this, feedUrl, entries, err]() {
      *entries = OpdsClient::fetchFeed(platform_, feedUrl, *err);
    }, [this, entries, err]() {
      opdsEntries_ = std::move(*entries);
      opdsScroll_ = 0;
      opdsStatus_ = opdsEntries_.empty()
                        ? *err
                        : ("Loaded " + std::to_string(opdsEntries_.size()) + " cloud books");
    });
    return true;
  }
  if (id == "xfer:direct_url") {
    openKeyboard("Download Book URL (.epub/.cbz/.pdf)", "https://", [this](const std::string& url) {
      if (url.size() <= 8) return;
      auto saved = std::make_shared<std::string>();
      auto err = std::make_shared<std::string>();
      auto ok = std::make_shared<bool>(false);
      std::string dlDir = (fs::path(platform_.booksDir()) / "Downloads").string();
      runAsync("Downloading book...", [this, url, dlDir, saved, err, ok]() {
        *ok = OpdsClient::downloadBook(platform_, url, dlDir, *saved, *err);
      }, [this, saved, err, ok]() {
        if (*ok) {
          library_.rescan();
          showToast("Downloaded to Downloads/");
          for (const auto& b : library_.books()) {
            if (b.path == *saved) {
              openBook(b.id);
              return;
            }
          }
        } else {
          showToast(*err);
        }
      });
    }, true);
    return true;
  }
  if (id.rfind("xfer:dl:", 0) == 0) {
    size_t idx = static_cast<size_t>(std::atoi(id.c_str() + 8));
    if (idx < opdsEntries_.size()) {
      std::string dlUrl = opdsEntries_[idx].downloadUrl;
      std::string title = opdsEntries_[idx].title;
      auto saved = std::make_shared<std::string>();
      auto err = std::make_shared<std::string>();
      auto ok = std::make_shared<bool>(false);
      std::string dlDir = (fs::path(platform_.booksDir()) / "Downloads").string();
      runAsync("Downloading " + title + "...", [this, dlUrl, dlDir, saved, err, ok]() {
        *ok = OpdsClient::downloadBook(platform_, dlUrl, dlDir, *saved, *err);
      }, [this, saved, err, ok, title]() {
        if (*ok) {
          library_.rescan();
          showToast("Downloaded: " + title);
          for (const auto& b : library_.books()) {
            if (b.path == *saved) {
              openBook(b.id);
              return;
            }
          }
        } else {
          showToast(*err);
        }
      });
    }
    return true;
  }
  if (id == "xfer:opds_prev") {
    opdsScroll_ = std::max(0, opdsScroll_ - 3);
    triggerRedraw(RefreshHint::GrayPartial);
    return true;
  }
  if (id == "xfer:opds_next") {
    if (opdsScroll_ + 3 < static_cast<int>(opdsEntries_.size())) opdsScroll_ += 3;
    triggerRedraw(RefreshHint::GrayPartial);
    return true;
  }

  // Web Browser
  if (id == "web:back") {
    if (browser_.canBack()) {
      auto ok = std::make_shared<bool>(false);
      runAsync("Loading previous page...", [this, ok]() {
        *ok = browser_.back(platform_);
      }, [this, ok]() {
        if (*ok) {
          browserPage_ = 0;
          browserLinksOpen_ = false;
        } else {
          showToast(browser_.statusMsg());
        }
      });
    } else {
      handleHit("__back", x, y);
    }
    return true;
  }
  if (id == "web:reload") {
    runAsync("Reloading page...", [this]() {
      browser_.reload(platform_);
    }, [this]() {
      browserPage_ = 0;
    });
    return true;
  }
  if (id == "web:addr") {
    std::string initUrl = (browser_.currentPage().url == "clara://start") ? "" : browser_.currentPage().url;
    openKeyboard("Enter URL or search query", initUrl, [this](const std::string& q) {
      if (q.empty()) return;
      auto ok = std::make_shared<bool>(false);
      runAsync("Loading " + q + "...", [this, q, ok]() {
        *ok = browser_.navigate(platform_, q);
      }, [this, ok]() {
        if (*ok) {
          browserPage_ = 0;
          browserLinksOpen_ = false;
        } else {
          showToast(browser_.statusMsg());
        }
      });
    }, true);
    return true;
  }
  if (id == "web:links") {
    browserLinksOpen_ = !browserLinksOpen_;
    browserLinksScroll_ = 0;
    triggerRedraw(RefreshHint::GrayPartial);
    return true;
  }
  if (id == "web:prev") {
    if (browserPage_ > 0) --browserPage_;
    triggerRedraw(RefreshHint::GrayPartial);
    return true;
  }
  if (id == "web:next") {
    auto pages = browser_.paginate(fonts_, Canvas::WIDTH - 96, 940);
    if (browserPage_ + 1 < static_cast<int>(pages.size())) ++browserPage_;
    triggerRedraw(RefreshHint::GrayPartial);
    return true;
  }
  if (id == "web:save") {
    const auto& pg = browser_.currentPage();
    store_.createOrUpdateNote("", pg.title, "Source: " + pg.url + "\n\n" + pg.prose, false);
    showToast("Saved article to Notebook");
    return true;
  }
  if (id == "web:synth") {
    std::string title = browser_.currentPage().title;
    std::string prose = browser_.currentPage().prose;
    auto reply = std::make_shared<std::string>();
    auto cit = std::make_shared<std::string>();
    runAsync("✦ Summarizing web article...", [this, prose, reply, cit]() {
      bool cloud = false;
      *reply = ai_.chatQuery("Summarize this web article clearly", prose, *cit, cloud);
    }, [this, title, reply, cit]() {
      store_.chatMessages().push_back({true, "Summarize: " + title, ""});
      store_.chatMessages().push_back({false, *reply, *cit});
      copilotScroll_ = std::max(0, static_cast<int>(store_.chatMessages().size()) - 2);
      navigateTo(ScreenId::Copilot);
    });
    return true;
  }
  if (id.rfind("web:open_link:", 0) == 0) {
    size_t idx = static_cast<size_t>(std::atoi(id.c_str() + 14));
    const auto& links = browser_.currentPage().links;
    if (idx < links.size()) {
      std::string url = links[idx].url;
      auto ok = std::make_shared<bool>(false);
      runAsync("Opening link...", [this, url, ok]() {
        *ok = browser_.navigate(platform_, url);
      }, [this, ok]() {
        if (*ok) {
          browserPage_ = 0;
          browserLinksOpen_ = false;
        } else {
          showToast(browser_.statusMsg());
        }
      });
    }
    return true;
  }
  if (id == "web:links_up") {
    browserLinksScroll_ = std::max(0, browserLinksScroll_ - 5);
    triggerRedraw(RefreshHint::GrayPartial);
    return true;
  }
  if (id == "web:links_down") {
    if (browserLinksScroll_ + 5 < static_cast<int>(browser_.currentPage().links.size())) browserLinksScroll_ += 5;
    triggerRedraw(RefreshHint::GrayPartial);
    return true;
  }

  // Copilot
  if (id == "cop:prev") {
    if (copilotScroll_ > 0) --copilotScroll_;
    triggerRedraw(RefreshHint::GrayPartial);
    return true;
  }
  if (id == "cop:next") {
    if (copilotScroll_ + 2 < static_cast<int>(store_.chatMessages().size())) ++copilotScroll_;
    triggerRedraw(RefreshHint::GrayPartial);
    return true;
  }
  if (id == "cop:ask") {
    openKeyboard("Ask Clara AI Copilot", "", [this](const std::string& q) {
      if (q.empty()) return;
      store_.chatMessages().push_back({true, q, ""});
      std::string passage = currentReadingPassage();
      auto reply = std::make_shared<std::string>();
      auto cit = std::make_shared<std::string>();
      std::string label = (store_.config().aiMode == "gemini")
                              ? ("✦ Asking " + store_.config().geminiModel + "...")
                              : "✦ Searching Local RAG...";
      runAsync(label, [this, q, passage, reply, cit]() {
        bool cloud = false;
        *reply = ai_.chatQuery(q, passage, *cit, cloud);
      }, [this, reply, cit]() {
        store_.chatMessages().push_back({false, *reply, *cit});
        copilotScroll_ = std::max(0, static_cast<int>(store_.chatMessages().size()) - 2);
      });
    });
    return true;
  }
  if (id.rfind("cop:quick:", 0) == 0) {
    static const char* kQuick[3] = {
        "Summarize the primacy of the right hemisphere in Ch. 7",
        "Connect my current reading to Cognitive Architecture",
        "Generate active recall questions from this chapter",
    };
    int qi = std::atoi(id.c_str() + 10);
    if (qi >= 0 && qi < 3) {
      std::string q = kQuick[qi];
      store_.chatMessages().push_back({true, q, ""});
      std::string passage = currentReadingPassage();
      auto reply = std::make_shared<std::string>();
      auto cit = std::make_shared<std::string>();
      runAsync("✦ Thinking...", [this, q, passage, reply, cit]() {
        bool cloud = false;
        *reply = ai_.chatQuery(q, passage, *cit, cloud);
      }, [this, reply, cit]() {
        store_.chatMessages().push_back({false, *reply, *cit});
        copilotScroll_ = std::max(0, static_cast<int>(store_.chatMessages().size()) - 2);
      });
    }
    return true;
  }
  if (id == "cop:save_last" && !store_.chatMessages().empty()) {
    const auto& last = store_.chatMessages().back();
    store_.createOrUpdateNote("", "Copilot Insights", last.text, true);
    showToast("Saved reply to Notebook");
    return true;
  }

  // Notebook
  if (id.rfind("note:sel:", 0) == 0) {
    activeNoteId_ = id.substr(9);
    noteScroll_ = 0;
    triggerRedraw(RefreshHint::GrayPartial);
    return true;
  }
  if (id == "note:up") {
    noteScroll_ = std::max(0, noteScroll_ - 6);
    triggerRedraw(RefreshHint::GrayPartial);
    return true;
  }
  if (id == "note:down") {
    noteScroll_ += 6;
    triggerRedraw(RefreshHint::GrayPartial);
    return true;
  }
  if (id == "note:new") {
    openKeyboard("New Note Title", "", [this](const std::string& title) {
      if (title.empty()) return;
      openKeyboard("Write Markdown body (use [[Links]])", "", [this, title](const std::string& body) {
        activeNoteId_ = store_.createOrUpdateNote("", title, body, false);
        noteScroll_ = 0;
        showToast("Created note: " + title);
      });
    });
    return true;
  }
  if (id == "note:append") {
    if (auto* n = store_.findNoteById(activeNoteId_)) {
      std::string nid = n->id;
      std::string ntitle = n->title;
      openKeyboard("Append to " + ntitle, "", [this, nid, ntitle](const std::string& add) {
        if (add.empty()) return;
        store_.createOrUpdateNote(nid, ntitle, add, true);
        showToast("Appended to note");
      });
    }
    return true;
  }
  if (id == "note:delete") {
    if (!activeNoteId_.empty() && store_.deleteNote(activeNoteId_)) {
      activeNoteId_ = store_.notes().empty() ? "" : store_.notes().front().id;
      noteScroll_ = 0;
      showToast("Deleted note");
      triggerRedraw(RefreshHint::GrayPartial);
    }
    return true;
  }
  if (id.rfind("note:link:", 0) == 0) {
    std::string target = id.substr(10);
    for (size_t i = 0; i < store_.graphNodes().size(); ++i) {
      if (store_.graphNodes()[i].title == target) {
        selectedNodeIdx_ = static_cast<int>(i);
        graphCitPage_ = 0;
        navigateTo(ScreenId::KnowledgeGraph);
        return true;
      }
    }
    navigateTo(ScreenId::KnowledgeGraph);
    return true;
  }

  // Audio & Pods
  if (id.rfind("audio:sel:", 0) == 0) {
    size_t idx = static_cast<size_t>(std::atoi(id.c_str() + 10));
    if (idx < store_.transcripts().size()) {
      activeTranscriptIdx_ = idx;
      transcriptScroll_ = 0;
      triggerRedraw(RefreshHint::GrayPartial);
    }
    return true;
  }
  if (id == "audio:up") {
    transcriptScroll_ = std::max(0, transcriptScroll_ - 6);
    triggerRedraw(RefreshHint::GrayPartial);
    return true;
  }
  if (id == "audio:down") {
    transcriptScroll_ += 6;
    triggerRedraw(RefreshHint::GrayPartial);
    return true;
  }
  if (id == "audio:summarize" && activeTranscriptIdx_ < store_.transcripts().size()) {
    const auto& tr = store_.transcripts()[activeTranscriptIdx_];
    std::string title = tr.title;
    std::string body = tr.body;
    auto reply = std::make_shared<std::string>();
    auto cit = std::make_shared<std::string>();
    runAsync("✦ Summarizing transcript...", [this, body, reply, cit]() {
      bool cloud = false;
      *reply = ai_.chatQuery("Summarize key takeaways", body, *cit, cloud);
    }, [this, title, reply, cit]() {
      store_.chatMessages().push_back({true, "Summarize transcript: " + title, ""});
      store_.chatMessages().push_back({false, *reply, *cit});
      copilotScroll_ = std::max(0, static_cast<int>(store_.chatMessages().size()) - 2);
      navigateTo(ScreenId::Copilot);
    });
    return true;
  }
  if (id == "audio:cards" && activeTranscriptIdx_ < store_.transcripts().size()) {
    const auto& tr = store_.transcripts()[activeTranscriptIdx_];
    std::string title = tr.title;
    std::string body = tr.body;
    auto added = std::make_shared<int>(0);
    runAsync("✦ Generating flashcards...", [this, body, title, added]() {
      *added = ai_.generateFlashcardsFromPassage(body, title);
    }, [this, added]() {
      showToast("Created " + std::to_string(*added) + " flashcards from transcript");
    });
    return true;
  }
  if (id == "audio:delete" && activeTranscriptIdx_ < store_.transcripts().size()) {
    if (store_.deleteTranscript(activeTranscriptIdx_)) {
      if (activeTranscriptIdx_ >= store_.transcripts().size() && !store_.transcripts().empty()) {
        activeTranscriptIdx_ = store_.transcripts().size() - 1;
      } else if (store_.transcripts().empty()) {
        activeTranscriptIdx_ = 0;
      }
      transcriptScroll_ = 0;
      showToast("Deleted transcript");
      triggerRedraw(RefreshHint::GrayPartial);
    }
    return true;
  }

  // File Workspace
  if (id == "file:up") {
    fs::path p(currentDir_);
    if (p.has_parent_path() && currentDir_ != platform_.booksDir()) {
      currentDir_ = p.parent_path().string();
      fileScroll_ = 0;
      refreshDirListing();
      triggerRedraw(RefreshHint::GrayPartial);
    }
    return true;
  }
  if (id == "file:prev") {
    fileScroll_ = std::max(0, fileScroll_ - 9);
    triggerRedraw(RefreshHint::GrayPartial);
    return true;
  }
  if (id == "file:next") {
    if (fileScroll_ + 9 < static_cast<int>(dirEntries_.size())) fileScroll_ += 9;
    triggerRedraw(RefreshHint::GrayPartial);
    return true;
  }
  if (id.rfind("file:open:", 0) == 0) {
    int idx = std::atoi(id.c_str() + 10);
    if (idx >= 0 && idx < static_cast<int>(dirEntries_.size())) {
      fs::path target = fs::path(currentDir_) / dirEntries_[idx];
      if (dirIsDir_[idx]) {
        currentDir_ = target.string();
        fileScroll_ = 0;
        refreshDirListing();
        triggerRedraw(RefreshHint::GrayPartial);
      } else {
        std::string targetStr = target.string();
        for (const auto& b : library_.books()) {
          if (b.path == targetStr) {
            openBook(b.id);
            return true;
          }
        }
        showToast("File: " + dirEntries_[idx]);
      }
    }
    return true;
  }
  if (id.rfind("file:del:", 0) == 0) {
    int idx = std::atoi(id.c_str() + 9);
    if (idx >= 0 && idx < static_cast<int>(dirEntries_.size()) && !dirIsDir_[idx]) {
      std::string fname = dirEntries_[idx];
      fs::path target = fs::path(currentDir_) / fname;
      std::string tStr = target.string();
      bool protectedPath = (tStr.find(".kobo") != std::string::npos ||
                            tStr.find(".adds") != std::string::npos ||
                            tStr.find("/extensions") != std::string::npos ||
                            tStr.find("\\extensions") != std::string::npos ||
                            tStr.find("/koreader") != std::string::npos ||
                            tStr.find("\\koreader") != std::string::npos ||
                            tStr.find("/system") != std::string::npos ||
                            tStr.find("\\system") != std::string::npos ||
                            tStr.find("/mrpackages") != std::string::npos ||
                            tStr.find("\\mrpackages") != std::string::npos ||
                            tStr.find("/libkh") != std::string::npos ||
                            tStr.find("\\libkh") != std::string::npos ||
                            tStr.find("/mesquito") != std::string::npos ||
                            tStr.find("\\mesquito") != std::string::npos ||
                            tStr.find("/clara") != std::string::npos ||
                            tStr.find("\\clara") != std::string::npos ||
                            fname == "jb" ||
                            fname == "jb.sh" ||
                            fname == "patchedUks.sqsh" ||
                            fname == "gemini_api_key.txt");
      std::error_code ec;
      if (!protectedPath && fs::is_regular_file(target, ec) && fs::remove(target, ec)) {
        refreshDirListing();
        store_.reloadNotes();
        store_.reloadTranscripts();
        library_.rescan();
        showToast("Deleted " + fname);
        triggerRedraw(RefreshHint::GrayPartial);
      } else {
        showToast("Cannot delete protected file");
      }
    }
    return true;
  }

  // Advanced Settings & Logs
  if (id == "adv:tab:0") { advTab_ = 0; confirmClearDemo_ = false; triggerRedraw(RefreshHint::GrayPartial); return true; }
  if (id == "adv:tab:1") { advTab_ = 1; confirmClearDemo_ = false; triggerRedraw(RefreshHint::GrayPartial); return true; }
  if (id == "adv:ui_scale") { stepUiFontScale(1, true); return true; }
  if (id == "adv:ui_font") { cycleUiFontFamily(); return true; }
  if (id == "adv:reader_font") { cycleReaderFontFamily(); return true; }
  if (id == "adv:time") { overlay_ = OverlayId::TimeSettings; triggerRedraw(RefreshHint::GrayPartial); return true; }
  if (id == "adv:ai_ctx") { toggleBookAiContext(); return true; }
  if (id == "adv:sample_book") {
    store_.config().hideSampleBook = !store_.config().hideSampleBook;
    store_.saveConfig();
    library_.setIncludeSampleBook(!store_.config().hideSampleBook);
    library_.rescan();
    if (!library_.findById(activeBookId_) && !library_.books().empty()) {
      activeBookId_ = library_.books().front().id;
    }
    showToast(store_.config().hideSampleBook ? "Built-in sample book hidden" : "Built-in sample book shown");
    triggerRedraw(RefreshHint::GrayPartial);
    return true;
  }
  if (id == "adv:clear_demo") {
    if (!confirmClearDemo_) {
      confirmClearDemo_ = true;
      showToast("Tap Confirm to delete notes, graph, cards & transcripts");
      triggerRedraw(RefreshHint::FastPartial);
    } else {
      store_.clearGeneratedData();
      library_.setIncludeSampleBook(false);
      library_.rescan();
      activeNoteId_.clear();
      noteScroll_ = 0;
      selectedNodeIdx_ = -1;
      graphCitPage_ = 0;
      cardIdx_ = 0;
      activeTranscriptIdx_ = 0;
      transcriptScroll_ = 0;
      if (!library_.books().empty()) {
        activeBookId_ = library_.books().front().id;
      } else {
        activeBookId_.clear();
      }
      confirmClearDemo_ = false;
      showToast("Cleared generated & demo data");
      triggerRedraw(RefreshHint::FullFlash);
    }
    return true;
  }
  if (id == "adv:wifi") {
    bool cur = platform_.getSystemInfo(false).wifiConnected;
    platform_.setWifiEnabled(!cur);
    showToast(!cur ? "Enabling Wi-Fi..." : "Disabling Wi-Fi...");
    return true;
  }
  if (id == "adv:apikey") {
    openKeyboard("Enter Gemini API Key", "", [this](const std::string& key) {
      if (!key.empty()) {
        store_.saveGeminiApiKey(key);
        showToast("Gemini API key saved");
      }
    });
    return true;
  }
  if (id == "adv:ota_github") {
    if (!otaAvailableRelease_.found) {
      auto checked = std::make_shared<GithubReleaseInfo>();
      auto httpOk = std::make_shared<bool>(false);
      auto statusCode = std::make_shared<int>(0);
      runAsync("✦ Checking GitHub Releases...", [this, checked, httpOk, statusCode]() {
        std::string body;
        *httpOk = platform_.httpGet(kGithubReleasesApiUrl, *statusCode, body, 30);
        if (!*httpOk || *statusCode != 200) {
          checked->error = "Check failed (HTTP " + std::to_string(*statusCode) + ")";
          return;
        }
        *checked = parseGithubReleasesJson(body,
                                           kOtaChannelSuffix,
                                           kOtaPreferredZip,
                                           kOtaPreferredBin,
                                           kOtaShaFile);
      }, [this, checked, httpOk, statusCode]() {
        if (!*httpOk || !checked->found) {
          otaAvailableRelease_ = {};
          otaCheckStatus_ = checked->error.empty()
                                ? ("Check failed (HTTP " + std::to_string(*statusCode) + ")")
                                : checked->error;
          showToast(otaCheckStatus_);
          return;
        }
        if (compareVersions(checked->version, kClaraVersion) > 0) {
          otaAvailableRelease_ = *checked;
          char szBuf[32];
          std::snprintf(szBuf, sizeof(szBuf), "%.1f",
                        static_cast<double>(checked->assetSize) / (1024.0 * 1024.0));
          otaCheckStatus_ = "New: " + checked->tag + " (" + szBuf + " MB) — tap Install";
          showToast("✦ Update " + checked->tag + " ready — tap Install");
        } else {
          otaAvailableRelease_ = {};
          otaCheckStatus_ = "Up to date (latest: " + checked->tag + ")";
          showToast("Clara AIOS is up to date (" + checked->tag + ")");
        }
      });
    } else {
      GithubReleaseInfo rel = otaAvailableRelease_;
      auto res = std::make_shared<OtaResult>();
      std::string tmpPath = (fs::path(platform_.dataDir()) / "ota_download.tmp").string();
      runAsync("✦ Downloading " + rel.tag + "...", [this, rel, tmpPath, res]() {
        // Release installs are only allowed with a published checksum: the SHA256SUMS
        // asset must exist and list this exact asset, or nothing is downloaded.
        if (rel.sha256Url.empty()) {
          res->message = std::string("Release has no ") + kOtaShaFile + " — not installing";
          return;
        }
        std::string expectedSha;
        int shaSt = 0;
        std::string shaBody;
        if (!platform_.httpGet(rel.sha256Url, shaSt, shaBody, 30) || shaSt != 200) {
          res->message = "Checksum download failed (HTTP " + std::to_string(shaSt) + ")";
          return;
        }
        expectedSha = extractSha256ForAsset(shaBody, rel.assetName);
        if (expectedSha.size() != 64) {
          res->message = rel.assetName + " missing from " + kOtaShaFile + " — not installing";
          return;
        }
        int st = 0;
        if (!platform_.httpDownloadToFile(rel.downloadUrl, tmpPath, st, 300)) {
          res->message = "Download failed (HTTP " + std::to_string(st) + ")";
          return;
        }
        std::ifstream ifs(tmpPath, std::ios::binary);
        std::string bytes((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        ifs.close();
        std::error_code ec;
        fs::remove(tmpPath, ec);
        if (rel.assetSize > 0 && bytes.size() != rel.assetSize) {
          res->message = "Download incomplete (" + std::to_string(bytes.size()) + " of " +
                         std::to_string(rel.assetSize) + " bytes)";
          return;
        }
        *res = applyOtaPayload(platform_.appDir(),
                               reinterpret_cast<const uint8_t*>(bytes.data()),
                               bytes.size(),
                               expectedSha);
      }, [this, rel, res]() {
        if (res->ok) {
          library_.saveProgress();
          store_.saveConfig();
          fileDrop_.stop();
          showToast("✦ Updated to " + rel.tag + " — Restarting...");
          restartRequested_ = true;
          exitRequested_ = true;
        } else {
          otaAvailableRelease_ = {};
          otaCheckStatus_ = res->message;
          showToast(res->message);
        }
      });
    }
    return true;
  }
  if (id == "adv:ota_pull") {
    openKeyboard("OTA Update URL (clara-ota.zip or clara-aios)", "http://", [this](const std::string& url) {
      if (url.size() <= 7) return;
      auto res = std::make_shared<OtaResult>();
      std::string tmpPath = (fs::path(platform_.dataDir()) / "ota_download.tmp").string();
      runAsync("✦ Downloading OTA update...", [this, url, tmpPath, res]() {
        int st = 0;
        if (!platform_.httpDownloadToFile(url, tmpPath, st, 90)) {
          res->message = "Download failed (HTTP " + std::to_string(st) + ")";
          return;
        }
        std::ifstream ifs(tmpPath, std::ios::binary);
        std::string bytes((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        ifs.close();
        std::error_code ec;
        fs::remove(tmpPath, ec);
        *res = applyOtaPayload(platform_.appDir(),
                               reinterpret_cast<const uint8_t*>(bytes.data()),
                               bytes.size());
      }, [this, res]() {
        if (res->ok) {
          library_.saveProgress();
          store_.saveConfig();
          fileDrop_.stop();
          showToast("✦ OTA Installed — Restarting...");
          restartRequested_ = true;
          exitRequested_ = true;
        } else {
          showToast(res->message);
        }
      });
    }, true);
    return true;
  }
  if (id == "adv:refresh_prof") {
    auto& prof = store_.config().refreshProfile;
    if (prof == "balanced") prof = "fast";
    else if (prof == "fast") prof = "quality";
    else prof = "balanced";
    store_.saveConfig();
    triggerRedraw(RefreshHint::FastPartial);
    return true;
  }
  if (id == "adv:full_refresh") {
    triggerRedraw(RefreshHint::FullFlash);
    return true;
  }
  if (id == "adv:sleep") {
    enterSleepMode();
    return true;
  }
  if (id == "adv:exit_kobo") {
    exitRequested_ = true;
    return true;
  }
  if (id == "log:up") {
    logScroll_ = std::max(0, logScroll_ - 10);
    triggerRedraw(RefreshHint::GrayPartial);
    return true;
  }
  if (id == "log:down") {
    logScroll_ += 10;
    triggerRedraw(RefreshHint::GrayPartial);
    return true;
  }

  return false;
}

void App::refreshVibeApps() {
  vibeApps_ = VibeRuntime::listApps(platform_.dataDir());
}

void App::openVibeSetup(const std::string& appId) {
  VibeAppManifest m;
  if (!VibeRuntime::loadManifest(platform_.dataDir(), appId, m)) {
    showToast("App not found: " + appId);
    return;
  }
  setupManifest_ = m;
  setupConfigDraft_ = VibeRuntime::loadConfig(platform_.dataDir(), appId);
  setupSecretsDraft_ = VibeRuntime::loadSecrets(platform_.dataDir(), appId);
  navigateTo(ScreenId::VibeAppSetup);
}

void App::openVibeApp(const std::string& appId, bool allowPreviewSkip) {
  VibeAppManifest m;
  if (!VibeRuntime::loadManifest(platform_.dataDir(), appId, m)) {
    showToast("App not found: " + appId);
    return;
  }
  auto cfg = VibeRuntime::loadConfig(platform_.dataDir(), appId);
  auto sec = VibeRuntime::loadSecrets(platform_.dataDir(), appId);
  if (!allowPreviewSkip && VibeRuntime::hasMissingRequiredFields(m, cfg, sec)) {
    openVibeSetup(appId);
    return;
  }
  activeVibeAppId_ = m.id;
  vibeRuntime_.loadApp(platform_.dataDir(), m.id);
  vibePartialTicks_ = 0;
  lastVibeFetchMs_ = platform_.monotonicMs();
  navigateTo(ScreenId::VibeAppRun);
#if !defined(CLARA_HOST_PREVIEW)
  if (!VibeRuntime::hasMissingRequiredFields(m, cfg, sec) &&
      platform_.getSystemInfo(false).wifiConnected) {
    triggerVibeFetch(true);
  }
#endif
}

void App::triggerVibeFetch(bool quiet) {
  if (activeVibeAppId_.empty() || asyncBusy_.load()) return;
  std::string appName = vibeRuntime_.manifest().name.empty() ? activeVibeAppId_ : vibeRuntime_.manifest().name;
  runAsync(quiet ? ("↻ Updating " + appName + "...") : ("↻ Syncing " + appName + "..."), [this]() {
    vibeRuntime_.runFetch();
  }, [this, quiet]() {
    lastVibeFetchMs_ = platform_.monotonicMs();
    std::string t = vibeRuntime_.consumeToast();
    if (!t.empty()) showToast(t);
    else if (!quiet && vibeRuntime_.lastError().empty()) showToast("Synced live data");
    ++vibePartialTicks_;
    RefreshHint h = (vibePartialTicks_ >= 6) ? RefreshHint::FullFlash : RefreshHint::GrayPartial;
    if (vibePartialTicks_ >= 6) vibePartialTicks_ = 0;
    triggerRedraw(h);
  });
}

void App::startVibeGenerate(const std::string& prompt) {
  if (prompt.empty() || asyncBusy_.load()) return;
  lastVibeError_.clear();
  auto res = std::make_shared<VibeGenerateResult>();
  runAsync("✦ Gemini is designing & building your app...", [this, prompt, res]() {
    *res = VibeStudio::generateApp(ai_, fonts_, platform_.dataDir(), prompt);
  }, [this, res]() {
    refreshVibeApps();
    if (!res->ok) {
      lastVibeError_ = res->error;
      platform_.log("[VIBE] Build error: " + res->error);
      showToast("Build failed — see details above");
      navigateTo(ScreenId::VibeStudio);
      return;
    }
    std::string note = "Built " + res->appName;
    if (res->repairAttempts > 0) note += " (auto-healed)";
    showToast(note);
    openVibeApp(res->appId, false);
  });
}

void App::startVibeRefine(const std::string& appId, const std::string& instruction) {
  if (appId.empty() || instruction.empty() || asyncBusy_.load()) return;
  lastVibeError_.clear();
  auto res = std::make_shared<VibeGenerateResult>();
  runAsync("✦ Gemini is refining app design...", [this, appId, instruction, res]() {
    *res = VibeStudio::refineApp(ai_, fonts_, platform_.dataDir(), appId, instruction);
  }, [this, res]() {
    refreshVibeApps();
    if (!res->ok) {
      lastVibeError_ = res->error;
      platform_.log("[VIBE] Refine error: " + res->error);
      showToast("Refine failed: " + res->error);
      triggerRedraw(RefreshHint::GrayPartial);
      return;
    }
    showToast("Refined " + res->appName + "!");
    openVibeApp(res->appId, true);
  });
}

}  // namespace clara
