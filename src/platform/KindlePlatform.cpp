#include "net/OtaUpdater.h"
#include "net/Sntp.h"
#include "platform/Platform.h"
#include "platform/WifiSignal.h"

#include <arpa/inet.h>
#include <dirent.h>
#include <eink/mxcfb-kindle.h>
#include <errno.h>
#include <fbink.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <linux/input.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <vector>

namespace clara {

namespace {

constexpr int TOUCH_TAP_SLOP_PX = 64;
constexpr int TOUCH_SWIPE_MIN_PX = 90;
constexpr uint64_t TOUCH_SWIPE_MAX_MS = 700;
constexpr uint64_t TOUCH_LONG_PRESS_MS = 750;
constexpr uint64_t POWER_EXIT_HOLD_MS = 1800;
// After a power-button or cover event, powerd normally starts the screensaver on its own.
// If it hasn't said so within this window, ask powerd to sleep ourselves.
constexpr uint64_t NATIVE_SLEEP_FALLBACK_MS = 1500;

constexpr const char* kBacklightPath = "/sys/class/backlight/max77696-bl/brightness";
constexpr const char* kBatteryCapPath = "/sys/devices/system/wario_battery/wario_battery0/battery_capacity";
constexpr const char* kChargingPath = "/sys/devices/system/wario_charger/wario_charger0/charging";

float clamp01(float v) { return std::max(0.0f, std::min(1.0f, v)); }

bool pathExists(const std::string& path) {
  struct stat st {};
  return ::stat(path.c_str(), &st) == 0;
}

bool readTrimmedFile(const std::string& path, std::string& out) {
  FILE* f = std::fopen(path.c_str(), "r");
  if (!f) return false;
  char buf[256] = {};
  const size_t n = std::fread(buf, 1, sizeof(buf) - 1, f);
  std::fclose(f);
  buf[n] = '\0';
  size_t len = std::strlen(buf);
  while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r' || buf[len - 1] == ' ' || buf[len - 1] == '\t')) {
    buf[--len] = '\0';
  }
  out.assign(buf, len);
  return true;
}

bool readIntFile(const std::string& path, int64_t& valueOut) {
  std::string s;
  if (!readTrimmedFile(path, s) || s.empty()) return false;
  char* endPtr = nullptr;
  const long long val = std::strtoll(s.c_str(), &endPtr, 10);
  if (endPtr == s.c_str()) return false;
  valueOut = static_cast<int64_t>(val);
  return true;
}

bool writeSysfsInt(const char* path, int val) {
  FILE* f = std::fopen(path, "w");
  if (!f) return false;
  std::fprintf(f, "%d\n", val);
  std::fclose(f);
  return true;
}

std::string trimWhitespace(std::string s) {
  while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ' || s.back() == '\t')) {
    s.pop_back();
  }
  size_t b = 0;
  while (b < s.size() && (s[b] == ' ' || s[b] == '\t' || s[b] == '\r' || s[b] == '\n')) {
    ++b;
  }
  return s.substr(b);
}

std::string shellQuote(const std::string& value) {
  std::string out = "'";
  for (char c : value) {
    if (c == '\'')
      out += "'\\''";
    else
      out += c;
  }
  out += "'";
  return out;
}

bool runCommandQuiet(const std::vector<const char*>& args, int timeoutMs = 3000) {
  if (args.empty() || !args[0]) return false;
  std::vector<char*> argvMutable;
  argvMutable.reserve(args.size() + 1);
  for (const char* s : args) argvMutable.push_back(const_cast<char*>(s));
  argvMutable.push_back(nullptr);

  const pid_t pid = ::fork();
  if (pid < 0) return false;
  if (pid == 0) {
    const int devNull = ::open("/dev/null", O_WRONLY);
    if (devNull >= 0) {
      ::dup2(devNull, STDOUT_FILENO);
      ::dup2(devNull, STDERR_FILENO);
      if (devNull > STDERR_FILENO) ::close(devNull);
    }
    ::execvp(argvMutable[0], argvMutable.data());
    _exit(127);
  }
  int status = 0;
  int elapsed = 0;
  while (elapsed < timeoutMs) {
    pid_t wr = ::waitpid(pid, &status, WNOHANG);
    if (wr == pid) {
      return WIFEXITED(status) && WEXITSTATUS(status) == 0;
    }
    if (wr < 0) {
      if (errno == EINTR) continue;
      return false;
    }
    ::usleep(20000);
    elapsed += 20;
  }
  ::kill(pid, SIGKILL);
  ::waitpid(pid, &status, 0);
  return false;
}

bool runCommandCapture(const std::vector<const char*>& args, std::string& outputOut, int timeoutMs = 3000) {
  outputOut.clear();
  if (args.empty() || !args[0]) return false;
  std::vector<char*> argvMutable;
  argvMutable.reserve(args.size() + 1);
  for (const char* s : args) argvMutable.push_back(const_cast<char*>(s));
  argvMutable.push_back(nullptr);

  int pipefd[2] = {-1, -1};
  if (::pipe(pipefd) != 0) return false;
  const pid_t pid = ::fork();
  if (pid < 0) {
    ::close(pipefd[0]);
    ::close(pipefd[1]);
    return false;
  }
  if (pid == 0) {
    ::close(pipefd[0]);
    ::dup2(pipefd[1], STDOUT_FILENO);
    ::close(pipefd[1]);
    const int devNull = ::open("/dev/null", O_WRONLY);
    if (devNull >= 0) {
      ::dup2(devNull, STDERR_FILENO);
      if (devNull > STDERR_FILENO) ::close(devNull);
    }
    ::execvp(argvMutable[0], argvMutable.data());
    _exit(127);
  }
  ::close(pipefd[1]);
  const int flags = ::fcntl(pipefd[0], F_GETFL, 0);
  if (flags >= 0) ::fcntl(pipefd[0], F_SETFL, flags | O_NONBLOCK);

  char buf[512];
  int elapsed = 0;
  bool exited = false;
  int status = 0;
  while (elapsed < timeoutMs) {
    struct pollfd pfd {pipefd[0], POLLIN, 0};
    ::poll(&pfd, 1, 50);
    ssize_t n = 0;
    while ((n = ::read(pipefd[0], buf, sizeof(buf))) > 0) {
      outputOut.append(buf, static_cast<size_t>(n));
    }
    pid_t wr = ::waitpid(pid, &status, WNOHANG);
    if (wr == pid) {
      exited = true;
      break;
    }
    elapsed += 50;
  }
  ssize_t n = 0;
  while ((n = ::read(pipefd[0], buf, sizeof(buf))) > 0) {
    outputOut.append(buf, static_cast<size_t>(n));
  }
  ::close(pipefd[0]);
  if (!exited) {
    ::kill(pid, SIGKILL);
    ::waitpid(pid, &status, 0);
    return false;
  }
  return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

bool testBit(const unsigned long* bits, int bit) {
  constexpr int kBitsPerLong = static_cast<int>(sizeof(unsigned long) * 8);
  return (bits[bit / kBitsPerLong] >> (bit % kBitsPerLong)) & 1UL;
}

// True when an evdev node reports a power key, sleep key or lid switch.
bool deviceHasSleepKeys(int fd) {
  constexpr size_t kLongs = (KEY_MAX / (sizeof(unsigned long) * 8)) + 1;
  unsigned long keyBits[kLongs] = {};
  if (::ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keyBits)), keyBits) >= 0) {
    if (testBit(keyBits, KEY_POWER)) return true;
#ifdef KEY_SLEEP
    if (testBit(keyBits, KEY_SLEEP)) return true;
#endif
  }
  constexpr size_t kSwLongs = (SW_MAX / (sizeof(unsigned long) * 8)) + 1;
  unsigned long swBits[kSwLongs] = {};
  if (::ioctl(fd, EVIOCGBIT(EV_SW, sizeof(swBits)), swBits) >= 0) {
    if (testBit(swBits, SW_LID)) return true;
  }
  return false;
}

bool lipcSetInt(const char* target, const char* prop, int value) {
  std::string valStr = std::to_string(value);
  return runCommandQuiet({"lipc-set-prop", "-i", target, prop, valStr.c_str()}, 2500);
}

bool lipcGetStr(const char* target, const char* prop, std::string& out) {
  std::string raw;
  if (!runCommandCapture({"lipc-get-prop", target, prop}, raw, 2500)) {
    return false;
  }
  out = trimWhitespace(raw);
  return !out.empty();
}

