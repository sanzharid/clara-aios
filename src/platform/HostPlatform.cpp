#include "platform/Platform.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <memory>
#include <queue>

namespace fs = std::filesystem;

namespace clara {

class HostPlatform final : public Platform {
 public:
  HostPlatform(std::string fontsDir, std::string dataDir, std::string booksDir, std::string vaultDir,
               std::string previewOutDir)
      : fontsDir_(std::move(fontsDir)),
        dataDir_(std::move(dataDir)),
        booksDir_(std::move(booksDir)),
        vaultDir_(std::move(vaultDir)),
        previewOutDir_(std::move(previewOutDir)),
        start_(std::chrono::steady_clock::now()) {}

  bool init() override {
    std::error_code ec;
    fs::create_directories(dataDir_, ec);
    fs::create_directories(vaultDir_, ec);
    fs::create_directories(previewOutDir_, ec);
    return true;
  }

  void shutdown() override {}

  void present(const uint8_t* grayBuf, Rect /*dirty*/, RefreshHint /*hint*/) override {
    lastFrame_ = grayBuf;
  }

  void saveSnapshot(const std::string& name, const uint8_t* grayBuf) {
    fs::path out = fs::path(previewOutDir_) / (name + ".pgm");
    FILE* f = std::fopen(out.string().c_str(), "wb");
    if (!f) return;
    std::fprintf(f, "P5\n%d %d\n255\n", Canvas::WIDTH, Canvas::HEIGHT);
    std::fwrite(grayBuf, 1, static_cast<size_t>(Canvas::WIDTH) * Canvas::HEIGHT, f);
    std::fclose(f);
  }

  void pushEvent(const InputEvent& ev) { queue_.push(ev); }

  InputEvent pollEvent(int /*timeoutMs*/) override {
    if (queue_.empty()) return InputEvent{};
    InputEvent ev = queue_.front();
    queue_.pop();
    return ev;
  }

  SystemInfo getSystemInfo(bool /*forceRefresh*/) override { return sys_; }

  void setFrontlight(int brightness, int warmth, bool on) override {
    sys_.frontlightBrightness = brightness;
    sys_.frontlightWarmth = warmth;
    sys_.frontlightOn = on;
  }

  void setWifiEnabled(bool on) override {
    sys_.wifiConnected = on;
    sys_.wifiSsid = on ? "HomeLab-5G" : "Offline";
    sys_.ipAddr = on ? "192.168.1.42" : "";
  }

  void enterSleep() override {
    ++sleepCount_;
    log("[HOST] Sleep triggered");
    if (onEnterSleep_) onEnterSleep_();
  }
  int64_t currentTime() const override { return fakeEpoch_; }
  bool setSystemTime(int64_t epoch) override {
    fakeEpoch_ = epoch;
    return true;
  }
  bool fetchNetworkTime(int64_t& epochOut) override {
    epochOut = 1797883680;  // 2026-12-21 20:08:00 UTC
    return true;
  }
  int sleepCount() const { return sleepCount_; }
  void setOnEnterSleep(std::function<void()> cb) { onEnterSleep_ = std::move(cb); }
  void advanceClock(uint64_t ms) { clockOffsetMs_ += ms; }

  bool httpPostJson(const std::string& /*url*/,
                    const std::vector<std::pair<std::string, std::string>>& /*headers*/,
                    const std::string& /*body*/,
                    int& statusOut,
                    std::string& respBodyOut,
                    int /*timeoutSec*/) override {
    statusOut = 0;
    respBodyOut.clear();
    return false;
  }

