#include "platform/KoboSleepLogic.h"
#include "platform/KoboWifiLogic.h"
#include "net/OtaUpdater.h"
#include "net/Sntp.h"
#include "platform/Platform.h"
#include "platform/WifiSignal.h"

#include <arpa/inet.h>
#include <dirent.h>
#include <eink/mxcfb-kobo.h>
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

constexpr const char* kBrightnessPath = "/sys/class/backlight/mxc_msp430.0/brightness";
constexpr const char* kWarmthPath = "/sys/class/leds/aw99703-bl_FL1/color";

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

bool writeSysfsStrErrno(const char* path, const char* val, int& errOut) {
  errOut = 0;
  const int fd = ::open(path, O_WRONLY | O_CLOEXEC);
  if (fd < 0) {
    errOut = errno;
    return false;
  }
  const size_t len = std::strlen(val);
  const ssize_t n = ::write(fd, val, len);
  if (n != static_cast<ssize_t>(len)) {
    errOut = (n < 0) ? errno : EIO;
    ::close(fd);
    return false;
  }
  ::close(fd);
  return true;
}

bool isKernelModuleLoaded(const std::string& modName) {
  if (modName.empty()) return false;
  FILE* f = std::fopen("/proc/modules", "r");
  if (!f) return false;
  auto norm = [](std::string s) {
    for (char& c : s) {
      if (c == '-') c = '_';
    }
    return s;
  };
  const std::string target = norm(modName);
  char line[256];
  bool found = false;
  while (std::fgets(line, sizeof(line), f)) {
    char nameBuf[128] = {};
    if (std::sscanf(line, "%127s", nameBuf) == 1 && norm(nameBuf) == target) {
      found = true;
      break;
    }
  }
  std::fclose(f);
  return found;
}