bool lipcGetInt(const char* target, const char* prop, int& out) {
  std::string s;
  if (!lipcGetStr(target, prop, s)) return false;
  char* endPtr = nullptr;
  long val = std::strtol(s.c_str(), &endPtr, 10);
  if (endPtr == s.c_str()) return false;
  out = static_cast<int>(val);
  return true;
}

std::string resolveCurlBinary() {
  if (pathExists("/var/tmp/curl")) return "/var/tmp/curl";
  if (pathExists("/tmp/curl")) return "/tmp/curl";
  if (pathExists("/usr/bin/curl")) return "/usr/bin/curl";
  return "curl";
}

}  // namespace

class KindlePlatform final : public Platform {
 public:
  bool init() override;
  void shutdown() override;
  void present(const uint8_t* grayBuf, Rect dirty, RefreshHint hint) override;
  InputEvent pollEvent(int timeoutMs) override;
  SystemInfo getSystemInfo(bool forceRefresh) override;
  void setFrontlight(int brightness, int warmth, bool on) override;
  void setWifiEnabled(bool on) override;
  void enterSleep() override;
  bool setSystemTime(int64_t epoch) override {
    struct timeval tv {};
    tv.tv_sec = static_cast<time_t>(epoch);
    if (::settimeofday(&tv, nullptr) != 0) {
      log(std::string("[CLOCK] settimeofday failed: ") + std::strerror(errno));
      return false;
    }
    // Save to the hardware clock too, or the change is lost on reboot.
    if (!runCommandQuiet({"hwclock", "-u", "-w"}, 3000)) log("[CLOCK] hwclock write failed");
    return true;
  }
  bool fetchNetworkTime(int64_t& epochOut) override { return fetchInternetTime(epochOut); }
  bool httpPostJson(const std::string& url,
                    const std::vector<std::pair<std::string, std::string>>& headers,
                    const std::string& body,
                    int& statusOut,
                    std::string& respBodyOut,
                    int timeoutSec) override;
  bool httpGet(const std::string& url,
               int& statusOut,
               std::string& respBodyOut,
               int timeoutSec) override;
  bool httpDownloadToFile(const std::string& url,
                          const std::string& dstPath,
                          int& statusOut,
                          int timeoutSec) override;
  void log(const std::string& msg) override;
  uint64_t monotonicMs() const override;
  std::string fontsDir() const override;
  std::string dataDir() const override;
  std::string booksDir() const override;
  std::string vaultDir() const override;
  std::string appDir() const override;
  std::string logFilePath() const override;

 private:
  struct InputFd {
    int fd = -1;
    bool isTouch = false;
    bool isKeys = false;
    bool grabbed = false;
  };

  int fbfd_ = -1;
  uint8_t* fbPtr_ = nullptr;
  size_t fbSize_ = 0;
  FBInkConfig fbinkCfg_{};
  FBInkState fbinkState_{};
  bool fbReady_ = false;
  uint32_t origRota_ = KEEP_CURRENT_ROTATE;
  int partialSinceFlash_ = 0;
  std::vector<uint8_t> prevBuf_;
  bool hasPrevBuf_ = false;

  std::vector<InputFd> inputFds_;
  int touchMinX_ = 0;
  int touchMaxX_ = Canvas::WIDTH - 1;   // 1071 (PW3 portrait native)
  int touchMinY_ = 0;
  int touchMaxY_ = Canvas::HEIGHT - 1;  // 1447 (PW3 portrait native)

  // evdev touch state (MT Protocol B, MT Protocol A, and single-touch)
  int currentSlot_ = 0;
  int slotTrackingId_[4] = {-1, -1, -1, -1};
  int slotX_[4] = {};
  int slotY_[4] = {};
  bool hasMtSlotB_ = false;
  bool hasMtProtoA_ = false;
  bool mtProtoASawReport_ = false;
  int mtProtoACurX_ = 0;
  int mtProtoACurY_ = 0;
  int mtProtoAFirstX_ = 0;
  int mtProtoAFirstY_ = 0;
  bool singleTouchDown_ = false;
  int singleTouchX_ = 0;
  int singleTouchY_ = 0;

  bool touchDown_ = false;
  bool movedBeyondSlop_ = false;
  bool longPressFired_ = false;
  bool dragging_ = false;
  int startX_ = 0;
  int startY_ = 0;
  int curX_ = 0;
  int curY_ = 0;
  uint64_t touchDownAt_ = 0;

  bool powerDown_ = false;
  bool keysLogged_ = false;
  bool coverClosed_ = false;
  bool powerExitSent_ = false;
  uint64_t powerDownAt_ = 0;

  int savedFlIntensity_ = -1;
  int savedSysfsBl_ = -1;
  int curBrightness_ = 35;
  int curWarmth_ = 0;
  bool curFrontlightOn_ = true;

  std::string wifiIface_ = "wlan0";
  SystemInfo cachedSys_{};
  uint64_t lastSysRefreshMs_ = 0;

  std::vector<InputEvent> pendingEvents_;

  // powerd event listener (lipc-wait-event child). powerd owns the power button and the
  // cover sensor on Kindle: it reports goingToScreenSaver / outOfScreenSaver here.
  pid_t powerdListenerPid_ = -1;
  int powerdListenerFd_ = -1;
  std::string powerdLineBuf_;
  bool powerdSleeping_ = false;           // powerd entered screensaver on its own
  uint64_t nativeSleepFallbackAt_ = 0;    // when to sleep ourselves if powerd stays silent

  void startPowerdListener();
  void stopPowerdListener();
  // Reads complete lines from the listener; returns events seen ("goingToScreenSaver", ...).
  std::vector<std::string> readPowerdEvents();
  void handlePowerdEventsWhileAwake();
  void requestNativeSleepOrFallback(uint64_t now);
  void fallbackSleepUntilKey(bool frontlightWasOn);

  void openInputs(bool includeTouch = true);
  void closeInputs();
  void drainInputEvents();
  void queryTouchBounds(int fd);
  void rawToScreen(int rawX, int rawY, int& sx, int& sy) const;
  void processTouchEvent(const struct input_event& ev);
  void processKeyEvent(const struct input_event& ev);
  void handleTouchSync();
  void blitRect(const uint8_t* grayBuf, int top, int left, int width, int height);
};

uint64_t KindlePlatform::monotonicMs() const {
  struct timespec ts {};
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return static_cast<uint64_t>(ts.tv_sec) * 1000ull + static_cast<uint64_t>(ts.tv_nsec / 1000000ull);
}

void KindlePlatform::log(const std::string& msg) {
  std::fprintf(stderr, "%s\n", msg.c_str());
  std::fflush(stderr);
}

std::string KindlePlatform::fontsDir() const {
  const char* env = std::getenv("CLARA_FONTS_DIR");
  return (env && env[0]) ? std::string(env) : "/mnt/us/clara/fonts";
}

std::string KindlePlatform::dataDir() const {
  const char* env = std::getenv("CLARA_DATA_DIR");
  return (env && env[0]) ? std::string(env) : "/mnt/us/.clara";
}

std::string KindlePlatform::booksDir() const {
  const char* env = std::getenv("CLARA_BOOKS_DIR");
  return (env && env[0]) ? std::string(env) : "/mnt/us";
}

std::string KindlePlatform::vaultDir() const {
  const char* env = std::getenv("CLARA_VAULT_DIR");
  return (env && env[0]) ? std::string(env) : "/mnt/us/ClaraVault";
}

std::string KindlePlatform::appDir() const {
  const char* env = std::getenv("CLARA_APP_DIR");
  return (env && env[0]) ? std::string(env) : "/mnt/us/clara";
}

std::string KindlePlatform::logFilePath() const {
  return "/mnt/us/clara/clara.log";
}

