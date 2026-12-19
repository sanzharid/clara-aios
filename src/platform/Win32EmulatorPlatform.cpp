#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include "platform/Platform.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <queue>
#include <vector>

namespace fs = std::filesystem;

namespace clara {

namespace {

constexpr int TOUCH_TAP_SLOP_PX = 64;
constexpr int TOUCH_SWIPE_MIN_PX = 90;
constexpr uint64_t TOUCH_SWIPE_MAX_MS = 700;
constexpr uint64_t TOUCH_LONG_PRESS_MS = 750;

std::string quoteWinArg(const std::string& s) {
  std::string out = "\"";
  for (char c : s) {
    if (c == '"') out += "\\\"";
    else out.push_back(c);
  }
  out += "\"";
  return out;
}

std::string makeTempPath(const char* prefix) {
  char dir[MAX_PATH] = {};
  char file[MAX_PATH] = {};
  GetTempPathA(MAX_PATH, dir);
  GetTempFileNameA(dir, prefix, 0, file);
  return std::string(file);
}

bool readAllBytes(const std::string& path, std::string& out) {
  FILE* f = std::fopen(path.c_str(), "rb");
  if (!f) return false;
  out.clear();
  char buf[4096];
  size_t n = 0;
  while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) out.append(buf, n);
  std::fclose(f);
  return true;
}

struct GrayBitmapInfo {
  BITMAPINFOHEADER bmiHeader;
  RGBQUAD bmiColors[256];
};

}  // namespace

class Win32EmulatorPlatform final : public Platform {
 public:
  Win32EmulatorPlatform(std::string fontsDir, std::string dataDir, std::string booksDir,
                        std::string vaultDir, std::string shotsDir)
      : fontsDir_(std::move(fontsDir)),
        dataDir_(std::move(dataDir)),
        booksDir_(std::move(booksDir)),
        vaultDir_(std::move(vaultDir)),
        shotsDir_(std::move(shotsDir)),
        start_(std::chrono::steady_clock::now()),
        frameBuf_(static_cast<size_t>(Canvas::WIDTH) * Canvas::HEIGHT, 255) {}

  ~Win32EmulatorPlatform() override { shutdown(); }

  bool init() override;
  void shutdown() override;
  void present(const uint8_t* grayBuf, Rect dirty, RefreshHint hint) override;
  InputEvent pollEvent(int timeoutMs) override;
  SystemInfo getSystemInfo(bool forceRefresh) override;
  void setFrontlight(int brightness, int warmth, bool on) override;
  void setWifiEnabled(bool on) override;
  void enterSleep() override;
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
  std::string fontsDir() const override { return fontsDir_; }
  std::string dataDir() const override { return dataDir_; }
  std::string booksDir() const override { return booksDir_; }
  std::string vaultDir() const override { return vaultDir_; }
  std::string appDir() const override { return (fs::path(dataDir_) / "ota_app").string(); }
  std::string logFilePath() const override { return (fs::path(dataDir_) / "clara.log").string(); }

  bool windowClosed() const { return closed_; }

 private:
  std::string fontsDir_;
  std::string dataDir_;
  std::string booksDir_;
  std::string vaultDir_;
  std::string shotsDir_;
  std::chrono::steady_clock::time_point start_;

  HWND hwnd_ = nullptr;
  bool closed_ = false;
  std::vector<uint8_t> frameBuf_;
  GrayBitmapInfo bmi_{};
  std::queue<InputEvent> events_;

  bool mouseDown_ = false;
  bool movedBeyondSlop_ = false;
  bool longPressFired_ = false;
  bool dragging_ = false;
  int startX_ = 0;
  int startY_ = 0;
  int curX_ = 0;
  int curY_ = 0;
  uint64_t downAt_ = 0;

  int brightness_ = 40;
  int warmth_ = 20;
  bool lightOn_ = true;
  bool wifiOn_ = true;
  int shotCounter_ = 1;
  std::string lastWfm_ = "GC16";

  static LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
  void clientToCanvas(int cx, int cy, int& sx, int& sy) const;
  void paintWindow(HDC hdc);
  void saveScreenshot();
};