  bool httpGet(const std::string& url,
               int& statusOut,
               std::string& respBodyOut,
               int /*timeoutSec*/) override {
    statusOut = 200;
    if (url.find("opds") != std::string::npos) {
      respBodyOut =
          "<feed xmlns=\"http://www.w3.org/2005/Atom\">"
          "<entry><title>Meditations</title><author><name>Marcus Aurelius</name></author>"
          "<link rel=\"http://opds-spec.org/acquisition\" type=\"application/epub+zip\" href=\"https://standardebooks.org/ebooks/marcus-aurelius/meditations/george-long/downloads/marcus-aurelius_meditations_george-long.epub\"/></entry>"
          "<entry><title>The Art of War</title><author><name>Sun Tzu</name></author>"
          "<link rel=\"http://opds-spec.org/acquisition\" type=\"application/epub+zip\" href=\"https://standardebooks.org/ebooks/sun-tzu/the-art-of-war/lionel-giles/downloads/sun-tzu_the-art-of-war_lionel-giles.epub\"/></entry>"
          "</feed>";
      return true;
    }
    respBodyOut =
        "<html><head><title>E-Ink Cognition &amp; Calm Computing</title></head><body>"
        "<h1>Calm Reading on Reflective Displays</h1>"
        "<p>Electronic paper reflects ambient light much like ink on cotton paper. Without a flickering backlight, "
        "long-form reading restores sustained attention and comprehension.</p>"
        "<p>In Clara AIOS Reader Mode, navigation links are extracted cleanly into a touch-friendly drawer so you can "
        "explore references without visual clutter, synthesize key ideas, or save articles directly to your Second Brain.</p>"
        "<a href=\"https://en.wikipedia.org/wiki/Electronic_paper\">Electronic paper — Wikipedia</a>"
        "<a href=\"https://standardebooks.org/\">Standard Ebooks Catalog</a>"
        "</body></html>";
    return true;
  }

  bool httpDownloadToFile(const std::string& /*url*/,
                          const std::string& dstPath,
                          int& statusOut,
                          int /*timeoutSec*/) override {
    statusOut = 200;
    FILE* f = std::fopen(dstPath.c_str(), "wb");
    if (!f) return false;
    const char* txt = "Sample downloaded cloud book text.";
    std::fwrite(txt, 1, 34, f);
    std::fclose(f);
    return true;
  }

  void log(const std::string& msg) override {
    std::fprintf(stderr, "%s\n", msg.c_str());
    logs_.push_back(msg);
  }

  uint64_t monotonicMs() const override {
    auto dur = std::chrono::steady_clock::now() - start_;
    return clockOffsetMs_ +
           static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(dur).count());
  }

  std::string fontsDir() const override { return fontsDir_; }
  std::string dataDir() const override { return dataDir_; }
  std::string booksDir() const override { return booksDir_; }
  std::string vaultDir() const override { return vaultDir_; }
  std::string appDir() const override { return (fs::path(dataDir_) / "ota_app").string(); }
  std::string logFilePath() const override { return (fs::path(dataDir_) / "clara.log").string(); }

 private:
  std::string fontsDir_;
  std::string dataDir_;
  std::string booksDir_;
  std::string vaultDir_;
  std::string previewOutDir_;
  std::chrono::steady_clock::time_point start_;
  const uint8_t* lastFrame_ = nullptr;
  std::queue<InputEvent> queue_;
  SystemInfo sys_{
      96, false, false, true, "Wi-Fi", "192.168.1.42", 680, 1200, 14.2f, 32.0f, 35, 20, true, "11:34 AM", "Fri, Dec 18", 3, -61};
  std::vector<std::string> logs_;
  int sleepCount_ = 0;
  int64_t fakeEpoch_ = 1797883680;
  uint64_t clockOffsetMs_ = 0;
  std::function<void()> onEnterSleep_;
};

std::unique_ptr<Platform> createHostPlatform(const std::string& fontsDir,
                                           const std::string& dataDir,
                                           const std::string& booksDir,
                                           const std::string& vaultDir,
                                           const std::string& previewOutDir) {
  return std::make_unique<HostPlatform>(fontsDir, dataDir, booksDir, vaultDir, previewOutDir);
}

void hostSaveSnapshot(Platform& p, const std::string& name, const uint8_t* grayBuf) {
  static_cast<HostPlatform&>(p).saveSnapshot(name, grayBuf);
}

void hostPushEvent(Platform& p, const InputEvent& ev) {
  static_cast<HostPlatform&>(p).pushEvent(ev);
}

int hostGetSleepCount(Platform& p) {
  return static_cast<HostPlatform&>(p).sleepCount();
}

void hostSetOnEnterSleep(Platform& p, std::function<void()> cb) {
  static_cast<HostPlatform&>(p).setOnEnterSleep(std::move(cb));
}

void hostAdvanceClock(Platform& p, uint64_t ms) {
  static_cast<HostPlatform&>(p).advanceClock(ms);
}

}  // namespace clara