bool KindlePlatform::init() {
  if (fbReady_) return true;

  fbinkCfg_ = {};
  fbinkCfg_.is_quiet = true;
  fbinkCfg_.wfm_mode = WFM_GC16;
  fbinkCfg_.is_flashing = false;
  fbinkCfg_.dithering_mode = HWD_PASSTHROUGH;

  fbfd_ = fbink_open();
  if (fbfd_ < 0) {
    log("[CLARA] fbink_open failed");
    return false;
  }
  if (fbink_init(fbfd_, &fbinkCfg_) != EXIT_SUCCESS) {
    log("[CLARA] fbink_init failed");
    fbink_close(fbfd_);
    fbfd_ = -1;
    return false;
  }
  fbink_get_state(&fbinkCfg_, &fbinkState_);
  if (fbinkState_.view_width > fbinkState_.view_height) {
    origRota_ = fbinkState_.current_rota;
    if (fbink_set_fb_info(fbfd_, fbink_rota_canonical_to_native(FB_ROTATE_UR),
                          KEEP_CURRENT_BITDEPTH, KEEP_CURRENT_GRAYSCALE, &fbinkCfg_) >= 0) {
      fbink_get_state(&fbinkCfg_, &fbinkState_);
    }
  }
  fbPtr_ = fbink_get_fb_pointer(fbfd_, &fbSize_);
  if (!fbPtr_) {
    log("[CLARA] fbink_get_fb_pointer failed");
    fbink_close(fbfd_);
    fbfd_ = -1;
    return false;
  }

  uint32_t scheme = UPDATE_SCHEME_QUEUE_AND_MERGE;
  int schemeRc = ::ioctl(fbfd_, MXCFB_SET_UPDATE_SCHEME, &scheme);
  fbReady_ = true;

  std::fprintf(stderr,
               "[CLARA] Kindle display ready: %ux%u (stride=%u bpp=%u inv=%d device=%s queue_merge=%d)\n",
               fbinkState_.view_width, fbinkState_.view_height,
               fbinkState_.scanline_stride, fbinkState_.bpp,
               fbinkState_.inverted_grayscale ? 1 : 0,
               fbinkState_.device_name, schemeRc);

  openInputs(true);
  startPowerdListener();

  int flLvl = -1;
  int64_t sysfsBl = -1;
  const bool gotLipc = lipcGetInt("com.lab126.powerd", "flIntensity", flLvl);
  const bool gotSysfs = readIntFile(kBacklightPath, sysfsBl);
  if (gotLipc) {
    savedFlIntensity_ = std::clamp(flLvl, 0, 24);
    curBrightness_ = std::clamp((savedFlIntensity_ * 100 + 12) / 24, 0, 100);
  }
  if (gotSysfs) {
    savedSysfsBl_ = static_cast<int>(sysfsBl);
    curFrontlightOn_ = (savedSysfsBl_ > 0);
  } else if (gotLipc) {
    curFrontlightOn_ = (savedFlIntensity_ > 0);
  }
  curWarmth_ = 0;

  getSystemInfo(true);
  return true;
}

void KindlePlatform::shutdown() {
  if (savedFlIntensity_ >= 0) {
    lipcSetInt("com.lab126.powerd", "flIntensity", savedFlIntensity_);
  }
  if (savedSysfsBl_ == 0) {
    writeSysfsInt(kBacklightPath, 0);
  }

  closeInputs();
  stopPowerdListener();

  if (fbfd_ >= 0) {
    if (origRota_ != KEEP_CURRENT_ROTATE) {
      fbink_set_fb_info(fbfd_, origRota_, KEEP_CURRENT_BITDEPTH, KEEP_CURRENT_GRAYSCALE, &fbinkCfg_);
      origRota_ = KEEP_CURRENT_ROTATE;
    }
    fbink_close(fbfd_);
    fbfd_ = -1;
  }
  fbPtr_ = nullptr;
  fbReady_ = false;
}

void KindlePlatform::blitRect(const uint8_t* grayBuf, int top, int left, int width, int height) {
  const uint32_t stride = fbinkState_.scanline_stride;
  const uint8_t bpp = fbinkState_.bpp;
  const bool hwInvert = fbinkState_.inverted_grayscale;

  if (bpp == 8) {
    for (int ky = top; ky < top + height; ++ky) {
      const uint8_t* src = grayBuf + static_cast<size_t>(ky) * Canvas::WIDTH;
      uint8_t* dst = fbPtr_ + static_cast<size_t>(ky) * stride;
      if (!hwInvert) {
        std::memcpy(dst + left, src + left, static_cast<size_t>(width));
      } else {
        for (int kx = left; kx < left + width; ++kx) {
          dst[kx] = static_cast<uint8_t>(255u - src[kx]);
        }
      }
    }
    return;
  }

  if (bpp == 16) {
    for (int ky = top; ky < top + height; ++ky) {
      const uint8_t* src = grayBuf + static_cast<size_t>(ky) * Canvas::WIDTH;
      auto* dst = reinterpret_cast<uint16_t*>(fbPtr_ + static_cast<size_t>(ky) * stride);
      for (int kx = left; kx < left + width; ++kx) {
        const uint8_t g = hwInvert ? static_cast<uint8_t>(255u - src[kx]) : src[kx];
        dst[kx] = static_cast<uint16_t>(((g & 0xF8u) << 8) | ((g & 0xFCu) << 3) | (g >> 3));
      }
    }
    return;
  }

  if (bpp == 32) {
    for (int ky = top; ky < top + height; ++ky) {
      const uint8_t* src = grayBuf + static_cast<size_t>(ky) * Canvas::WIDTH;
      auto* dst = reinterpret_cast<uint32_t*>(fbPtr_ + static_cast<size_t>(ky) * stride);
      for (int kx = left; kx < left + width; ++kx) {
        const uint8_t g = hwInvert ? static_cast<uint8_t>(255u - src[kx]) : src[kx];
        dst[kx] = 0xFF000000u | (static_cast<uint32_t>(g) * 0x00010101u);
      }
    }
  }
}

void KindlePlatform::present(const uint8_t* grayBuf, Rect /*dirty*/, RefreshHint hint) {
  if (!fbReady_ || !fbPtr_ || !grayBuf) return;

  const int viewW = static_cast<int>(std::min<uint32_t>(fbinkState_.view_width, Canvas::WIDTH));
  const int viewH = static_cast<int>(std::min<uint32_t>(fbinkState_.view_height, Canvas::HEIGHT));
  if (viewW <= 0 || viewH <= 0) return;

  const size_t totalBytes = static_cast<size_t>(Canvas::WIDTH) * Canvas::HEIGHT;
  if (prevBuf_.size() != totalBytes) {
    prevBuf_.assign(totalBytes, 0xFF);
    hasPrevBuf_ = false;
  }

  bool doFlash = !hasPrevBuf_ || (hint == RefreshHint::FullFlash) || (partialSinceFlash_ >= 6);

  int dirtyTop = viewH;
  int dirtyLeft = viewW;
  int dirtyBottom = -1;
  int dirtyRight = -1;
  // DU only drives pixels to pure black or white. A pixel whose new value is a
  // gray (anti-aliased text edges, the gray input box behind a deleted letter)
  // is left as it was, so erased letters and old cursors stay on screen.
  bool targetsBiLevel = true;

  if (doFlash) {
    dirtyLeft = 0;
    dirtyTop = 0;
    dirtyRight = viewW - 1;
    dirtyBottom = viewH - 1;
  } else {
    for (int ky = 0; ky < viewH; ++ky) {
      const uint8_t* curRow = grayBuf + static_cast<size_t>(ky) * Canvas::WIDTH;
      const uint8_t* prevRow = prevBuf_.data() + static_cast<size_t>(ky) * Canvas::WIDTH;
      if (std::memcmp(curRow, prevRow, static_cast<size_t>(viewW)) == 0) continue;
      if (ky < dirtyTop) dirtyTop = ky;
      if (ky > dirtyBottom) dirtyBottom = ky;
      for (int kx = 0; kx < viewW; ++kx) {
        if (curRow[kx] != prevRow[kx]) {
          if (kx < dirtyLeft) dirtyLeft = kx;
          if (kx > dirtyRight) dirtyRight = kx;
          if (curRow[kx] != 0x00 && curRow[kx] != 0xFF) targetsBiLevel = false;
        }
      }
    }
    if (dirtyBottom < dirtyTop || dirtyRight < dirtyLeft) {
      return;  // 0 changed pixels
    }
  }

  int left = std::max(0, (dirtyLeft - 2) & ~1);
  int top = std::max(0, dirtyTop - 2);
  int right = std::min(viewW, ((dirtyRight + 3) + 1) & ~1);
  int bottom = std::min(viewH, dirtyBottom + 3);
  int w = std::max(2, right - left);
  int h = std::max(2, bottom - top);

  blitRect(grayBuf, top, left, w, h);
  std::memcpy(prevBuf_.data(), grayBuf, totalBytes);
  hasPrevBuf_ = true;

  float areaRatio = static_cast<float>(w * h) / static_cast<float>(viewW * viewH);
  FBInkConfig cfg = fbinkCfg_;
  cfg.dithering_mode = HWD_PASSTHROUGH;
  if (doFlash) {
    cfg.wfm_mode = WFM_GC16;
    cfg.is_flashing = true;
    partialSinceFlash_ = 0;
  } else if (hint == RefreshHint::FastPartial && areaRatio < 0.18f && targetsBiLevel) {
    cfg.wfm_mode = WFM_DU;
    cfg.is_flashing = false;
  } else {
    cfg.wfm_mode = WFM_REAGL;
    cfg.is_flashing = false;
    // Small fast updates (typing, toggles) don't count toward the periodic
    // full flash, so the screen doesn't flash every few keystrokes.
    if (!(hint == RefreshHint::FastPartial && areaRatio < 0.18f)) ++partialSinceFlash_;
  }

  fbink_refresh(fbfd_, static_cast<uint32_t>(top), static_cast<uint32_t>(left),
                static_cast<uint32_t>(w), static_cast<uint32_t>(h), &cfg);
}