LRESULT CALLBACK Win32EmulatorPlatform::wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  auto* self = reinterpret_cast<Win32EmulatorPlatform*>(GetWindowLongPtrA(hwnd, GWLP_USERDATA));
  if (msg == WM_NCCREATE) {
    auto* cs = reinterpret_cast<CREATESTRUCTA*>(lp);
    self = static_cast<Win32EmulatorPlatform*>(cs->lpCreateParams);
    SetWindowLongPtrA(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    return DefWindowProcA(hwnd, msg, wp, lp);
  }
  if (!self) return DefWindowProcA(hwnd, msg, wp, lp);

  switch (msg) {
    case WM_CLOSE:
      self->closed_ = true;
      self->events_.push({InputEvent::PowerLongExit});
      DestroyWindow(hwnd);
      return 0;

    case WM_DESTROY:
      self->closed_ = true;
      PostQuitMessage(0);
      return 0;

    case WM_SIZING: {
      RECT* r = reinterpret_cast<RECT*>(lp);
      RECT adj{0, 0, 100, 100};
      DWORD style = static_cast<DWORD>(GetWindowLongPtrA(hwnd, GWL_STYLE));
      AdjustWindowRect(&adj, style, FALSE);
      int chromeW = (adj.right - adj.left) - 100;
      int chromeH = (adj.bottom - adj.top) - 100;
      int cw = std::max(320, static_cast<int>(r->right - r->left) - chromeW);
      int ch = (cw * Canvas::HEIGHT) / Canvas::WIDTH;
      if (wp == WMSZ_TOP || wp == WMSZ_BOTTOM) {
        ch = std::max(430, static_cast<int>(r->bottom - r->top) - chromeH);
        cw = (ch * Canvas::WIDTH) / Canvas::HEIGHT;
      }
      r->right = r->left + cw + chromeW;
      r->bottom = r->top + ch + chromeH;
      return TRUE;
    }

    case WM_LBUTTONDOWN: {
      SetCapture(hwnd);
      int sx = 0, sy = 0;
      self->clientToCanvas(static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp)), sx, sy);
      self->mouseDown_ = true;
      self->movedBeyondSlop_ = false;
      self->longPressFired_ = false;
      self->dragging_ = false;
      self->startX_ = sx;
      self->startY_ = sy;
      self->curX_ = sx;
      self->curY_ = sy;
      self->downAt_ = self->monotonicMs();
      return 0;
    }

    case WM_MOUSEMOVE: {
      if (!self->mouseDown_) return 0;
      int sx = 0, sy = 0;
      self->clientToCanvas(static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp)), sx, sy);
      self->curX_ = sx;
      self->curY_ = sy;
      if (std::abs(sx - self->startX_) > TOUCH_TAP_SLOP_PX ||
          std::abs(sy - self->startY_) > TOUCH_TAP_SLOP_PX) {
        self->movedBeyondSlop_ = true;
        self->dragging_ = true;
        self->events_.push({InputEvent::DragMove, sx, sy, self->startX_, self->startY_, sx, sy});
      }
      return 0;
    }

    case WM_LBUTTONUP: {
      if (!self->mouseDown_) return 0;
      ReleaseCapture();
      self->mouseDown_ = false;
      int sx = 0, sy = 0;
      self->clientToCanvas(static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp)), sx, sy);
      self->curX_ = sx;
      self->curY_ = sy;
      uint64_t held = self->monotonicMs() - self->downAt_;
      int dx = sx - self->startX_;
      int dy = sy - self->startY_;
      if (self->longPressFired_) {
        // already sent
      } else if (held <= TOUCH_SWIPE_MAX_MS &&
                 (std::abs(dx) >= TOUCH_SWIPE_MIN_PX || std::abs(dy) >= TOUCH_SWIPE_MIN_PX)) {
        InputEvent ev;
        if (std::abs(dx) > std::abs(dy)) {
          ev.type = (dx > 0) ? InputEvent::SwipeRight : InputEvent::SwipeLeft;
        } else {
          ev.type = (dy > 0) ? InputEvent::SwipeDown : InputEvent::SwipeUp;
        }
        ev.x = sx;
        ev.y = sy;
        ev.startX = self->startX_;
        ev.startY = self->startY_;
        ev.endX = sx;
        ev.endY = sy;
        self->events_.push(ev);
      } else if (self->dragging_) {
        self->events_.push({InputEvent::DragEnd, sx, sy, self->startX_, self->startY_, sx, sy});
      } else if (!self->movedBeyondSlop_) {
        self->events_.push({InputEvent::Tap, self->startX_, self->startY_, self->startX_, self->startY_, self->startX_, self->startY_});
      }
      self->dragging_ = false;
      return 0;
    }

    case WM_RBUTTONUP: {
      int sx = 0, sy = 0;
      self->clientToCanvas(static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp)), sx, sy);
      self->events_.push({InputEvent::LongPress, sx, sy, sx, sy, sx, sy});
      return 0;
    }

    case WM_MOUSEWHEEL: {
      int delta = GET_WHEEL_DELTA_WPARAM(wp);
      self->events_.push({delta > 0 ? InputEvent::SwipeRight : InputEvent::SwipeLeft, 536, 724});
      return 0;
    }

    case WM_KEYDOWN: {
      if (wp == VK_ESCAPE) {
        self->events_.push({InputEvent::Tap, 45, 42});
      } else if (wp == VK_BACK) {
        self->events_.push({InputEvent::KeyBackspace});
      } else if (wp == VK_RETURN) {
        self->events_.push({InputEvent::KeyEnter});
      } else if (wp == VK_F1) {
        self->events_.push({InputEvent::PowerShort});
      } else if (wp == VK_F2) {
        self->events_.push({InputEvent::Tap, 900, 42});
      } else if (wp == VK_F3) {
        self->events_.push({InputEvent::LongPress, 536, 724});
      } else if (wp == VK_F6) {
        self->saveScreenshot();
      } else if (wp == VK_LEFT) {
        self->events_.push({InputEvent::SwipeRight, 536, 724});
      } else if (wp == VK_RIGHT) {
        self->events_.push({InputEvent::SwipeLeft, 536, 724});
      }
      return 0;
    }

    case WM_CHAR: {
      unsigned int ch = static_cast<unsigned int>(wp);
      if (ch >= 32 && ch < 127) {
        InputEvent ev;
        ev.type = InputEvent::KeyChar;
        ev.keyChar = static_cast<char>(ch);
        self->events_.push(ev);
      }
      return 0;
    }

    case WM_PAINT: {
      PAINTSTRUCT ps{};
      HDC hdc = BeginPaint(hwnd, &ps);
      self->paintWindow(hdc);
      EndPaint(hwnd, &ps);
      return 0;
    }
  }
  return DefWindowProcA(hwnd, msg, wp, lp);
}