bool writeSysfsInt(const char* path, int val) {
  FILE* f = std::fopen(path, "w");
  if (!f) return false;
  std::fprintf(f, "%d\n", val);
  std::fclose(f);
  return true;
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

bool runCommandCapture(const std::vector<const char*>& args, std::string& outputOut) {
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
  char buf[512];
  ssize_t n = 0;
  while ((n = ::read(pipefd[0], buf, sizeof(buf))) > 0) {
    outputOut.append(buf, static_cast<size_t>(n));
  }
  ::close(pipefd[0]);
  int status = 0;
  ::waitpid(pid, &status, 0);
  return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

std::string readKoboWifiCountryCode() {
  FILE* f = std::fopen("/mnt/onboard/.kobo/Kobo/Kobo eReader.conf", "r");
  if (!f) return {};
  char line[256];
  std::string code;
  while (std::fgets(line, sizeof(line), f)) {
    constexpr const char* kPrefix = "WifiRegulatoryDomain=";
    const size_t prefixLen = std::strlen(kPrefix);
    if (std::strncmp(line, kPrefix, prefixLen) == 0) {
      std::string val(line + prefixLen);
      while (!val.empty() && (val.back() == '\n' || val.back() == '\r' || val.back() == ' ')) {
        val.pop_back();
      }
      code = val;
      break;
    }
  }
  std::fclose(f);
  return code;
}

}  // namespace

class KoboPlatform final : public Platform {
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
  int touchMaxX_ = Canvas::HEIGHT - 1;  // 1447
  int touchMinY_ = 0;
  int touchMaxY_ = Canvas::WIDTH - 1;   // 1071

  // evdev touch state
  int currentSlot_ = 0;
  int slotTrackingId_[4] = {-1, -1, -1, -1};
  int slotX_[4] = {};
  int slotY_[4] = {};
  bool singleTouchDown_ = false;
  int singleTouchX_ = 0;
  int singleTouchY_ = 0;
  bool hasMtEvents_ = false;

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
  bool coverClosed_ = false;
  bool powerExitSent_ = false;
  uint64_t powerDownAt_ = 0;

  int savedBrightness_ = -1;
  int savedWarmth_ = -1;
  int curBrightness_ = 35;
  int curWarmth_ = 20;
  bool curFrontlightOn_ = true;

  bool psDiscovered_ = false;
  std::string batteryDir_;
  std::vector<std::string> usbDirs_;
  std::string wifiIface_ = "mlan0";
  std::string lastWifiModule_;
  SystemInfo cachedSys_{};
  uint64_t lastSysRefreshMs_ = 0;

  std::vector<InputEvent> pendingEvents_;

  void openInputs();
  void closeInputs();
  void drainInputEvents();
  void queryTouchBounds(int fd);
  void rawToScreen(int rawX, int rawY, int& sx, int& sy) const;
  void processTouchEvent(const struct input_event& ev);
  void processKeyEvent(const struct input_event& ev);
  void handleTouchSync();
  void discoverPowerSupplies();
  void ensureWifiIface();
  WifiHal buildWifiHal();
  void tryLoadWifiDriver();
  void teardownWifiForSleep();
  void blitRect(const uint8_t* grayBuf, int top, int left, int width, int height);
};

uint64_t KoboPlatform::monotonicMs() const {
  struct timespec ts {};
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return static_cast<uint64_t>(ts.tv_sec) * 1000ull + static_cast<uint64_t>(ts.tv_nsec / 1000000ull);
}

void KoboPlatform::log(const std::string& msg) {
  std::fprintf(stderr, "%s\n", msg.c_str());
  std::fflush(stderr);
}

std::string KoboPlatform::fontsDir() const {
  const char* env = std::getenv("CLARA_FONTS_DIR");
  return (env && env[0]) ? std::string(env) : "/mnt/onboard/.adds/clara/fonts";
}

std::string KoboPlatform::dataDir() const {
  const char* env = std::getenv("CLARA_DATA_DIR");
  return (env && env[0]) ? std::string(env) : "/mnt/onboard/.clara";
}

std::string KoboPlatform::booksDir() const {
  const char* env = std::getenv("CLARA_BOOKS_DIR");
  return (env && env[0]) ? std::string(env) : "/mnt/onboard";
}

std::string KoboPlatform::vaultDir() const {
  const char* env = std::getenv("CLARA_VAULT_DIR");
  return (env && env[0]) ? std::string(env) : "/mnt/onboard/ClaraVault";
}

std::string KoboPlatform::appDir() const {
  const char* env = std::getenv("CLARA_APP_DIR");
  return (env && env[0]) ? std::string(env) : "/mnt/onboard/.adds/clara";
}

std::string KoboPlatform::logFilePath() const {
  return "/mnt/onboard/.adds/clara/clara.log";
}

bool KoboPlatform::init() {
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

  std::fprintf(stderr, "[CLARA] Display ready: %ux%u (stride=%u bpp=%u device=%s queue_merge=%d)\n",
               fbinkState_.view_width, fbinkState_.view_height,
               fbinkState_.scanline_stride, fbinkState_.bpp, fbinkState_.device_name, schemeRc);

  openInputs();

  int64_t val = 0;
  if (readIntFile(kBrightnessPath, val)) {
    savedBrightness_ = static_cast<int>(val);
    if (savedBrightness_ > 0) {
      curBrightness_ = std::clamp(savedBrightness_, 1, 100);
      curFrontlightOn_ = true;
    } else {
      curFrontlightOn_ = false;
    }
  }
  if (readIntFile(kWarmthPath, val)) {
    savedWarmth_ = static_cast<int>(val);
    curWarmth_ = std::clamp((10 - std::clamp(savedWarmth_, 0, 10)) * 10, 0, 100);
  }

  ensureWifiIface();
  getSystemInfo(true);
  return true;
}

void KoboPlatform::shutdown() {
  if (savedBrightness_ >= 0) writeSysfsInt(kBrightnessPath, savedBrightness_);
  if (savedWarmth_ >= 0) writeSysfsInt(kWarmthPath, savedWarmth_);

  closeInputs();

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

void KoboPlatform::blitRect(const uint8_t* grayBuf, int top, int left, int width, int height) {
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

void KoboPlatform::present(const uint8_t* grayBuf, Rect /*dirty*/, RefreshHint hint) {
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

void KoboPlatform::queryTouchBounds(int fd) {
  struct input_absinfo absX {};
  struct input_absinfo absY {};
  if (ioctl(fd, EVIOCGABS(ABS_MT_POSITION_X), &absX) == 0 && absX.maximum > absX.minimum) {
    touchMinX_ = absX.minimum;
    touchMaxX_ = absX.maximum;
  } else if (ioctl(fd, EVIOCGABS(ABS_X), &absX) == 0 && absX.maximum > absX.minimum) {
    touchMinX_ = absX.minimum;
    touchMaxX_ = absX.maximum;
  }
  if (ioctl(fd, EVIOCGABS(ABS_MT_POSITION_Y), &absY) == 0 && absY.maximum > absY.minimum) {
    touchMinY_ = absY.minimum;
    touchMaxY_ = absY.maximum;
  } else if (ioctl(fd, EVIOCGABS(ABS_Y), &absY) == 0 && absY.maximum > absY.minimum) {
    touchMinY_ = absY.minimum;
    touchMaxY_ = absY.maximum;
  }
  std::fprintf(stderr, "[CLARA] Touch bounds: X=[%d..%d] Y=[%d..%d]\n",
               touchMinX_, touchMaxX_, touchMinY_, touchMaxY_);
}

void KoboPlatform::openInputs() {
  if (!inputFds_.empty()) return;
  size_t devCount = 0;
  FBInkInputDevice* devs = fbink_input_scan(
      INPUT_TOUCHSCREEN | INPUT_POWER_BUTTON | INPUT_SLEEP_COVER, 0, NO_RECAP, &devCount);
  if (devs) {
    for (size_t i = 0; i < devCount; ++i) {
      if (devs[i].matched && devs[i].fd >= 0) {
        const bool isTouch = (devs[i].type & INPUT_TOUCHSCREEN) != 0;
        const bool isKeys = (devs[i].type & (INPUT_POWER_BUTTON | INPUT_SLEEP_COVER)) != 0;
        inputFds_.push_back({devs[i].fd, isTouch, isKeys});
        if (isTouch) queryTouchBounds(devs[i].fd);
      } else if (devs[i].fd >= 0) {
        ::close(devs[i].fd);
      }
    }
    std::free(devs);
  }
  if (inputFds_.empty()) {
    int fd0 = ::open("/dev/input/event0", O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd0 >= 0) inputFds_.push_back({fd0, false, true});
    int fd1 = ::open("/dev/input/event1", O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd1 >= 0) {
      inputFds_.push_back({fd1, true, false});
      queryTouchBounds(fd1);
    }
  }
}

void KoboPlatform::closeInputs() {
  for (auto& e : inputFds_) {
    if (e.fd >= 0) {
      ::close(e.fd);
      e.fd = -1;
    }
  }
  inputFds_.clear();
}

void KoboPlatform::drainInputEvents() {
  struct input_event ev {};
  for (const auto& entry : inputFds_) {
    if (entry.fd >= 0) {
      while (::read(entry.fd, &ev, sizeof(ev)) == static_cast<ssize_t>(sizeof(ev))) {}
    }
  }
}

void KoboPlatform::rawToScreen(int rawX, int rawY, int& sx, int& sy) const {
  const float spanX = static_cast<float>(std::max(1, touchMaxX_ - touchMinX_));
  const float spanY = static_cast<float>(std::max(1, touchMaxY_ - touchMinY_));
  const float nx = clamp01(static_cast<float>(rawX - touchMinX_) / spanX);
  const float ny = clamp01(static_cast<float>(rawY - touchMinY_) / spanY);
  sx = std::clamp(static_cast<int>((1.0f - ny) * (Canvas::WIDTH - 1) + 0.5f), 0, Canvas::WIDTH - 1);
  sy = std::clamp(static_cast<int>(nx * (Canvas::HEIGHT - 1) + 0.5f), 0, Canvas::HEIGHT - 1);
}

void KoboPlatform::handleTouchSync() {
  bool active = false;
  int rx = 0;
  int ry = 0;
  if (hasMtEvents_) {
    if (slotTrackingId_[0] >= 0) {
      active = true;
      rx = slotX_[0];
      ry = slotY_[0];
    }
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
        // Coalesce queued DragMove events so slow E-Ink refreshes don't lag behind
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

void KoboPlatform::processTouchEvent(const struct input_event& ev) {
  if (ev.type == EV_ABS) {
    switch (ev.code) {
      case ABS_MT_SLOT:
        hasMtEvents_ = true;
        if (ev.value >= 0 && ev.value < 4) currentSlot_ = ev.value;
        break;
      case ABS_MT_TRACKING_ID:
        hasMtEvents_ = true;
        if (currentSlot_ >= 0 && currentSlot_ < 4) slotTrackingId_[currentSlot_] = ev.value;
        break;
      case ABS_MT_POSITION_X:
        hasMtEvents_ = true;
        if (currentSlot_ >= 0 && currentSlot_ < 4) slotX_[currentSlot_] = ev.value;
        break;
      case ABS_MT_POSITION_Y:
        hasMtEvents_ = true;
        if (currentSlot_ >= 0 && currentSlot_ < 4) slotY_[currentSlot_] = ev.value;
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
  } else if (ev.type == EV_SYN && ev.code == SYN_REPORT) {
    handleTouchSync();
  }
}

void KoboPlatform::processKeyEvent(const struct input_event& ev) {
  const uint64_t now = monotonicMs();
  if (ev.type == EV_KEY) {
    if (ev.code == KEY_POWER) {
      if (ev.value == 1 && !powerDown_) {
        powerDown_ = true;
        powerDownAt_ = now;
        powerExitSent_ = false;
      } else if (ev.value == 0 && powerDown_) {
        powerDown_ = false;
        if (!powerExitSent_) {
          InputEvent out;
          out.type = InputEvent::PowerShort;
          pendingEvents_.push_back(out);
        }
      }
    } else if (ev.code == KEY_F1 || ev.code == KEY_H) {
      if (ev.value == 1 && !coverClosed_) {
        coverClosed_ = true;
        InputEvent out;
        out.type = InputEvent::PowerShort;
        pendingEvents_.push_back(out);
      } else if (ev.value == 0) {
        coverClosed_ = false;
      }
    }
  } else if (ev.type == EV_SW && ev.code == SW_LID) {
    bool nextClosed = (ev.value != 0);
    if (nextClosed && !coverClosed_) {
      InputEvent out;
      out.type = InputEvent::PowerShort;
      pendingEvents_.push_back(out);
    }
    coverClosed_ = nextClosed;
  }
}

InputEvent KoboPlatform::pollEvent(int timeoutMs) {
  if (!pendingEvents_.empty()) {
    InputEvent ev = pendingEvents_.front();
    pendingEvents_.erase(pendingEvents_.begin());
    return ev;
  }

  openInputs();

  int effectiveTimeout = timeoutMs;
  if (touchDown_ || powerDown_) {
    effectiveTimeout = std::min(timeoutMs, 35);
  }

  struct pollfd pfds[8];
  nfds_t count = 0;
  for (const auto& entry : inputFds_) {
    if (entry.fd >= 0 && count < 8) {
      pfds[count++] = {entry.fd, POLLIN, 0};
    }
  }

  if (count > 0) {
    int rc = ::poll(pfds, count, effectiveTimeout);
    if (rc > 0) {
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
    InputEvent ev;
    ev.type = InputEvent::PowerLongExit;
    pendingEvents_.push_back(ev);
  }

  if (!pendingEvents_.empty()) {
    InputEvent ev = pendingEvents_.front();
    pendingEvents_.erase(pendingEvents_.begin());
    return ev;
  }
  return InputEvent{};
}

void KoboPlatform::discoverPowerSupplies() {
  if (psDiscovered_) return;
  psDiscovered_ = true;
  const char* base = "/sys/class/power_supply";
  DIR* dir = ::opendir(base);
  if (!dir) return;
  std::vector<std::string> entries;
  struct dirent* ent = nullptr;
  while ((ent = ::readdir(dir)) != nullptr) {
    if (ent->d_name[0] == '.') continue;
    entries.emplace_back(ent->d_name);
  }
  ::closedir(dir);

  auto hasName = [&](const char* name) {
    return std::find(entries.begin(), entries.end(), std::string(name)) != entries.end();
  };
  for (const char* preferred : {"battery", "mc13892_bat", "rn5t618-battery", "max17042"}) {
    if (hasName(preferred)) {
      batteryDir_ = std::string(base) + "/" + preferred;
      break;
    }
  }
  for (const std::string& name : entries) {
    const std::string full = std::string(base) + "/" + name;
    std::string psType;
    readTrimmedFile(full + "/type", psType);
    if (batteryDir_.empty() && psType == "Battery") {
      batteryDir_ = full;
      continue;
    }
    if (psType == "USB" || psType == "USB_DCP" || psType == "USB_CDP" || psType == "USB_ACA" ||
        psType == "Mains" || name.rfind("usb", 0) == 0 || name.rfind("charger", 0) == 0 ||
        name.rfind("ac", 0) == 0) {
      usbDirs_.push_back(full);
    }
  }
}

void KoboPlatform::ensureWifiIface() {
  const char* envIface = std::getenv("INTERFACE");
  if (envIface && envIface[0] && std::strcmp(envIface, "lo") != 0) {
    wifiIface_ = envIface;
  } else if (pathExists("/sys/class/net/mlan0")) {
    wifiIface_ = "mlan0";
  } else if (pathExists("/sys/class/net/wlan0")) {
    wifiIface_ = "wlan0";
  }
}

namespace {
bool ntxIoWifiPower(bool on) {
  int fd = ::open("/dev/ntx_io", O_RDONLY | O_CLOEXEC);
  if (fd < 0) return false;
  int rc = ::ioctl(fd, 208, on ? 1 : 0);
  ::close(fd);
  return rc >= 0;
}

std::string discoverWifiModuleDir() {
  auto isValidDir = [](const std::string& dir) {
    return pathExists(dir + "/moal.ko") || pathExists(dir + "/8821cs.ko") ||
           pathExists(dir + "/dhd.ko") || pathExists(dir + "/sdio_wifi_pwr.ko");
  };
  const char* envPlat = std::getenv("PLATFORM");
  if (envPlat && envPlat[0]) {
    std::string p = std::string("/drivers/") + envPlat + "/wifi";
    if (isValidDir(p)) return p;
  }
  for (const char* cand : {"/drivers/mx6sll-ntx/wifi", "/drivers/ntx508/wifi", "/drivers/freescale/wifi"}) {
    if (isValidDir(cand)) return cand;
  }
  DIR* d = ::opendir("/drivers");
  if (d) {
    struct dirent* ent = nullptr;
    while ((ent = ::readdir(d)) != nullptr) {
      if (ent->d_name[0] == '.') continue;
      std::string cand = std::string("/drivers/") + ent->d_name + "/wifi";
      if (isValidDir(cand)) {
        ::closedir(d);
        return cand;
      }
    }
    ::closedir(d);
  }
  return {};
}

std::string detectMoalModPara() {
  if (pathExists("/lib/firmware/nxp/wifi_mod_para_sd8987.conf")) {
    return "nxp/wifi_mod_para_sd8987.conf";
  }
  if (pathExists("/lib/firmware/nxp/wifi_mod_para.conf")) {
    return "nxp/wifi_mod_para.conf";
  }
  return {};
}
}  // namespace

WifiHal KoboPlatform::buildWifiHal() {
  ensureWifiIface();
  WifiHal hal;
  hal.kmodDir = discoverWifiModuleDir();
  hal.countryCode = readKoboWifiCountryCode();
  hal.moalModPara = detectMoalModPara();
  hal.hasNtxIo = pathExists("/dev/ntx_io");
  hal.hasSdioWifiPwr = !hal.kmodDir.empty() && pathExists(hal.kmodDir + "/sdio_wifi_pwr.ko");
  hal.hasMlanKo = !hal.kmodDir.empty() && pathExists(hal.kmodDir + "/mlan.ko");

  const char* envMod = std::getenv("WIFI_MODULE");
  if (envMod && envMod[0]) {
    hal.wifiModule = envMod;
  } else if (!lastWifiModule_.empty()) {
    hal.wifiModule = lastWifiModule_;
  } else if (isKernelModuleLoaded("moal")) {
    hal.wifiModule = "moal";
  } else if (isKernelModuleLoaded("8821cs")) {
    hal.wifiModule = "8821cs";
  } else if (isKernelModuleLoaded("dhd")) {
    hal.wifiModule = "dhd";
  } else if (!hal.kmodDir.empty()) {
    if (pathExists(hal.kmodDir + "/moal.ko")) hal.wifiModule = "moal";
    else if (pathExists(hal.kmodDir + "/8821cs.ko")) hal.wifiModule = "8821cs";
    else if (pathExists(hal.kmodDir + "/dhd.ko")) hal.wifiModule = "dhd";
  }
  if (!hal.wifiModule.empty()) lastWifiModule_ = hal.wifiModule;
  hal.iface = wifiIface_;

  hal.ntxWifiPower = [this](bool on) {
    bool ok = ntxIoWifiPower(on);
    log(std::string("[WIFI] ntx_io 208 -> ") + (on ? "1" : "0") + (ok ? " OK" : " FAIL"));
    return ok;
  };
  hal.insmod = [this](const std::string& path, const std::string& p1, const std::string& p2) {
    std::vector<const char*> args = {"insmod", path.c_str()};
    if (!p1.empty()) args.push_back(p1.c_str());
    if (!p2.empty()) args.push_back(p2.c_str());
    bool ok = runCommandQuiet(args, 3000);
    log("[WIFI] insmod " + path + (p1.empty() ? "" : (" " + p1)) + (p2.empty() ? "" : (" " + p2)) +
        (ok ? " OK" : " FAIL"));
    return ok;
  };
  hal.rmmod = [this](const std::string& name) {
    bool ok = runCommandQuiet({"rmmod", name.c_str()}, 2500);
    log("[WIFI] rmmod " + name + (ok ? " OK" : " FAIL"));
    return ok;
  };
  hal.isModuleLoaded = [](const std::string& name) { return isKernelModuleLoaded(name); };
  hal.ifaceExists = [](const std::string& iface) { return pathExists("/sys/class/net/" + iface); };
  hal.bringIface = [this](const std::string& iface, bool up) {
    const char* state = up ? "up" : "down";
    bool ok = runCommandQuiet({"ifconfig", iface.c_str(), state}, 2000);
    if (!ok) ok = runCommandQuiet({"ip", "link", "set", iface.c_str(), state}, 2000);
    log("[WIFI] iface " + iface + " " + state + (ok ? " OK" : " FAIL"));
    return ok;
  };
  hal.stopUserspaceNet = [](const std::string& iface) {
    runCommandQuiet({"wpa_cli", "-i", iface.c_str(), "disconnect"}, 1500);
    runCommandQuiet({"wpa_cli", "-i", iface.c_str(), "terminate"}, 1500);
    runCommandQuiet({"killall", "-q", "udhcpc", "dhcpcd", "wpa_supplicant"}, 1500);
  };
  hal.startUserspaceNet = [this](const std::string& iface, const std::string& drv) {
    std::string cmd =
        "( "
        "mkdir -p /var/run/wpa_supplicant; "
        "if ! pidof wpa_supplicant >/dev/null 2>&1; then "
        "  for cfg in /mnt/onboard/.kobo/wpa_supplicant.conf /etc/wpa_supplicant/wpa_supplicant.conf /etc/wpa_supplicant.conf; do "
        "    if [ -f \"$cfg\" ]; then "
        "      wpa_supplicant -D \"" + drv + "\" -i \"" + iface + "\" -c \"$cfg\" -C /var/run/wpa_supplicant -B >/dev/null 2>&1 "
        "      || wpa_supplicant -D wext -i \"" + iface + "\" -c \"$cfg\" -C /var/run/wpa_supplicant -B >/dev/null 2>&1; "
        "      break; "
        "    fi; "
        "  done; "
        "fi; "
        "usleep 250000; "
        "wpa_cli -i \"" + iface + "\" enable_network all >/dev/null 2>&1; "
        "wpa_cli -i \"" + iface + "\" scan >/dev/null 2>&1; "
        "wpa_cli -i \"" + iface + "\" reassociate >/dev/null 2>&1 || wpa_cli -i \"" + iface + "\" reconnect >/dev/null 2>&1; "
        "usleep 500000; "
        "if [ -x /etc/udhcpc.d/default.script ]; then "
        "  udhcpc -S -i \"" + iface + "\" -s /etc/udhcpc.d/default.script -b -q >/dev/null 2>&1; "
        "else "
        "  dhcpcd -b \"" + iface + "\" >/dev/null 2>&1 || udhcpc -S -i \"" + iface + "\" -b -q >/dev/null 2>&1; "
        "fi "
        ") >/dev/null 2>&1 &";
    log("[WIFI] Starting wpa_supplicant (" + drv + ") + dhcp on " + iface);
    std::system(cmd.c_str());
  };
  hal.sleepMs = [](int ms) {
    if (ms > 0) ::usleep(static_cast<useconds_t>(ms) * 1000u);
  };
  hal.logMsg = [this](const std::string& msg) { log(msg); };
  return hal;
}

void KoboPlatform::tryLoadWifiDriver() {
  executeKoboWifiEnable(buildWifiHal());
}

void KoboPlatform::teardownWifiForSleep() {
  executeKoboWifiDisable(buildWifiHal(), true);
}

SystemInfo KoboPlatform::getSystemInfo(bool forceRefresh) {
  const uint64_t now = monotonicMs();
  if (!forceRefresh && lastSysRefreshMs_ > 0 && (now - lastSysRefreshMs_) < 2500) {
    return cachedSys_;
  }
  lastSysRefreshMs_ = now;
  discoverPowerSupplies();

  SystemInfo info = cachedSys_;
  info.frontlightBrightness = curBrightness_;
  info.frontlightWarmth = curWarmth_;
  info.frontlightOn = curFrontlightOn_;

  // Battery
  if (!batteryDir_.empty()) {
    int64_t cap = 0;
    if (readIntFile(batteryDir_ + "/capacity", cap)) {
      info.batteryPct = std::clamp(static_cast<int>(cap), 0, 100);
    }
    std::string status;
    if (readTrimmedFile(batteryDir_ + "/status", status)) {
      info.charging = (status == "Charging");
    }
  }
  bool usb = info.charging;
  if (!usb) {
    for (const auto& dir : usbDirs_) {
      int64_t online = 0;
      if (readIntFile(dir + "/online", online) && online != 0) {
        usb = true;
        break;
      }
    }
  }
  info.usbConnected = usb;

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

  // Storage (/mnt/onboard)
  struct statvfs sv {};
  if (::statvfs("/mnt/onboard", &sv) == 0 && sv.f_blocks > 0) {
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

  // Wi-Fi
  ensureWifiIface();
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
    if (runCommandCapture({"wpa_cli", "-i", wifiIface_.c_str(), "status"}, out)) {
      std::istringstream iss(out);
      std::string line;
      info.wifiSsid = "Wi-Fi";
      while (std::getline(iss, line)) {
        if (line.rfind("ssid=", 0) == 0) {
          std::string val = line.substr(5);
          while (!val.empty() && (val.back() == '\r' || val.back() == '\n')) val.pop_back();
          if (!val.empty()) info.wifiSsid = val;
          break;
        }
      }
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
      if (runCommandCapture({"wpa_cli", "-i", wifiIface_.c_str(), "signal_poll"}, pollOut)) {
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

void KoboPlatform::setFrontlight(int brightness, int warmth, bool on) {
  curBrightness_ = std::clamp(brightness, 0, 100);
  curWarmth_ = std::clamp(warmth, 0, 100);
  curFrontlightOn_ = on;
  const int mixer = 10 - static_cast<int>((static_cast<unsigned>(curWarmth_) * 10u + 50u) / 100u);
  writeSysfsInt(kWarmthPath, std::clamp(mixer, 0, 10));
  writeSysfsInt(kBrightnessPath, curFrontlightOn_ ? curBrightness_ : 0);
}

void KoboPlatform::setWifiEnabled(bool on) {
  WifiHal hal = buildWifiHal();
  if (!on) {
    executeKoboWifiDisable(hal, false);
  } else {
    executeKoboWifiEnable(hal);
  }
  lastSysRefreshMs_ = 0;
}

void KoboPlatform::enterSleep() {
  const bool wasOn = curFrontlightOn_;
  const SystemInfo sys = getSystemInfo(true);
  const bool hasExt = pathExists("/sys/power/state-extended");

  SleepHal hal;
  hal.usbConnected = sys.usbConnected;
  hal.wifiWasConnected = sys.wifiConnected;
  hal.frontlightWasOn = wasOn;
  hal.hasStateExtended = hasExt;

  hal.waitEpdcIdle = [this]() {
    if (fbfd_ >= 0) fbink_wait_for_complete(fbfd_, LAST_MARKER);
  };
  hal.setFrontlightOff = [this]() { writeSysfsInt(kBrightnessPath, 0); };
  hal.teardownWifi = [this]() { teardownWifiForSleep(); };
  hal.syncFs = []() { ::sync(); };
  hal.sleepMs = [](int ms) {
    if (ms > 0) ::usleep(static_cast<useconds_t>(ms) * 1000u);
  };
  hal.drainInputs = [this]() { drainInputEvents(); };
  hal.writeStateExtended = [](bool enable) {
    int ignoredErr = 0;
    writeSysfsStrErrno("/sys/power/state-extended", enable ? "1\n" : "0\n", ignoredErr);
  };
  hal.writePowerStateMem = []() -> int {
    int err = 0;
    return writeSysfsStrErrno("/sys/power/state", "mem\n", err) ? 0 : (err > 0 ? err : EIO);
  };
  hal.pollUntilWake = [this]() {
    if (std::none_of(inputFds_.begin(), inputFds_.end(),
                     [](const InputFd& e) { return e.isKeys && e.fd >= 0; })) {
      openInputs();
    }
    std::vector<struct pollfd> pfds;
    for (const auto& entry : inputFds_) {
      if (entry.isKeys && entry.fd >= 0) pfds.push_back({entry.fd, POLLIN, 0});
    }
    if (pfds.empty()) {
      log("[SLEEP] Warning: no key/lid input devices available for fallback wake poll");
      return;
    }
    bool woke = false;
    bool pwrHeld = false;
    uint64_t pwrAt = 0;
    struct input_event ev {};
    while (!woke) {
      int rc = ::poll(pfds.data(), pfds.size(), pwrHeld ? 100 : -1);
      if (rc < 0 && errno != EINTR) break;
      for (const auto& p : pfds) {
        if ((p.revents & POLLIN) == 0) continue;
        while (::read(p.fd, &ev, sizeof(ev)) == static_cast<ssize_t>(sizeof(ev))) {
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
  };
  hal.reopenInputs = [this]() {
    closeInputs();
    openInputs();
  };
  hal.restoreFrontlight = [this, wasOn]() { setFrontlight(curBrightness_, curWarmth_, wasOn); };
  hal.restoreWifiAsync = [this]() { setWifiEnabled(true); };
  hal.logMsg = [this](const std::string& msg) { log(msg); };

  executeKoboSleepSequence(hal);

  powerDown_ = false;
  powerExitSent_ = false;
  hasPrevBuf_ = false;
  lastSysRefreshMs_ = 0;
}

bool KoboPlatform::httpPostJson(const std::string& url,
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

  std::string curlBin = pathExists("/tmp/curl") ? "/tmp/curl" : "curl";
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

bool KoboPlatform::httpGet(const std::string& url, int& statusOut, std::string& respBodyOut, int timeoutSec) {
  statusOut = 0;
  respBodyOut.clear();
  char rspTpl[] = "/tmp/clara_get_XXXXXX";
  int rspFd = ::mkstemp(rspTpl);
  if (rspFd < 0) return false;
  ::close(rspFd);

  std::string curlBin = pathExists("/tmp/curl") ? "/tmp/curl" : "curl";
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

bool KoboPlatform::httpDownloadToFile(const std::string& url, const std::string& dstPath,
                                      int& statusOut, int timeoutSec) {
  statusOut = 0;
  std::string curlBin = pathExists("/tmp/curl") ? "/tmp/curl" : "curl";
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

std::unique_ptr<Platform> createKoboPlatform() {
  return std::make_unique<KoboPlatform>();
}

}  // namespace clara