void KindlePlatform::queryTouchBounds(int fd) {
  struct input_absinfo absX {};
  struct input_absinfo absY {};
  if (::ioctl(fd, EVIOCGABS(ABS_MT_POSITION_X), &absX) == 0 && absX.maximum > absX.minimum) {
    touchMinX_ = absX.minimum;
    touchMaxX_ = absX.maximum;
  } else if (::ioctl(fd, EVIOCGABS(ABS_X), &absX) == 0 && absX.maximum > absX.minimum) {
    touchMinX_ = absX.minimum;
    touchMaxX_ = absX.maximum;
  }
  if (::ioctl(fd, EVIOCGABS(ABS_MT_POSITION_Y), &absY) == 0 && absY.maximum > absY.minimum) {
    touchMinY_ = absY.minimum;
    touchMaxY_ = absY.maximum;
  } else if (::ioctl(fd, EVIOCGABS(ABS_Y), &absY) == 0 && absY.maximum > absY.minimum) {
    touchMinY_ = absY.minimum;
    touchMaxY_ = absY.maximum;
  }
  std::fprintf(stderr, "[CLARA] Kindle touch bounds: X=[%d..%d] Y=[%d..%d]\n",
               touchMinX_, touchMaxX_, touchMinY_, touchMaxY_);
}

void KindlePlatform::openInputs(bool includeTouch) {
  if (!inputFds_.empty()) return;
  const unsigned short mask = (includeTouch ? INPUT_TOUCHSCREEN : 0) |
                              INPUT_POWER_BUTTON | INPUT_SLEEP_COVER;
  size_t devCount = 0;
  FBInkInputDevice* devs = fbink_input_scan(mask, 0, NO_RECAP, &devCount);
  if (devs) {
    for (size_t i = 0; i < devCount; ++i) {
      if (devs[i].matched && devs[i].fd >= 0) {
        const bool isTouch = (devs[i].type & INPUT_TOUCHSCREEN) != 0;
        // A grabbed touch node that also carries the power key would hide it from powerd,
        // so read its keys ourselves too.
        const bool isKeys = (devs[i].type & (INPUT_POWER_BUTTON | INPUT_SLEEP_COVER)) != 0 ||
                            deviceHasSleepKeys(devs[i].fd);
        bool grabbed = false;
        if (isTouch) {
          grabbed = (::ioctl(devs[i].fd, EVIOCGRAB, 1) == 0);
          queryTouchBounds(devs[i].fd);
          std::fprintf(stderr, "[CLARA] Opened touch %s (grab=%d)\n", devs[i].path, grabbed ? 1 : 0);
        }
        inputFds_.push_back({devs[i].fd, isTouch, isKeys, grabbed});
      } else if (devs[i].fd >= 0) {
        ::close(devs[i].fd);
      }
    }
    std::free(devs);
  }
  // FBInk's scan can miss the PW3 power button. Probe every event node for KEY_POWER / lid.
  const bool haveKeys = std::any_of(inputFds_.begin(), inputFds_.end(), [](const InputFd& e) { return e.isKeys; });
  if (!haveKeys) {
    for (int i = 0; i < 16; ++i) {
      const std::string path = "/dev/input/event" + std::to_string(i);
      int fd = ::open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
      if (fd < 0) continue;
      bool already = false;
      struct stat stNew {};
      if (::fstat(fd, &stNew) == 0) {
        for (const auto& e : inputFds_) {
          struct stat stOld {};
          if (e.fd >= 0 && ::fstat(e.fd, &stOld) == 0 && stOld.st_rdev == stNew.st_rdev) already = true;
        }
      }
      char name[128] = {};
      ::ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name);
      const bool keys = !already && deviceHasSleepKeys(fd);
      if (!keysLogged_) {
        std::fprintf(stderr, "[CLARA] Input %s \"%s\" power/lid=%d%s\n", path.c_str(), name, keys ? 1 : 0,
                     already ? " (touch)" : "");
      }
      if (keys) {
        inputFds_.push_back({fd, false, true, false});
      } else {
        ::close(fd);
      }
    }
    keysLogged_ = true;
  }
  if (inputFds_.empty()) {
    int fd0 = ::open("/dev/input/event0", O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd0 >= 0) inputFds_.push_back({fd0, false, true, false});
    if (includeTouch) {
      int fd1 = ::open("/dev/input/event1", O_RDONLY | O_NONBLOCK | O_CLOEXEC);
      if (fd1 >= 0) {
        bool grabbed = (::ioctl(fd1, EVIOCGRAB, 1) == 0);
        inputFds_.push_back({fd1, true, false, grabbed});
        queryTouchBounds(fd1);
        std::fprintf(stderr, "[CLARA] Opened fallback touch /dev/input/event1 (grab=%d)\n", grabbed ? 1 : 0);
      }
    }
  }
}

void KindlePlatform::closeInputs() {
  for (auto& e : inputFds_) {
    if (e.fd >= 0) {
      if (e.isTouch && e.grabbed) {
        ::ioctl(e.fd, EVIOCGRAB, 0);
        e.grabbed = false;
      }
      ::close(e.fd);
      e.fd = -1;
    }
  }
  inputFds_.clear();
}

void KindlePlatform::drainInputEvents() {
  struct input_event ev {};
  for (const auto& entry : inputFds_) {
    if (entry.fd >= 0) {
      while (::read(entry.fd, &ev, sizeof(ev)) == static_cast<ssize_t>(sizeof(ev))) {}
    }
  }
}

void KindlePlatform::rawToScreen(int rawX, int rawY, int& sx, int& sy) const {
  const float spanX = static_cast<float>(std::max(1, touchMaxX_ - touchMinX_));
  const float spanY = static_cast<float>(std::max(1, touchMaxY_ - touchMinY_));
  const float nx = clamp01(static_cast<float>(rawX - touchMinX_) / spanX);
  const float ny = clamp01(static_cast<float>(rawY - touchMinY_) / spanY);
  // Kindle PW3 touch panel is portrait-native (no 90-degree swap/invert)
  sx = std::clamp(static_cast<int>(nx * (Canvas::WIDTH - 1) + 0.5f), 0, Canvas::WIDTH - 1);
  sy = std::clamp(static_cast<int>(ny * (Canvas::HEIGHT - 1) + 0.5f), 0, Canvas::HEIGHT - 1);
}