void Win32EmulatorPlatform::clientToCanvas(int cx, int cy, int& sx, int& sy) const {
  RECT rc{};
  GetClientRect(hwnd_, &rc);
  int cw = std::max(1, static_cast<int>(rc.right - rc.left));
  int ch = std::max(1, static_cast<int>(rc.bottom - rc.top));
  sx = std::clamp((cx * Canvas::WIDTH) / cw, 0, Canvas::WIDTH - 1);
  sy = std::clamp((cy * Canvas::HEIGHT) / ch, 0, Canvas::HEIGHT - 1);
}

void Win32EmulatorPlatform::paintWindow(HDC hdc) {
  RECT rc{};
  GetClientRect(hwnd_, &rc);
  int cw = std::max(1, static_cast<int>(rc.right - rc.left));
  int ch = std::max(1, static_cast<int>(rc.bottom - rc.top));
  SetStretchBltMode(hdc, HALFTONE);
  SetBrushOrgEx(hdc, 0, 0, nullptr);
  StretchDIBits(hdc, 0, 0, cw, ch, 0, 0, Canvas::WIDTH, Canvas::HEIGHT,
                frameBuf_.data(), reinterpret_cast<const BITMAPINFO*>(&bmi_), DIB_RGB_COLORS, SRCCOPY);
}

void Win32EmulatorPlatform::saveScreenshot() {
  std::error_code ec;
  fs::create_directories(shotsDir_, ec);
  char name[64];
  std::snprintf(name, sizeof(name), "emu_shot_%03d.pgm", shotCounter_++);
  fs::path p = fs::path(shotsDir_) / name;
  FILE* f = std::fopen(p.string().c_str(), "wb");
  if (f) {
    std::fprintf(f, "P5\n%d %d\n255\n", Canvas::WIDTH, Canvas::HEIGHT);
    std::fwrite(frameBuf_.data(), 1, frameBuf_.size(), f);
    std::fclose(f);
    log("[EMU] Saved screenshot: " + p.string());
  }
}

