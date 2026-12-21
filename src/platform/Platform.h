#pragma once

#include "gfx/Canvas.h"

#include <cstdint>
#include <ctime>
#include <string>
#include <utility>
#include <vector>

namespace clara {

enum class RefreshHint {
  FastPartial,
  GrayPartial,
  FullFlash,
};

struct InputEvent {
  enum Type {
    None,
    Tap,
    LongPress,
    SwipeUp,
    SwipeDown,
    SwipeLeft,
    SwipeRight,
    DragMove,
    DragEnd,
    PowerShort,
    PowerLongExit,
    KeyChar,
    KeyBackspace,
    KeyEnter,
  };
  Type type = None;
  int x = 0;
  int y = 0;
  int startX = 0;
  int startY = 0;
  int endX = 0;
  int endY = 0;
  char keyChar = 0;
};

struct SystemInfo {
  int batteryPct = 96;
  bool charging = false;
  bool usbConnected = false;
  bool wifiConnected = false;
  std::string wifiSsid = "Offline";
  std::string ipAddr;
  int ramUsedMb = 680;
  int ramTotalMb = 1024;
  float storageUsedGb = 14.2f;
  float storageTotalGb = 32.0f;
  int frontlightBrightness = 35;
  int frontlightWarmth = 20;
  bool frontlightOn = true;
  std::string timeStr = "11:34 AM";
  std::string dateStr = "Fri, Dec 18";
  // Wi-Fi signal strength: 0..4 bars, -1 when unknown (or not connected).
  int wifiBars = -1;
  int wifiRssiDbm = 0;  // negative dBm when known, 0 otherwise
};

class Platform {
 public:
  virtual ~Platform() = default;

  virtual bool init() = 0;
  virtual void shutdown() = 0;
  virtual void present(const uint8_t* grayBuf, Rect dirty, RefreshHint hint) = 0;
  virtual InputEvent pollEvent(int timeoutMs) = 0;
  virtual SystemInfo getSystemInfo(bool forceRefresh = false) = 0;
  virtual void setFrontlight(int brightness, int warmth, bool on) = 0;
  virtual void setWifiEnabled(bool on) = 0;
  virtual void enterSleep() = 0;
  virtual int64_t currentTime() const { return static_cast<int64_t>(std::time(nullptr)); }
  // Sets the device clock (and its battery-backed clock). False if not possible.
  virtual bool setSystemTime(int64_t /*epoch*/) { return false; }
  virtual bool fetchNetworkTime(int64_t& /*epochOut*/) { return false; }
  virtual bool httpPostJson(const std::string& url,
                            const std::vector<std::pair<std::string, std::string>>& headers,
                            const std::string& body,
                            int& statusOut,
                            std::string& respBodyOut,
                            int timeoutSec = 45) = 0;
  virtual bool httpGet(const std::string& url,
                       int& statusOut,
                       std::string& respBodyOut,
                       int timeoutSec = 30) = 0;
  virtual bool httpDownloadToFile(const std::string& url,
                                  const std::string& dstPath,
                                  int& statusOut,
                                  int timeoutSec = 90) = 0;
  virtual void log(const std::string& msg) = 0;
  virtual uint64_t monotonicMs() const = 0;
  virtual std::string fontsDir() const = 0;
  virtual std::string dataDir() const = 0;
  virtual std::string booksDir() const = 0;
  virtual std::string vaultDir() const = 0;
  virtual std::string appDir() const = 0;
  virtual std::string logFilePath() const = 0;
};

}  // namespace clara