void KindlePlatform::handleTouchSync() {
  bool active = false;
  int rx = 0;
  int ry = 0;
  if (hasMtSlotB_) {
    if (slotTrackingId_[0] >= 0) {
      active = true;
      rx = slotX_[0];
      ry = slotY_[0];
    }
  } else if (hasMtProtoA_) {
    active = mtProtoASawReport_;
    rx = mtProtoAFirstX_;
    ry = mtProtoAFirstY_;
    mtProtoASawReport_ = false;
  } else {
    active = singleTouchDown_;
    rx = singleTouchX_;
    ry = singleTouchY_;
  }

  const uint64_t now = monotonicMs();
  if (active) {
    int sx = 0, sy = 0;
    rawToScreen(rx, ry, sx, sy);
    if (!touchDown_) {
      touchDown_ = true;
      movedBeyondSlop_ = false;
      longPressFired_ = false;
      dragging_ = false;
      startX_ = sx;
      startY_ = sy;
      curX_ = sx;
      curY_ = sy;
      touchDownAt_ = now;
    } else {
      curX_ = sx;
      curY_ = sy;
      int dx = std::abs(curX_ - startX_);
      int dy = std::abs(curY_ - startY_);
      if (dx > TOUCH_TAP_SLOP_PX || dy > TOUCH_TAP_SLOP_PX) {
        movedBeyondSlop_ = true;
        dragging_ = true;
        InputEvent ev;
        ev.type = InputEvent::DragMove;
        ev.x = curX_;
        ev.y = curY_;
        ev.startX = startX_;
        ev.startY = startY_;
        ev.endX = curX_;
        ev.endY = curY_;
        bool replaced = false;
        for (auto& queued : pendingEvents_) {
          if (queued.type == InputEvent::DragMove) {
            queued = ev;
            replaced = true;
            break;
          }
        }
        if (!replaced) pendingEvents_.push_back(ev);
      }
    }
  } else if (touchDown_) {
    touchDown_ = false;
    uint64_t held = now - touchDownAt_;
    int dx = curX_ - startX_;
    int dy = curY_ - startY_;
    if (longPressFired_) {
      // A drag that began with a long press selects text; say where it stopped.
      if (dragging_) {
        InputEvent ev;
        ev.type = InputEvent::DragEnd;
        ev.x = ev.endX = curX_;
        ev.y = ev.endY = curY_;
        ev.startX = startX_;
        ev.startY = startY_;
        pendingEvents_.push_back(ev);
      }
    } else if (held <= TOUCH_SWIPE_MAX_MS &&
               (std::abs(dx) >= TOUCH_SWIPE_MIN_PX || std::abs(dy) >= TOUCH_SWIPE_MIN_PX)) {
      InputEvent ev;
      if (std::abs(dx) > std::abs(dy)) {
        ev.type = (dx > 0) ? InputEvent::SwipeRight : InputEvent::SwipeLeft;
      } else {
        ev.type = (dy > 0) ? InputEvent::SwipeDown : InputEvent::SwipeUp;
      }
      ev.x = curX_;
      ev.y = curY_;
      ev.startX = startX_;
      ev.startY = startY_;
      ev.endX = curX_;
      ev.endY = curY_;
      pendingEvents_.push_back(ev);
    } else if (dragging_) {
      InputEvent ev;
      ev.type = InputEvent::DragEnd;
      ev.x = curX_;
      ev.y = curY_;
      ev.startX = startX_;
      ev.startY = startY_;
      ev.endX = curX_;
      ev.endY = curY_;
      pendingEvents_.push_back(ev);
    } else if (!movedBeyondSlop_) {
      InputEvent ev;
      ev.type = InputEvent::Tap;
      ev.x = startX_;
      ev.y = startY_;
      ev.startX = startX_;
      ev.startY = startY_;
      ev.endX = startX_;
      ev.endY = startY_;
      pendingEvents_.push_back(ev);
    }
    dragging_ = false;
  }
}

void KindlePlatform::processTouchEvent(const struct input_event& ev) {
  if (ev.type == EV_ABS) {
    switch (ev.code) {
      case ABS_MT_SLOT:
        hasMtSlotB_ = true;
        if (ev.value >= 0 && ev.value < 4) currentSlot_ = ev.value;
        break;
      case ABS_MT_TRACKING_ID:
        hasMtSlotB_ = true;
        if (currentSlot_ >= 0 && currentSlot_ < 4) slotTrackingId_[currentSlot_] = ev.value;
        break;
      case ABS_MT_POSITION_X:
        if (hasMtSlotB_) {
          if (currentSlot_ >= 0 && currentSlot_ < 4) slotX_[currentSlot_] = ev.value;
        } else {
          mtProtoACurX_ = ev.value;
          singleTouchX_ = ev.value;
        }
        break;
      case ABS_MT_POSITION_Y:
        if (hasMtSlotB_) {
          if (currentSlot_ >= 0 && currentSlot_ < 4) slotY_[currentSlot_] = ev.value;
        } else {
          mtProtoACurY_ = ev.value;
          singleTouchY_ = ev.value;
        }
        break;
      case ABS_X:
        singleTouchX_ = ev.value;
        break;
      case ABS_Y:
        singleTouchY_ = ev.value;
        break;
      default:
        break;
    }
  } else if (ev.type == EV_KEY && ev.code == BTN_TOUCH) {
    singleTouchDown_ = (ev.value != 0);
  } else if (ev.type == EV_SYN) {
    if (ev.code == SYN_MT_REPORT && !hasMtSlotB_) {
      hasMtProtoA_ = true;
      if (!mtProtoASawReport_) {
        mtProtoAFirstX_ = mtProtoACurX_;
        mtProtoAFirstY_ = mtProtoACurY_;
        mtProtoASawReport_ = true;
      }
    } else if (ev.code == SYN_REPORT) {
      handleTouchSync();
    }
  }
}

void KindlePlatform::processKeyEvent(const struct input_event& ev) {
  const uint64_t now = monotonicMs();
  if (ev.type == EV_KEY) {
    if (ev.code == KEY_POWER) {
      if (ev.value != 2) log(std::string("[SLEEP] Power key ") + (ev.value ? "down" : "up"));
      if (ev.value == 1 && !powerDown_) {
        powerDown_ = true;
        powerDownAt_ = now;
        powerExitSent_ = false;
      } else if (ev.value == 0 && powerDown_) {
        powerDown_ = false;
        if (!powerExitSent_) requestNativeSleepOrFallback(now);
      }
    } else if (ev.code == KEY_F1 || ev.code == KEY_H
#ifdef KEY_SLEEP
               || ev.code == KEY_SLEEP
#endif
    ) {
      if (ev.value == 1 && !coverClosed_) {
        coverClosed_ = true;
        requestNativeSleepOrFallback(now);
      } else if (ev.value == 0) {
        coverClosed_ = false;
      }
    }
  } else if (ev.type == EV_SW && ev.code == SW_LID) {
    bool nextClosed = (ev.value != 0);
    if (nextClosed && !coverClosed_) {
      requestNativeSleepOrFallback(now);
    }
    coverClosed_ = nextClosed;
  }
}

InputEvent KindlePlatform::pollEvent(int timeoutMs) {
  if (!pendingEvents_.empty()) {
    InputEvent ev = pendingEvents_.front();
    pendingEvents_.erase(pendingEvents_.begin());
    return ev;
  }

  openInputs(true);

  int effectiveTimeout = timeoutMs;
  if (touchDown_ || powerDown_ || nativeSleepFallbackAt_ != 0) {
    effectiveTimeout = std::min(timeoutMs, 35);
  }

  struct pollfd pfds[9];
  nfds_t count = 0;
  for (const auto& entry : inputFds_) {
    if (entry.fd >= 0 && count < 8) {
      pfds[count++] = {entry.fd, POLLIN, 0};
    }
  }
  if (powerdListenerFd_ >= 0) {
    pfds[count++] = {powerdListenerFd_, POLLIN, 0};
  }

  if (count > 0) {
    int rc = ::poll(pfds, count, effectiveTimeout);
    if (rc > 0) {
      handlePowerdEventsWhileAwake();
      struct input_event ev {};
      for (const auto& entry : inputFds_) {
        if (entry.fd < 0) continue;
        while (::read(entry.fd, &ev, sizeof(ev)) == static_cast<ssize_t>(sizeof(ev))) {
          if (entry.isTouch) processTouchEvent(ev);
          if (entry.isKeys) processKeyEvent(ev);
        }
      }
    }
  } else if (effectiveTimeout > 0) {
    ::usleep(static_cast<useconds_t>(effectiveTimeout) * 1000u);
  }

  const uint64_t now = monotonicMs();
  if (touchDown_ && !movedBeyondSlop_ && !longPressFired_ &&
      (now - touchDownAt_) >= TOUCH_LONG_PRESS_MS) {
    longPressFired_ = true;
    InputEvent ev;
    ev.type = InputEvent::LongPress;
    ev.x = startX_;
    ev.y = startY_;
    ev.startX = startX_;
    ev.startY = startY_;
    pendingEvents_.push_back(ev);
  }

  if (powerDown_ && !powerExitSent_ && (now - powerDownAt_) >= POWER_EXIT_HOLD_MS) {
    powerExitSent_ = true;
    nativeSleepFallbackAt_ = 0;
    InputEvent ev;
    ev.type = InputEvent::PowerLongExit;
    pendingEvents_.push_back(ev);
  }

  if (nativeSleepFallbackAt_ != 0 && now >= nativeSleepFallbackAt_) {
    // powerd didn't react to the button/cover: sleep through the app instead.
    nativeSleepFallbackAt_ = 0;
    log("[SLEEP] powerd did not start the screensaver; requesting sleep from the app");
    InputEvent ev;
    ev.type = InputEvent::PowerShort;
    pendingEvents_.push_back(ev);
  }

  if (!pendingEvents_.empty()) {
    InputEvent ev = pendingEvents_.front();
    pendingEvents_.erase(pendingEvents_.begin());
    return ev;
  }
  return InputEvent{};
}