bool Win32EmulatorPlatform::init() {
  WSADATA wd{};
  WSAStartup(MAKEWORD(2, 2), &wd);

  std::error_code ec;
  fs::create_directories(dataDir_, ec);
  fs::create_directories(vaultDir_, ec);
  fs::create_directories(booksDir_, ec);

  std::memset(&bmi_, 0, sizeof(bmi_));
  bmi_.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  bmi_.bmiHeader.biWidth = Canvas::WIDTH;
  bmi_.bmiHeader.biHeight = -Canvas::HEIGHT;  // top-down
  bmi_.bmiHeader.biPlanes = 1;
  bmi_.bmiHeader.biBitCount = 8;
  bmi_.bmiHeader.biCompression = BI_RGB;
  for (int i = 0; i < 256; ++i) {
    bmi_.bmiColors[i].rgbRed = static_cast<BYTE>(i);
    bmi_.bmiColors[i].rgbGreen = static_cast<BYTE>(i);
    bmi_.bmiColors[i].rgbBlue = static_cast<BYTE>(i);
  }

  WNDCLASSA wc{};
  wc.lpfnWndProc = wndProc;
  wc.hInstance = GetModuleHandleA(nullptr);
  wc.lpszClassName = "ClaraAiosEmulatorWnd";
  wc.hCursor = LoadCursorA(nullptr, IDC_ARROW);
  RegisterClassA(&wc);

  const int initW = 620;
  const int initH = (initW * Canvas::HEIGHT) / Canvas::WIDTH;
  DWORD style = WS_OVERLAPPEDWINDOW | WS_VISIBLE;
  RECT adj{0, 0, initW, initH};
  AdjustWindowRect(&adj, style, FALSE);

  hwnd_ = CreateWindowExA(
      0, wc.lpszClassName,
      "Clara AIOS v4.1 — Kobo Clara 2E Emulator (1072x1448 @ 300 PPI)",
      style, CW_USEDEFAULT, CW_USEDEFAULT,
      adj.right - adj.left, adj.bottom - adj.top,
      nullptr, nullptr, wc.hInstance, this);
  return hwnd_ != nullptr;
}

void Win32EmulatorPlatform::shutdown() {
  if (hwnd_) {
    DestroyWindow(hwnd_);
    hwnd_ = nullptr;
  }
}

void Win32EmulatorPlatform::present(const uint8_t* grayBuf, Rect /*dirty*/, RefreshHint hint) {
  if (!grayBuf) return;
  std::memcpy(frameBuf_.data(), grayBuf, frameBuf_.size());
  lastWfm_ = (hint == RefreshHint::FullFlash) ? "GC16"
             : (hint == RefreshHint::FastPartial) ? "DU"
                                                  : "REAGL";
  if (hwnd_) {
    char title[160];
    std::snprintf(title, sizeof(title),
                  "Clara AIOS v4.1 — Kobo Clara 2E Emulator [%s] (Esc=Back  F2=Quick  F3=Palette  F6=Snap)",
                  lastWfm_.c_str());
    SetWindowTextA(hwnd_, title);
    InvalidateRect(hwnd_, nullptr, FALSE);
    UpdateWindow(hwnd_);
  }
}

InputEvent Win32EmulatorPlatform::pollEvent(int timeoutMs) {
  MSG msg{};
  while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) {
    if (msg.message == WM_QUIT) {
      closed_ = true;
      return {InputEvent::PowerLongExit};
    }
    TranslateMessage(&msg);
    DispatchMessageA(&msg);
  }

  if (mouseDown_ && !movedBeyondSlop_ && !longPressFired_ &&
      (monotonicMs() - downAt_) >= TOUCH_LONG_PRESS_MS) {
    longPressFired_ = true;
    events_.push({InputEvent::LongPress, startX_, startY_, startX_, startY_, startX_, startY_});
  }

  if (!events_.empty()) {
    InputEvent ev = events_.front();
    events_.pop();
    return ev;
  }

  if (!closed_ && timeoutMs > 0) {
    MsgWaitForMultipleObjects(0, nullptr, FALSE, static_cast<DWORD>(std::min(timeoutMs, 25)), QS_ALLINPUT);
    while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) {
      if (msg.message == WM_QUIT) {
        closed_ = true;
        return {InputEvent::PowerLongExit};
      }
      TranslateMessage(&msg);
      DispatchMessageA(&msg);
    }
  }

  if (!events_.empty()) {
    InputEvent ev = events_.front();
    events_.pop();
    return ev;
  }
  return {};
}