SystemInfo KindlePlatform::getSystemInfo(bool forceRefresh) {
  const uint64_t now = monotonicMs();
  if (!forceRefresh && lastSysRefreshMs_ > 0 && (now - lastSysRefreshMs_) < 2500) {
    return cachedSys_;
  }
  lastSysRefreshMs_ = now;

  SystemInfo info = cachedSys_;
  info.frontlightBrightness = curBrightness_;
  info.frontlightWarmth = 0;
  info.frontlightOn = curFrontlightOn_;

  // Battery percentage (PW3 wario sysfs with LIPC fallback)
  int64_t cap = 0;
  int lipcCap = 0;
  if (readIntFile(kBatteryCapPath, cap)) {
    info.batteryPct = std::clamp(static_cast<int>(cap), 0, 100);
  } else if (lipcGetInt("com.lab126.powerd", "battLevel", lipcCap)) {
    info.batteryPct = std::clamp(lipcCap, 0, 100);
  }

  // Charging / USB state
  int64_t chg = 0;
  int lipcChg = 0;
  if (readIntFile(kChargingPath, chg)) {
    info.charging = (chg != 0);
  } else if (lipcGetInt("com.lab126.powerd", "isCharging", lipcChg)) {
    info.charging = (lipcChg != 0);
  }
  info.usbConnected = info.charging;

  // RAM (/proc/meminfo)
  FILE* mf = std::fopen("/proc/meminfo", "r");
  if (mf) {
    char line[128];
    long memTotalKb = 0;
    long memAvailKb = 0;
    long memFreeKb = 0;
    while (std::fgets(line, sizeof(line), mf)) {
      long v = 0;
      if (std::sscanf(line, "MemTotal: %ld kB", &v) == 1) memTotalKb = v;
      else if (std::sscanf(line, "MemAvailable: %ld kB", &v) == 1) memAvailKb = v;
      else if (std::sscanf(line, "MemFree: %ld kB", &v) == 1) memFreeKb = v;
    }
    std::fclose(mf);
    if (memTotalKb > 0) {
      long avail = (memAvailKb > 0) ? memAvailKb : memFreeKb;
      info.ramTotalMb = static_cast<int>(memTotalKb / 1024);
      info.ramUsedMb = std::max(1, static_cast<int>((memTotalKb - avail) / 1024));
    }
  }

  // Storage (/mnt/us)
  struct statvfs sv {};
  if (::statvfs("/mnt/us", &sv) == 0 && sv.f_blocks > 0) {
    double totalBytes = static_cast<double>(sv.f_blocks) * static_cast<double>(sv.f_frsize);
    double freeBytes = static_cast<double>(sv.f_bavail) * static_cast<double>(sv.f_frsize);
    double gb = 1024.0 * 1024.0 * 1024.0;
    info.storageTotalGb = static_cast<float>(totalBytes / gb);
    info.storageUsedGb = static_cast<float>(std::max(0.0, totalBytes - freeBytes) / gb);
  }

  // Time
  time_t t = ::time(nullptr);
  struct tm lt {};
  if (::localtime_r(&t, &lt)) {
    char tbuf[32];
    std::strftime(tbuf, sizeof(tbuf), "%I:%M %p", &lt);
    if (tbuf[0] == '0') info.timeStr = std::string(tbuf + 1);
    else info.timeStr = tbuf;
    char dbuf[32];
    std::strftime(dbuf, sizeof(dbuf), "%a, %b %d", &lt);
    info.dateStr = dbuf;
  }

  // Wi-Fi IP
  info.wifiConnected = false;
  info.ipAddr.clear();
  struct ifaddrs* ifaddr = nullptr;
  if (::getifaddrs(&ifaddr) == 0 && ifaddr) {
    for (struct ifaddrs* ifa = ifaddr; ifa != nullptr; ifa = ifa->ifa_next) {
      if (!ifa->ifa_name || std::strcmp(ifa->ifa_name, "lo") == 0) continue;
      if ((ifa->ifa_flags & IFF_LOOPBACK) != 0) continue;
      if (ifa->ifa_addr && ifa->ifa_addr->sa_family == AF_INET &&
          (ifa->ifa_flags & (IFF_UP | IFF_RUNNING)) == (IFF_UP | IFF_RUNNING)) {
        const auto* sin = reinterpret_cast<const struct sockaddr_in*>(ifa->ifa_addr);
        char ipBuf[INET_ADDRSTRLEN] = {};
        if (::inet_ntop(AF_INET, &sin->sin_addr, ipBuf, sizeof(ipBuf))) {
          info.wifiConnected = true;
          info.ipAddr = ipBuf;
          wifiIface_ = ifa->ifa_name;
          break;
        }
      }
    }
    ::freeifaddrs(ifaddr);
  }

  if (info.wifiConnected) {
    std::string out;
    if (runCommandCapture({"iwgetid", "-r"}, out, 1500)) {
      std::string ssid = trimWhitespace(out);
      info.wifiSsid = ssid.empty() ? "Wi-Fi" : ssid;
    } else if (runCommandCapture({"wpa_cli", "-i", wifiIface_.c_str(), "status"}, out, 1500)) {
      std::istringstream iss(out);
      std::string line;
      info.wifiSsid = "Wi-Fi";
      while (std::getline(iss, line)) {
        if (line.rfind("ssid=", 0) == 0) {
          std::string val = trimWhitespace(line.substr(5));
          if (!val.empty()) info.wifiSsid = val;
          break;
        }
      }
    } else if (lipcGetStr("com.lab126.wifid", "currentEssid", out)) {
      info.wifiSsid = out;
    } else {
      info.wifiSsid = "Wi-Fi";
    }
  } else {
    info.wifiSsid = "Offline";
  }

  // Wi-Fi signal strength for the status bar (cheap /proc read first).
  info.wifiBars = -1;
  info.wifiRssiDbm = 0;
  if (info.wifiConnected) {
    WifiSignalSample sig = parseProcNetWireless(readProcNetWireless(), wifiIface_);
    if (sig.levelDbm < 0) info.wifiRssiDbm = sig.levelDbm;
    info.wifiBars = wifiBarsFromSample(sig);
    if (info.wifiBars < 0) {
      std::string pollOut;
      if (runCommandCapture({"wpa_cli", "-i", wifiIface_.c_str(), "signal_poll"}, pollOut, 1500)) {
        int rssi = parseWpaSignalPollRssi(pollOut);
        if (rssi < 0) {
          info.wifiRssiDbm = rssi;
          info.wifiBars = wifiBarsFromDbm(rssi);
        }
      }
    }
  }

  cachedSys_ = info;
  return cachedSys_;
}

void KindlePlatform::setFrontlight(int brightness, int /*warmth*/, bool on) {
  curBrightness_ = std::clamp(brightness, 0, 100);
  curWarmth_ = 0;  // PW3 has no warm/amber LED
  curFrontlightOn_ = on;

  if (!on || curBrightness_ == 0) {
    lipcSetInt("com.lab126.powerd", "flIntensity", 0);
    // PW3 quirk (canTurnFrontlightOff = no): LIPC 0 still glows dimly, so zero sysfs too
    writeSysfsInt(kBacklightPath, 0);
  } else {
    int lvl = std::clamp((curBrightness_ * 24 + 50) / 100, 1, 24);
    lipcSetInt("com.lab126.powerd", "flIntensity", lvl);
  }
  lastSysRefreshMs_ = 0;
}

void KindlePlatform::setWifiEnabled(bool on) {
  if (on) {
    lipcSetInt("com.lab126.cmd", "wirelessEnable", 1);
    lipcSetInt("com.lab126.wifid", "enable", 1);
    log("[WIFI] Requested Kindle Wi-Fi ON via LIPC");
  } else {
    lipcSetInt("com.lab126.wifid", "enable", 0);
    lipcSetInt("com.lab126.cmd", "wirelessEnable", 0);
    log("[WIFI] Requested Kindle Wi-Fi OFF via LIPC");
  }
  lastSysRefreshMs_ = 0;
}

void KindlePlatform::startPowerdListener() {
  if (powerdListenerFd_ >= 0) return;
  int pipefd[2] = {-1, -1};
  if (::pipe(pipefd) != 0) return;
  const pid_t parent = ::getpid();
  const pid_t pid = ::fork();
  if (pid < 0) {
    ::close(pipefd[0]);
    ::close(pipefd[1]);
    return;
  }
  if (pid == 0) {
    // Die with the app so a crash never leaves a stray listener behind.
    ::prctl(PR_SET_PDEATHSIG, SIGTERM);
    if (::getppid() != parent) _exit(0);
    ::close(pipefd[0]);
    ::dup2(pipefd[1], STDOUT_FILENO);
    ::close(pipefd[1]);
    const int devNull = ::open("/dev/null", O_WRONLY);
    if (devNull >= 0) {
      ::dup2(devNull, STDERR_FILENO);
      if (devNull > STDERR_FILENO) ::close(devNull);
    }
    ::execlp("lipc-wait-event", "lipc-wait-event", "-m", "-s", "0", "com.lab126.powerd",
             "goingToScreenSaver,outOfScreenSaver,readyToSuspend,wakeupFromSuspend",
             static_cast<char*>(nullptr));
    _exit(127);
  }
  ::close(pipefd[1]);
  const int flags = ::fcntl(pipefd[0], F_GETFL, 0);
  if (flags >= 0) ::fcntl(pipefd[0], F_SETFL, flags | O_NONBLOCK);
  ::fcntl(pipefd[0], F_SETFD, FD_CLOEXEC);
  powerdListenerPid_ = pid;
  powerdListenerFd_ = pipefd[0];
  powerdLineBuf_.clear();
  log("[SLEEP] powerd event listener started (pid " + std::to_string(pid) + ")");
}

void KindlePlatform::stopPowerdListener() {
  if (powerdListenerFd_ >= 0) {
    ::close(powerdListenerFd_);
    powerdListenerFd_ = -1;
  }
  if (powerdListenerPid_ > 0) {
    ::kill(powerdListenerPid_, SIGTERM);
    int status = 0;
    for (int i = 0; i < 20; ++i) {
      if (::waitpid(powerdListenerPid_, &status, WNOHANG) == powerdListenerPid_) {
        powerdListenerPid_ = -1;
        break;
      }
      ::usleep(10000);
    }
    if (powerdListenerPid_ > 0) {
      ::kill(powerdListenerPid_, SIGKILL);
      ::waitpid(powerdListenerPid_, &status, 0);
      powerdListenerPid_ = -1;
    }
  }
  powerdLineBuf_.clear();
}

std::vector<std::string> KindlePlatform::readPowerdEvents() {
  std::vector<std::string> events;
  if (powerdListenerFd_ < 0) return events;
  char buf[256];
  while (true) {
    const ssize_t n = ::read(powerdListenerFd_, buf, sizeof(buf));
    if (n > 0) {
      powerdLineBuf_.append(buf, static_cast<size_t>(n));
      continue;
    }
    if (n == 0) {
      // lipc-wait-event exited (e.g. lipc missing); fall back to evdev-only sleep handling.
      log("[SLEEP] powerd event listener exited; using button fallback");
      stopPowerdListener();
    } else if (errno == EINTR) {
      continue;
    }
    break;
  }
  size_t nl;
  while ((nl = powerdLineBuf_.find('\n')) != std::string::npos) {
    std::string line = powerdLineBuf_.substr(0, nl);
    powerdLineBuf_.erase(0, nl + 1);
    const size_t sp = line.find_first_of(" \t\r");
    std::string name = line.substr(0, sp);
    if (!name.empty()) {
      log("[SLEEP] powerd event: " + line);
      events.push_back(name);
    }
  }
  return events;
}

void KindlePlatform::handlePowerdEventsWhileAwake() {
  for (const std::string& evName : readPowerdEvents()) {
    if (evName == "goingToScreenSaver") {
      // powerd is putting the device to sleep (power button, cover, or timeout).
      nativeSleepFallbackAt_ = 0;
      if (!powerdSleeping_) {
        powerdSleeping_ = true;
        InputEvent out;
        out.type = InputEvent::PowerShort;
        pendingEvents_.push_back(out);
      }
    } else if (evName == "outOfScreenSaver") {
      // Woke again before the app got to handle the sleep request: drop it.
      if (powerdSleeping_) {
        powerdSleeping_ = false;
        pendingEvents_.erase(std::remove_if(pendingEvents_.begin(), pendingEvents_.end(),
                                            [](const InputEvent& e) { return e.type == InputEvent::PowerShort; }),
                             pendingEvents_.end());
      }
    }
  }
}

void KindlePlatform::requestNativeSleepOrFallback(uint64_t now) {
  if (powerdListenerFd_ >= 0) {
    // powerd sees the same button/cover event and starts the screensaver itself. Pressing
    // its virtual power button as well would toggle the device straight back awake.
    if (!powerdSleeping_) nativeSleepFallbackAt_ = now + NATIVE_SLEEP_FALLBACK_MS;
    return;
  }
  InputEvent out;
  out.type = InputEvent::PowerShort;
  pendingEvents_.push_back(out);
}

void KindlePlatform::fallbackSleepUntilKey(bool frontlightWasOn) {
  // Used when USB-attached or powerd refused to suspend: light off, block until a key wakes us.
  if (frontlightWasOn) {
    lipcSetInt("com.lab126.powerd", "flIntensity", 0);
    writeSysfsInt(kBacklightPath, 0);
  }
  openInputs(false);
  std::vector<struct pollfd> pfds;
  for (const auto& entry : inputFds_) {
    if (entry.isKeys && entry.fd >= 0) pfds.push_back({entry.fd, POLLIN, 0});
  }
  const size_t keyCount = pfds.size();
  if (powerdListenerFd_ >= 0) pfds.push_back({powerdListenerFd_, POLLIN, 0});
  if (pfds.empty()) {
    log("[SLEEP] Warning: no key/lid input devices available for fallback wake poll");
    closeInputs();
    return;
  }
  bool woke = false;
  bool pwrHeld = false;
  bool powerdAsleep = false;
  uint64_t pwrAt = 0;
  struct input_event ev {};
  while (!woke) {
    int rc = ::poll(pfds.data(), pfds.size(), pwrHeld ? 100 : -1);
    if (rc < 0 && errno != EINTR) break;
    if (pfds.size() > keyCount && (pfds[keyCount].revents & (POLLIN | POLLHUP))) {
      // powerd went to sleep late after all: from here its outOfScreenSaver means awake.
      for (const std::string& e : readPowerdEvents()) {
        if (e == "goingToScreenSaver") powerdAsleep = true;
        if (e == "outOfScreenSaver" && powerdAsleep) woke = true;
      }
      if (powerdListenerFd_ < 0 && pfds.size() > keyCount) pfds.resize(keyCount);
      if (pfds.empty()) break;
    }
    for (size_t pi = 0; pi < keyCount && pi < pfds.size(); ++pi) {
      const auto& p = pfds[pi];
      if ((p.revents & POLLIN) == 0) continue;
      while (::read(p.fd, &ev, sizeof(ev)) == static_cast<ssize_t>(sizeof(ev))) {
        if (powerdAsleep) continue;  // powerd owns wake-up now
        if (ev.type == EV_KEY && ev.code == KEY_POWER) {
          if (ev.value == 1) {
            pwrHeld = true;
            pwrAt = monotonicMs();
          } else if (ev.value == 0) {
            pwrHeld = false;
            woke = true;
          }
        } else if (ev.type == EV_KEY &&
                   (ev.code == KEY_F1 || ev.code == KEY_H
#ifdef KEY_SLEEP
                    || ev.code == KEY_SLEEP
#endif
#ifdef KEY_WAKEUP
                    || ev.code == KEY_WAKEUP
#endif
                    ) &&
                   ev.value == 0) {
          woke = true;
        } else if (ev.type == EV_SW && ev.code == SW_LID && ev.value == 0) {
          woke = true;
        }
      }
    }
    if (pwrHeld && monotonicMs() - pwrAt >= POWER_EXIT_HOLD_MS) {
      InputEvent exitEv;
      exitEv.type = InputEvent::PowerLongExit;
      pendingEvents_.push_back(exitEv);
      woke = true;
    }
  }
  closeInputs();
}