SystemInfo Win32EmulatorPlatform::getSystemInfo(bool /*forceRefresh*/) {
  SystemInfo sys;
  sys.batteryPct = 96;
  sys.charging = false;
  sys.usbConnected = false;
  sys.wifiConnected = wifiOn_;
  sys.wifiSsid = wifiOn_ ? "PC-Host-Net" : "Offline";

  // Discover real local LAN IPv4 for File Drop QR/URL
  sys.ipAddr = "127.0.0.1";
  char host[128] = {};
  if (wifiOn_ && ::gethostname(host, sizeof(host)) == 0) {
    struct addrinfo hints{};
    hints.ai_family = AF_INET;
    struct addrinfo* res = nullptr;
    if (::getaddrinfo(host, nullptr, &hints, &res) == 0 && res) {
      for (auto* p = res; p != nullptr; p = p->ai_next) {
        auto* sin = reinterpret_cast<sockaddr_in*>(p->ai_addr);
        char ipBuf[64] = {};
        if (::inet_ntop(AF_INET, &sin->sin_addr, ipBuf, sizeof(ipBuf))) {
          if (std::strncmp(ipBuf, "127.", 4) != 0) {
            sys.ipAddr = ipBuf;
            break;
          }
        }
      }
      ::freeaddrinfo(res);
    }
  }

  MEMORYSTATUSEX ms{};
  ms.dwLength = sizeof(ms);
  if (GlobalMemoryStatusEx(&ms)) {
    sys.ramTotalMb = static_cast<int>(ms.ullTotalPhys / (1024 * 1024));
    sys.ramUsedMb = static_cast<int>((ms.ullTotalPhys - ms.ullAvailPhys) / (1024 * 1024));
  }

  std::error_code ec;
  auto sp = fs::space(booksDir_, ec);
  if (!ec && sp.capacity > 0) {
    double gb = 1024.0 * 1024.0 * 1024.0;
    sys.storageTotalGb = static_cast<float>(sp.capacity / gb);
    sys.storageUsedGb = static_cast<float>((sp.capacity - sp.available) / gb);
  }

  sys.frontlightBrightness = brightness_;
  sys.frontlightWarmth = warmth_;
  sys.frontlightOn = lightOn_;

  SYSTEMTIME st{};
  GetLocalTime(&st);
  int hr = st.wHour % 12;
  if (hr == 0) hr = 12;
  char tbuf[32];
  std::snprintf(tbuf, sizeof(tbuf), "%d:%02d %s", hr, st.wMinute, st.wHour >= 12 ? "PM" : "AM");
  sys.timeStr = tbuf;
  return sys;
}

void Win32EmulatorPlatform::setFrontlight(int brightness, int warmth, bool on) {
  brightness_ = std::clamp(brightness, 0, 100);
  warmth_ = std::clamp(warmth, 0, 100);
  lightOn_ = on;
}

void Win32EmulatorPlatform::setWifiEnabled(bool on) { wifiOn_ = on; }

void Win32EmulatorPlatform::enterSleep() {
  bool wasLightOn = lightOn_;
  lightOn_ = false;
  log("[EMU] Entering simulated sleep...");
  if (hwnd_) {
    SetWindowTextA(hwnd_, "Clara AIOS v4.1 — [SLEEPING — Press F1 / Space / Click to Wake]");
  }

  bool woke = false;
  MSG msg{};
  while (!woke && !closed_) {
    while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) {
      if (msg.message == WM_QUIT) {
        closed_ = true;
        events_.push({InputEvent::PowerLongExit});
        woke = true;
        break;
      }
      if (msg.message == WM_KEYDOWN &&
          (msg.wParam == VK_F1 || msg.wParam == VK_SPACE || msg.wParam == VK_RETURN || msg.wParam == VK_ESCAPE)) {
        woke = true;
        break;
      }
      if (msg.message == WM_LBUTTONDOWN) {
        woke = true;
        break;
      }
      TranslateMessage(&msg);
      DispatchMessageA(&msg);
    }
    if (!woke && !closed_) {
      MsgWaitForMultipleObjects(0, nullptr, FALSE, 50, QS_ALLINPUT);
    }
  }

  if (!closed_) {
    while (!events_.empty()) events_.pop();
  }
  mouseDown_ = false;
  lightOn_ = wasLightOn;
  log("[EMU] Woke from sleep");
}