void KindlePlatform::enterSleep() {
  const bool wasOn = curFrontlightOn_;
  const bool powerdAlreadySleeping = powerdSleeping_;
  nativeSleepFallbackAt_ = 0;
  log(std::string("[SLEEP] Kindle enter sleep (") +
      (powerdAlreadySleeping ? "started by powerd" : "requested by app") + ")");

  if (fbfd_ >= 0) fbink_wait_for_complete(fbfd_, LAST_MARKER);
  ::sync();
  closeInputs();  // release touch grabs before powerd handles sleep/screensaver

  lipcSetInt("com.lab126.powerd", "preventScreenSaver", 0);

  bool asleep = powerdAlreadySleeping;
  if (!asleep) {
    ::usleep(250000);
    std::string state;
    lipcGetStr("com.lab126.powerd", "state", state);
    if (state == "active" || state.empty()) {
      lipcSetInt("com.lab126.powerd", "powerButton", 1);
      // Wait for powerd to confirm it is entering the screensaver. On PW3 this can take
      // several seconds, and lipc-get-prop "state" may not answer at all.
      const uint64_t deadline = monotonicMs() + (powerdListenerFd_ >= 0 ? 6000 : 2000);
      while (!asleep && monotonicMs() < deadline) {
        if (powerdListenerFd_ >= 0) {
          struct pollfd pfd {powerdListenerFd_, POLLIN, 0};
          ::poll(&pfd, 1, 200);
          for (const std::string& e : readPowerdEvents()) {
            if (e == "goingToScreenSaver" || e == "readyToSuspend") asleep = true;
          }
        } else {
          ::usleep(200000);
        }
        if (!asleep && powerdListenerFd_ < 0) {
          state.clear();
          if (lipcGetStr("com.lab126.powerd", "state", state) && !state.empty() && state != "active") {
            asleep = true;
          }
        }
      }
    } else {
      asleep = true;  // powerd is already in screenSaver/readyToSuspend
    }
    log("[SLEEP] powerd state after sleep request: " + (state.empty() ? "<unknown>" : state));
  }

  if (asleep) {
    // Kernel suspend freezes this loop until a hardware wake. powerd then reports
    // outOfScreenSaver (and its state returns to "active"). With USB attached powerd stays in
    // screenSaver without suspending, and the next power press brings us back here.
    uint64_t lastStateCheck = monotonicMs();
    bool awake = false;
    while (!awake) {
      if (powerdListenerFd_ >= 0) {
        struct pollfd pfd {powerdListenerFd_, POLLIN, 0};
        ::poll(&pfd, 1, 1000);
        for (const std::string& e : readPowerdEvents()) {
          if (e == "outOfScreenSaver") awake = true;
        }
      } else {
        ::usleep(250000);
      }
      if (!awake && monotonicMs() - lastStateCheck >= 2000) {
        lastStateCheck = monotonicMs();
        std::string cur;
        if (lipcGetStr("com.lab126.powerd", "state", cur) && cur == "active") awake = true;
      }
    }
  } else {
    fallbackSleepUntilKey(wasOn);
  }

  powerdSleeping_ = false;
  lipcSetInt("com.lab126.powerd", "preventScreenSaver", 1);
  ::usleep(200000);
  openInputs(true);
  drainInputEvents();
  if (wasOn) {
    setFrontlight(curBrightness_, 0, true);
  }

  powerDown_ = false;
  powerExitSent_ = false;
  coverClosed_ = false;
  nativeSleepFallbackAt_ = 0;
  hasPrevBuf_ = false;
  lastSysRefreshMs_ = 0;
  log("[SLEEP] Kindle wake completed cleanly");
}

bool KindlePlatform::httpPostJson(const std::string& url,
                                  const std::vector<std::pair<std::string, std::string>>& headers,
                                  const std::string& body,
                                  int& statusOut,
                                  std::string& respBodyOut,
                                  int timeoutSec) {
  statusOut = 0;
  respBodyOut.clear();

  char reqTpl[] = "/tmp/clara_req_XXXXXX";
  char rspTpl[] = "/tmp/clara_rsp_XXXXXX";
  int reqFd = ::mkstemp(reqTpl);
  if (reqFd < 0) return false;
  int rspFd = ::mkstemp(rspTpl);
  if (rspFd < 0) {
    ::close(reqFd);
    ::unlink(reqTpl);
    return false;
  }
  ::close(rspFd);

  size_t written = 0;
  while (written < body.size()) {
    ssize_t n = ::write(reqFd, body.data() + written, body.size() - written);
    if (n <= 0) {
      ::close(reqFd);
      ::unlink(reqTpl);
      ::unlink(rspTpl);
      return false;
    }
    written += static_cast<size_t>(n);
  }
  ::close(reqFd);

  std::string curlBin = resolveCurlBinary();
  std::string cmd = curlBin + " -sS --connect-timeout 15 --max-time " + std::to_string(std::max(10, timeoutSec));
  cmd += " -o " + shellQuote(rspTpl);
  cmd += " -w '%{http_code}' -X POST";
  for (const auto& h : headers) {
    cmd += " -H " + shellQuote(h.first + ": " + h.second);
  }
  cmd += " --data-binary " + shellQuote(std::string("@") + reqTpl);
  cmd += " " + shellQuote(url);

  FILE* pipe = ::popen(cmd.c_str(), "r");
  std::string statusStr;
  if (pipe) {
    char buf[64];
    while (std::fgets(buf, sizeof(buf), pipe)) statusStr += buf;
    ::pclose(pipe);
  }
  ::unlink(reqTpl);

  FILE* rf = std::fopen(rspTpl, "rb");
  if (rf) {
    char buf[4096];
    size_t n = 0;
    while ((n = std::fread(buf, 1, sizeof(buf), rf)) > 0) {
      respBodyOut.append(buf, n);
    }
    std::fclose(rf);
  }
  ::unlink(rspTpl);

  if (!statusStr.empty()) {
    statusOut = std::atoi(statusStr.c_str());
  }
  return statusOut > 0 || !respBodyOut.empty();
}

bool KindlePlatform::httpGet(const std::string& url, int& statusOut, std::string& respBodyOut, int timeoutSec) {
  statusOut = 0;
  respBodyOut.clear();
  char rspTpl[] = "/tmp/clara_get_XXXXXX";
  int rspFd = ::mkstemp(rspTpl);
  if (rspFd < 0) return false;
  ::close(rspFd);

  std::string curlBin = resolveCurlBinary();
  std::string cmd = curlBin + " -sS -L --connect-timeout 15 --max-time " +
                    std::to_string(std::max(10, timeoutSec)) +
                    " -A '" + std::string(kClaraUserAgent) + "' -o " + shellQuote(rspTpl) +
                    " -w '%{http_code}' " + shellQuote(url);

  FILE* pipe = ::popen(cmd.c_str(), "r");
  std::string statusStr;
  if (pipe) {
    char buf[64];
    while (std::fgets(buf, sizeof(buf), pipe)) statusStr += buf;
    ::pclose(pipe);
  }

  FILE* rf = std::fopen(rspTpl, "rb");
  if (rf) {
    char buf[4096];
    size_t n = 0;
    while ((n = std::fread(buf, 1, sizeof(buf), rf)) > 0) {
      respBodyOut.append(buf, n);
      if (respBodyOut.size() > 2 * 1024 * 1024) break;
    }
    std::fclose(rf);
  }
  ::unlink(rspTpl);

  if (!statusStr.empty()) statusOut = std::atoi(statusStr.c_str());
  return statusOut >= 200 && statusOut < 400 && !respBodyOut.empty();
}

bool KindlePlatform::httpDownloadToFile(const std::string& url, const std::string& dstPath,
                                        int& statusOut, int timeoutSec) {
  statusOut = 0;
  std::string curlBin = resolveCurlBinary();
  std::string cmd = curlBin + " -sS -L --connect-timeout 15 --max-time " +
                    std::to_string(std::max(15, timeoutSec)) +
                    " -A '" + std::string(kClaraUserAgent) + "' -o " + shellQuote(dstPath) +
                    " -w '%{http_code}' " + shellQuote(url);

  FILE* pipe = ::popen(cmd.c_str(), "r");
  std::string statusStr;
  int curlRc = -1;
  if (pipe) {
    char buf[64];
    while (std::fgets(buf, sizeof(buf), pipe)) statusStr += buf;
    curlRc = ::pclose(pipe);
  }
  if (!statusStr.empty()) statusOut = std::atoi(statusStr.c_str());
  // curl reports the HTTP code even when the transfer was cut short (e.g. --max-time hit
  // mid-download), so also require a clean exit; otherwise drop the partial file.
  bool curlOk = curlRc != -1 && WIFEXITED(curlRc) && WEXITSTATUS(curlRc) == 0;
  bool ok = curlOk && statusOut >= 200 && statusOut < 400 && pathExists(dstPath);
  if (!ok) ::unlink(dstPath.c_str());
  return ok;
}

std::unique_ptr<Platform> createKindlePlatform() {
  return std::make_unique<KindlePlatform>();
}

}  // namespace clara