bool Win32EmulatorPlatform::httpPostJson(const std::string& url,
                                         const std::vector<std::pair<std::string, std::string>>& headers,
                                         const std::string& body,
                                         int& statusOut,
                                         std::string& respBodyOut,
                                         int timeoutSec) {
  statusOut = 0;
  respBodyOut.clear();
  std::string reqPath = makeTempPath("creq");
  std::string rspPath = makeTempPath("crsp");

  FILE* wf = std::fopen(reqPath.c_str(), "wb");
  if (!wf) return false;
  std::fwrite(body.data(), 1, body.size(), wf);
  std::fclose(wf);

  std::string cmd = "curl.exe -sS --connect-timeout 15 --max-time " + std::to_string(std::max(10, timeoutSec));
  cmd += " -o " + quoteWinArg(rspPath);
  cmd += " -w \"%{http_code}\" -X POST";
  for (const auto& h : headers) {
    cmd += " -H " + quoteWinArg(h.first + ": " + h.second);
  }
  cmd += " --data-binary " + quoteWinArg("@" + reqPath);
  cmd += " " + quoteWinArg(url);

  FILE* pipe = _popen(cmd.c_str(), "r");
  std::string stStr;
  if (pipe) {
    char buf[64];
    while (std::fgets(buf, sizeof(buf), pipe)) stStr += buf;
    _pclose(pipe);
  }
  std::remove(reqPath.c_str());
  readAllBytes(rspPath, respBodyOut);
  std::remove(rspPath.c_str());

  if (!stStr.empty()) statusOut = std::atoi(stStr.c_str());
  return statusOut > 0 || !respBodyOut.empty();
}

bool Win32EmulatorPlatform::httpGet(const std::string& url, int& statusOut,
                                    std::string& respBodyOut, int timeoutSec) {
  statusOut = 0;
  respBodyOut.clear();
  std::string rspPath = makeTempPath("cget");
  std::string cmd = "curl.exe -sS -L --connect-timeout 15 --max-time " +
                    std::to_string(std::max(10, timeoutSec)) +
                    " -A \"ClaraAIOS/4.1\" -o " + quoteWinArg(rspPath) +
                    " -w \"%{http_code}\" " + quoteWinArg(url);

  FILE* pipe = _popen(cmd.c_str(), "r");
  std::string stStr;
  if (pipe) {
    char buf[64];
    while (std::fgets(buf, sizeof(buf), pipe)) stStr += buf;
    _pclose(pipe);
  }
  readAllBytes(rspPath, respBodyOut);
  std::remove(rspPath.c_str());
  if (!stStr.empty()) statusOut = std::atoi(stStr.c_str());
  return statusOut >= 200 && statusOut < 400 && !respBodyOut.empty();
}

bool Win32EmulatorPlatform::httpDownloadToFile(const std::string& url, const std::string& dstPath,
                                               int& statusOut, int timeoutSec) {
  statusOut = 0;
  std::string cmd = "curl.exe -sS -L --connect-timeout 15 --max-time " +
                    std::to_string(std::max(15, timeoutSec)) +
                    " -A \"ClaraAIOS/4.1\" -o " + quoteWinArg(dstPath) +
                    " -w \"%{http_code}\" " + quoteWinArg(url);
  FILE* pipe = _popen(cmd.c_str(), "r");
  std::string stStr;
  if (pipe) {
    char buf[64];
    while (std::fgets(buf, sizeof(buf), pipe)) stStr += buf;
    _pclose(pipe);
  }
  if (!stStr.empty()) statusOut = std::atoi(stStr.c_str());
  std::error_code ec;
  return statusOut >= 200 && statusOut < 400 && fs::exists(dstPath, ec);
}

void Win32EmulatorPlatform::log(const std::string& msg) {
  std::fprintf(stderr, "%s\n", msg.c_str());
}

uint64_t Win32EmulatorPlatform::monotonicMs() const {
  auto dur = std::chrono::steady_clock::now() - start_;
  return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(dur).count());
}

std::unique_ptr<Platform> createWin32EmulatorPlatform(const std::string& fontsDir,
                                                    const std::string& dataDir,
                                                    const std::string& booksDir,
                                                    const std::string& vaultDir,
                                                    const std::string& shotsDir) {
  return std::make_unique<Win32EmulatorPlatform>(fontsDir, dataDir, booksDir, vaultDir, shotsDir);
}

}  // namespace clara
