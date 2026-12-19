#include "net/FileDropServer.h"
#include "net/OtaUpdater.h"
#include "vibe/VibeRuntime.h"

#include <map>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace clara {

namespace {

#if defined(_WIN32)
using SocketHandle = SOCKET;
constexpr SocketHandle kInvalidSocket = INVALID_SOCKET;
void closeSocket(SocketHandle fd) {
  if (fd != INVALID_SOCKET) ::closesocket(fd);
}
void shutdownSocket(SocketHandle fd) {
  if (fd != INVALID_SOCKET) ::shutdown(fd, SD_BOTH);
}
bool pollSocketReadable(SocketHandle fd, int timeoutMs) {
  fd_set rfds;
  FD_ZERO(&rfds);
  FD_SET(fd, &rfds);
  timeval tv{};
  tv.tv_sec = timeoutMs / 1000;
  tv.tv_usec = (timeoutMs % 1000) * 1000;
  return ::select(0, &rfds, nullptr, nullptr, &tv) > 0;
}
int sockRecv(SocketHandle fd, char* buf, int len) {
  return ::recv(fd, buf, len, 0);
}
int sockSend(SocketHandle fd, const char* buf, int len) {
  return ::send(fd, buf, len, 0);
}
bool ensureWsa() {
  static bool inited = []() {
    WSADATA wd{};
    return ::WSAStartup(MAKEWORD(2, 2), &wd) == 0;
  }();
  return inited;
}
#else
using SocketHandle = int;
constexpr SocketHandle kInvalidSocket = -1;
void closeSocket(SocketHandle fd) {
  if (fd >= 0) ::close(fd);
}
void shutdownSocket(SocketHandle fd) {
  if (fd >= 0) ::shutdown(fd, SHUT_RDWR);
}
bool pollSocketReadable(SocketHandle fd, int timeoutMs) {
  struct pollfd pfd { fd, POLLIN, 0 };
  return ::poll(&pfd, 1, timeoutMs) > 0;
}
int sockRecv(SocketHandle fd, char* buf, int len) {
  return static_cast<int>(::recv(fd, buf, static_cast<size_t>(len), 0));
}
int sockSend(SocketHandle fd, const char* buf, int len) {
  return static_cast<int>(::send(fd, buf, static_cast<size_t>(len), 0));
}
bool ensureWsa() { return true; }
#endif

std::string sanitizeFilename(const std::string& raw) {
  std::string base = raw;
  size_t sl = base.find_last_of("/\\");
  if (sl != std::string::npos) base = base.substr(sl + 1);
  std::string clean;
  for (unsigned char ch : base) {
    if (ch < 32 || ch == '"' || ch == '\'' || ch == '<' || ch == '>' || ch == '|' || ch == '*' || ch == '?') {
      continue;
    }
    clean.push_back(static_cast<char>(ch));
  }
  while (!clean.empty() && clean[0] == '.') clean.erase(clean.begin());
  if (clean.empty()) clean = "upload.bin";
  return clean;
}

std::string urlDecodeForm(const std::string& s) {
  std::string out;
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '+') {
      out.push_back(' ');
    } else if (s[i] == '%' && i + 2 < s.size()) {
      char hex[3] = {s[i + 1], s[i + 2], '\0'};
      char* endPtr = nullptr;
      unsigned long v = std::strtoul(hex, &endPtr, 16);
      if (endPtr == hex + 2) {
        out.push_back(static_cast<char>(v));
        i += 2;
      } else {
        out.push_back(s[i]);
      }
    } else {
      out.push_back(s[i]);
    }
  }
  return out;
}

std::string htmlEscape(const std::string& s) {
  std::string out;
  for (char c : s) {
    if (c == '&') out += "&amp;";
    else if (c == '<') out += "&lt;";
    else if (c == '>') out += "&gt;";
    else if (c == '"') out += "&quot;";
    else out.push_back(c);
  }
  return out;
}

std::string lowerAscii(std::string s) {
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

std::string jsonEscape(const std::string& s) {
  std::string out;
  for (char c : s) {
    if (c == '\\') out += "\\\\";
    else if (c == '"') out += "\\\"";
    else if (c == '\n') out += "\\n";
    else if (c == '\r') out += "\\r";
    else out.push_back(c);
  }
  return out;
}

std::string extractMultipartFileBytes(const std::string& body, const std::string& contentType) {
  size_t bpos = contentType.find("boundary=");
  if (bpos == std::string::npos) return {};
  std::string boundary = contentType.substr(bpos + 9);
  if (!boundary.empty() && boundary.front() == '"') boundary = boundary.substr(1);
  size_t q = boundary.find_first_of("\"; \r\n");
  if (q != std::string::npos) boundary = boundary.substr(0, q);
  const std::string delim = "--" + boundary;
  const std::string partBreak = "\r\n" + delim;

  size_t pos = 0;
  while (true) {
    size_t startB = body.find(delim, pos);
    if (startB == std::string::npos) break;
    pos = startB + delim.size();
    if (pos + 2 <= body.size() && body[pos] == '-' && body[pos + 1] == '-') break;
    if (pos + 2 <= body.size() && body[pos] == '\r' && body[pos + 1] == '\n') pos += 2;
    size_t hdrEnd = body.find("\r\n\r\n", pos);
    if (hdrEnd == std::string::npos) break;
    std::string pHdr = body.substr(pos, hdrEnd - pos);
    size_t dataStart = hdrEnd + 4;
    size_t nextB = body.find(partBreak, dataStart);
    if (nextB == std::string::npos) break;
    if (pHdr.find("filename=\"") != std::string::npos) {
      return body.substr(dataStart, nextB - dataStart);
    }
    pos = nextB + 2;
  }
  return {};
}

bool sendAll(SocketHandle fd, const char* data, size_t len) {
  size_t sent = 0;
  while (sent < len) {
    int n = sockSend(fd, data + sent, static_cast<int>(len - sent));
    if (n <= 0) return false;
    sent += static_cast<size_t>(n);
  }
  return true;
}

void sendResponse(SocketHandle fd, const char* status, const char* ctype, const std::string& body) {
  std::ostringstream oss;
  oss << "HTTP/1.1 " << status << "\r\n"
      << "Content-Type: " << ctype << "\r\n"
      << "Content-Length: " << body.size() << "\r\n"
      << "Connection: close\r\n\r\n";
  std::string hdr = oss.str();
  sendAll(fd, hdr.data(), hdr.size());
  if (!body.empty()) sendAll(fd, body.data(), body.size());
}

}  // namespace

FileDropServer::~FileDropServer() { stop(); }

bool FileDropServer::consumeUploadsDirty() { return uploadsDirty_.exchange(false); }

std::vector<std::string> FileDropServer::recentUploads() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return recentUploads_;
}

std::string FileDropServer::consumeReceivedUrl() {
  std::lock_guard<std::mutex> lock(mutex_);
  std::string u = std::move(receivedUrl_);
  receivedUrl_.clear();
  return u;
}

std::string FileDropServer::peekReceivedUrl() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return receivedUrl_;
}

bool FileDropServer::consumeOtaRestartRequested() {
  return otaRestartPending_.exchange(false);
}

std::string FileDropServer::lastOtaStatus() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return lastOtaStatus_;
}

bool FileDropServer::consumeVibeAction(VibeWebAction& out) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (vibeQueue_.empty()) return false;
  out = std::move(vibeQueue_.front());
  vibeQueue_.erase(vibeQueue_.begin());
  return true;
}

bool FileDropServer::start(const std::string& booksDir, const std::string& vaultDir, int port,
                           const std::string& appDir, const std::string& dataDir) {
  if (running_.load()) return true;
  if (!ensureWsa()) return false;
  booksDir_ = booksDir;
  vaultDir_ = vaultDir;
  appDir_ = appDir;
  dataDir_ = dataDir;
  port_ = port;

  SocketHandle fd = ::socket(AF_INET, SOCK_STREAM, 0);
  if (fd == kInvalidSocket) return false;
  int yes = 1;
  ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&yes), sizeof(yes));

  struct sockaddr_in addr {};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = INADDR_ANY;
  addr.sin_port = htons(static_cast<uint16_t>(port_));
  if (::bind(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) != 0) {
    closeSocket(fd);
    return false;
  }
  if (::listen(fd, 8) != 0) {
    closeSocket(fd);
    return false;
  }

  listenFd_ = static_cast<int>(fd);
  stopRequested_.store(false);
  running_.store(true);
  worker_ = std::thread([this]() { serveLoop(); });
  return true;
}

void FileDropServer::stop() {
  if (!running_.load()) return;
  stopRequested_.store(true);
  SocketHandle fd = static_cast<SocketHandle>(listenFd_);
  listenFd_ = -1;
  if (fd != kInvalidSocket) {
    shutdownSocket(fd);
    closeSocket(fd);
  }
  if (worker_.joinable()) worker_.join();
  running_.store(false);
}

void FileDropServer::serveLoop() {
  SocketHandle lfd = static_cast<SocketHandle>(listenFd_);
  while (!stopRequested_.load() && listenFd_ >= 0) {
    if (!pollSocketReadable(lfd, 250)) continue;
    struct sockaddr_in cli {};
    socklen_t cliLen = sizeof(cli);
    SocketHandle cfd = ::accept(lfd, reinterpret_cast<struct sockaddr*>(&cli), &cliLen);
    if (cfd != kInvalidSocket) {
      handleClient(static_cast<int>(cfd));
      closeSocket(cfd);
    }
  }
}

void FileDropServer::handleClient(int clientFd) {
  SocketHandle cfd = static_cast<SocketHandle>(clientFd);
  std::string headBuf;
  char tmp[4096];
  size_t hdrEnd = std::string::npos;
  while (headBuf.size() < 32768) {
    int n = sockRecv(cfd, tmp, sizeof(tmp));
    if (n <= 0) break;
    headBuf.append(tmp, static_cast<size_t>(n));
    hdrEnd = headBuf.find("\r\n\r\n");
    if (hdrEnd != std::string::npos) break;
  }
  if (hdrEnd == std::string::npos) return;

  std::string hdrText = headBuf.substr(0, hdrEnd);
  std::string leftover = headBuf.substr(hdrEnd + 4);

  std::istringstream iss(hdrText);
  std::string method, path;
  iss >> method >> path;

  std::string contentType;
  std::string expectedSha256;
  size_t contentLength = 0;
  std::string line;
  std::getline(iss, line);
  while (std::getline(iss, line)) {
    std::string low = lowerAscii(line);
    if (low.rfind("content-length:", 0) == 0) {
      contentLength = static_cast<size_t>(std::strtoull(line.c_str() + 15, nullptr, 10));
    } else if (low.rfind("content-type:", 0) == 0) {
      contentType = line.substr(13);
      while (!contentType.empty() && (contentType.front() == ' ' || contentType.back() == '\r')) {
        if (contentType.front() == ' ') contentType.erase(contentType.begin());
        else contentType.pop_back();
      }
    } else if (low.rfind("x-clara-sha256:", 0) == 0) {
      expectedSha256 = line.substr(15);
      while (!expectedSha256.empty() &&
             (expectedSha256.front() == ' ' || expectedSha256.back() == '\r' || expectedSha256.back() == ' ')) {
        if (expectedSha256.front() == ' ') expectedSha256.erase(expectedSha256.begin());
        else expectedSha256.pop_back();
      }
    }
  }

  std::string routePath = path;
  std::string queryStr;
  size_t qPos = path.find('?');
  if (qPos != std::string::npos) {
    routePath = path.substr(0, qPos);
    queryStr = path.substr(qPos + 1);
  }

  if (method == "GET" && routePath == "/ota-status") {
    std::ostringstream js;
    js << "{\"version\":\"4.2\",\"otaReady\":" << (appDir_.empty() ? "false" : "true")
       << ",\"appDir\":\"" << jsonEscape(appDir_) << "\"}";
    sendResponse(cfd, "200 OK", "application/json", js.str());
    return;
  }

  if (method == "POST" && routePath == "/ota-update") {
    if (appDir_.empty()) {
      sendResponse(cfd, "400 Bad Request", "application/json",
                   "{\"ok\":false,\"error\":\"OTA app directory not configured\"}");
      return;
    }
    constexpr size_t kMaxOtaBytes = 25u * 1024u * 1024u;
    if (contentLength > kMaxOtaBytes) {
      sendResponse(cfd, "400 Bad Request", "application/json",
                   "{\"ok\":false,\"error\":\"OTA payload too large (>25MB)\"}");
      return;
    }

    std::string body = std::move(leftover);
    if (contentLength > 0) {
      body.reserve(std::min<size_t>(contentLength, kMaxOtaBytes));
    }
    while ((contentLength == 0 || body.size() < contentLength) && body.size() < kMaxOtaBytes) {
      char buf[16384];
      size_t toRead = (contentLength > 0) ? std::min(sizeof(buf), contentLength - body.size()) : sizeof(buf);
      int n = sockRecv(cfd, buf, static_cast<int>(toRead));
      if (n <= 0) break;
      body.append(buf, static_cast<size_t>(n));
    }

    std::string payload = body;
    if (lowerAscii(contentType).find("multipart/form-data") != std::string::npos) {
      payload = extractMultipartFileBytes(body, contentType);
    }

    bool noRestart = (queryStr.find("restart=0") != std::string::npos);
    OtaResult res = applyOtaPayload(appDir_,
                                    reinterpret_cast<const uint8_t*>(payload.data()),
                                    payload.size(),
                                    expectedSha256);
    {
      std::lock_guard<std::mutex> lock(mutex_);
      lastOtaStatus_ = res.message;
    }
    if (!res.ok) {
      std::ostringstream js;
      js << "{\"ok\":false,\"error\":\"" << jsonEscape(res.message) << "\"}";
      sendResponse(cfd, "400 Bad Request", "application/json", js.str());
      return;
    }
    if (!noRestart) {
      otaRestartPending_.store(true);
    }
    std::ostringstream js;
    js << "{\"ok\":true,\"sha256\":\"" << res.sha256 << "\",\"filesUpdated\":"
       << res.filesUpdated << ",\"restarting\":" << (noRestart ? "false" : "true") << "}";
    sendResponse(cfd, "200 OK", "application/json", js.str());
    return;
  }

  if (method == "GET" && routePath == "/studio") {
    std::ostringstream html;
    html << "<!doctype html><html><head><meta charset='utf-8'><meta name='viewport' content='width=device-width,initial-scale=1'>"
         << "<title>Clara Vibe Studio</title>"
         << "<style>body{font-family:system-ui,sans-serif;max-width:720px;margin:20px auto;padding:0 16px;background:#f4f4f4;color:#111}"
         << ".card{background:#fff;border:2px solid #111;border-radius:14px;padding:18px;margin:16px 0}"
         << ".badge{display:inline-block;background:#111;color:#fff;padding:3px 10px;border-radius:99px;font-size:12px;font-weight:700}"
         << "h1{font-size:24px;margin:0 0 6px}h3{margin:0 0 8px}label{display:block;font-weight:600;font-size:14px;margin-top:10px}"
         << "button,input,select,textarea{font-size:16px;padding:10px;border-radius:8px;border:1.5px solid #333;width:100%;box-sizing:border-box;margin:6px 0;font-family:inherit}"
         << "button{background:#111;color:#fff;font-weight:700;cursor:pointer}.sec{background:#eee;color:#111}a{color:#111}</style></head><body>"
         << "<h1>✦ Clara Vibe Studio</h1><p><a href='/'>← Back to Wi-Fi Transfer</a> · Design-first Lua 5.4 apps for your e-reader</p>"
         << "<div class='card'><h3>Vibe Code a New App</h3>"
         << "<form method='POST' action='/studio/generate'>"
         << "<textarea name='prompt' rows='3' placeholder='e.g. Build a live weather dashboard with hourly sparkline and wind compass' required></textarea>"
         << "<button type='submit'>✦ Generate on Device</button></form></div>";

    if (!dataDir_.empty()) {
      auto apps = VibeRuntime::listApps(dataDir_);
      for (const auto& sum : apps) {
        VibeAppManifest m;
        if (!VibeRuntime::loadManifest(dataDir_, sum.id, m)) continue;
        auto cfg = VibeRuntime::loadConfig(dataDir_, sum.id);
        auto sec = VibeRuntime::loadSecrets(dataDir_, sum.id);
        html << "<div class='card'><span class='badge'>" << (sum.missingRequired ? "SETUP NEEDED" : "READY")
             << "</span> <h3 style='display:inline;margin-left:8px'>" << htmlEscape(m.name) << "</h3>"
             << "<p style='color:#555;margin:6px 0'>" << htmlEscape(m.subtitle) << "</p>";
        if (!m.fields.empty()) {
          html << "<form method='POST' action='/studio/config'>"
               << "<input type='hidden' name='app_id' value='" << htmlEscape(m.id) << "'>";
          for (const auto& f : m.fields) {
            bool isSec = (f.type == "secret");
            std::string val = isSec ? "" : cfg[f.key];
            if (val.empty() && !isSec) val = f.defaultVal;
            html << "<label>" << htmlEscape(f.label) << (f.required ? " *" : "") << "</label>";
            if (f.type == "choice" && !f.options.empty()) {
              html << "<select name='f_" << htmlEscape(f.key) << "'>";
              for (const auto& opt : f.options) {
                html << "<option value='" << htmlEscape(opt) << "'" << (opt == val ? " selected" : "") << ">"
                     << htmlEscape(opt) << "</option>";
              }
              html << "</select>";
            } else {
              std::string ph = isSec && !sec[f.key].empty() ? "Configured (leave blank to keep)" : f.placeholder;
              html << "<input type='" << (isSec ? "password" : (f.type == "number" ? "number" : "text"))
                   << "' name='f_" << htmlEscape(f.key) << "' value='" << htmlEscape(val)
                   << "' placeholder='" << htmlEscape(ph) << "'>";
            }
          }
          html << "<button type='submit' class='sec'>Save Configuration</button></form>";
        }
        html << "<form method='POST' action='/studio/refine' style='margin-top:12px'>"
             << "<input type='hidden' name='app_id' value='" << htmlEscape(m.id) << "'>"
             << "<input type='text' name='instruction' placeholder='Refine design or add feature...' required>"
             << "<button type='submit'>✦ Refine " << htmlEscape(m.name) << "</button></form></div>";
      }
    }
    html << "</body></html>";
    sendResponse(cfd, "200 OK", "text/html; charset=utf-8", html.str());
    return;
  }

  if (method == "POST" && (routePath == "/studio/generate" || routePath == "/studio/refine" || routePath == "/studio/config")) {
    std::string body = leftover;
    while (body.size() < contentLength && body.size() < 32768) {
      int n = sockRecv(cfd, tmp, sizeof(tmp));
      if (n <= 0) break;
      body.append(tmp, static_cast<size_t>(n));
    }
    std::map<std::string, std::string> form;
    size_t pos = 0;
    while (pos < body.size()) {
      size_t amp = body.find('&', pos);
      std::string pair = (amp == std::string::npos) ? body.substr(pos) : body.substr(pos, amp - pos);
      size_t eq = pair.find('=');
      if (eq != std::string::npos) {
        form[urlDecodeForm(pair.substr(0, eq))] = urlDecodeForm(pair.substr(eq + 1));
      }
      if (amp == std::string::npos) break;
      pos = amp + 1;
    }

    if (routePath == "/studio/generate") {
      std::string prompt = form["prompt"];
      if (!prompt.empty()) {
        std::lock_guard<std::mutex> lock(mutex_);
        vibeQueue_.push_back({"generate", "", prompt});
      }
      sendResponse(cfd, "200 OK", "text/html; charset=utf-8",
                   "<html><body style='font-family:system-ui;max-width:540px;margin:32px auto'>"
                   "<h2>✦ Generation queued on Clara AIOS!</h2><p>Watch your e-reader screen.</p>"
                   "<p><a href='/studio'>← Back to Vibe Studio</a></p></body></html>");
      return;
    }

    if (routePath == "/studio/refine") {
      std::string appId = VibeRuntime::sanitizeAppId(form["app_id"]);
      std::string instr = form["instruction"];
      if (!appId.empty() && !instr.empty()) {
        std::lock_guard<std::mutex> lock(mutex_);
        vibeQueue_.push_back({"refine", appId, instr});
      }
      sendResponse(cfd, "200 OK", "text/html; charset=utf-8",
                   "<html><body style='font-family:system-ui;max-width:540px;margin:32px auto'>"
                   "<h2>✦ Refinement queued on Clara AIOS!</h2><p>Watch your e-reader screen.</p>"
                   "<p><a href='/studio'>← Back to Vibe Studio</a></p></body></html>");
      return;
    }

    // POST /studio/config
    std::string appId = VibeRuntime::sanitizeAppId(form["app_id"]);
    if (!dataDir_.empty() && !appId.empty()) {
      VibeAppManifest m;
      if (VibeRuntime::loadManifest(dataDir_, appId, m)) {
        auto cfg = VibeRuntime::loadConfig(dataDir_, appId);
        auto sec = VibeRuntime::loadSecrets(dataDir_, appId);
        std::string oldAddr = cfg["home_address"];
        for (const auto& f : m.fields) {
          auto it = form.find("f_" + f.key);
          if (it == form.end()) continue;
          if (f.type == "secret") {
            if (!it->second.empty()) sec[f.key] = it->second;
          } else {
            cfg[f.key] = it->second;
          }
        }
        if (cfg["home_address"] != oldAddr) {
          cfg.erase("_geo_addr");
          cfg.erase("_geo_lat");
          cfg.erase("_geo_lon");
          cfg.erase("_geo_label");
        }
        VibeRuntime::saveConfig(dataDir_, appId, cfg);
        VibeRuntime::saveSecrets(dataDir_, appId, sec);
        std::lock_guard<std::mutex> lock(mutex_);
        vibeQueue_.push_back({"config_updated", appId, ""});
      }
    }
    sendResponse(cfd, "200 OK", "text/html; charset=utf-8",
                 "<html><body style='font-family:system-ui;max-width:540px;margin:32px auto'>"
                 "<h2>✓ App settings saved!</h2><p>Clara AIOS will refresh automatically.</p>"
                 "<p><a href='/studio'>← Back to Vibe Studio</a></p></body></html>");
    return;
  }

  if (method == "GET" && routePath == "/") {
    std::ostringstream html;
    html << "<!doctype html><html><head><meta charset='utf-8'><meta name='viewport' content='width=device-width,initial-scale=1'>"
         << "<title>Clara AIOS File Drop</title>"
         << "<style>body{font-family:system-ui,sans-serif;max-width:640px;margin:24px auto;padding:0 16px;background:#f7f7f7;color:#111}"
         << ".card{background:#fff;border:2px solid #111;border-radius:14px;padding:18px;margin:16px 0}"
         << "h1{font-size:22px;margin:0 0 8px}button,input,select{font-size:16px;padding:10px;border-radius:8px;border:1px solid #333;width:100%;box-sizing:border-box;margin:6px 0}"
         << "button{background:#111;color:#fff;font-weight:700;cursor:pointer}a{color:#111}</style></head><body>"
         << "<h1>✦ Clara AIOS v4.2 — Wi-Fi Transfer</h1>"
         << "<div class='card' style='background:#111;color:#fff'><h3>✦ Clara Vibe Studio</h3>"
         << "<p>Vibe-code custom E-Ink apps with Gemini, refine designs, and paste addresses or API keys.</p>"
         << "<a href='/studio' style='display:block;text-align:center;background:#fff;color:#111;padding:12px;border-radius:10px;font-weight:700;text-decoration:none'>Open Vibe Studio →</a></div>"
         << "<div class='card'><h3>Upload Books, Manga &amp; Docs</h3>"
         << "<p>Supported: EPUB, KEPUB, CBZ, PDF, FB2, HTML, RTF, TXT, MD, JPG/PNG</p>"
         << "<form method='POST' action='/upload' enctype='multipart/form-data'>"
         << "<label>Destination Folder:<select name='dest'><option value='Downloads'>/Downloads</option>"
#ifdef CLARA_KINDLE
         << "<option value='Manga'>/Manga</option><option value=''>/ (Kindle Root)</option>"
#else
         << "<option value='Manga'>/Manga</option><option value=''>/ (Kobo Root)</option>"
#endif
         << "<option value='Transcripts'>/Transcripts</option></select></label>"
         << "<input type='file' name='file' multiple required>"
         << "<button type='submit'>Send to Clara AIOS</button></form></div>"
         << "<div class='card'><h3>Send Web Link to Clara Browser</h3>"
         << "<form method='POST' action='/send-url'>"
         << "<input type='url' name='url' placeholder='https://en.wikipedia.org/wiki/...' required>"
         << "<button type='submit'>Push URL to Clara</button></form></div>"
         << "<div class='card'><h3>ClaraVault Exports</h3><ul>";

    std::error_code ec;
    if (fs::is_directory(vaultDir_, ec)) {
      for (const auto& e : fs::directory_iterator(vaultDir_, ec)) {
        if (e.is_regular_file(ec)) {
          std::string fn = e.path().filename().string();
          html << "<li><a href='/vault/" << htmlEscape(fn) << "'>" << htmlEscape(fn) << "</a></li>";
        }
      }
    }
    html << "</ul></div>"
         << "<div class='card'><h3>Over-The-Air Firmware Update (v4.2)</h3>"
         << "<p>Upload <code>clara-ota.zip</code> or static ARM <code>clara-aios</code> binary to update without a USB cable.</p>"
         << "<form method='POST' action='/ota-update' enctype='multipart/form-data'>"
         << "<input type='file' name='file' required>"
         << "<button type='submit'>Install Update &amp; Restart</button></form></div>"
         << "</body></html>";
    sendResponse(cfd, "200 OK", "text/html; charset=utf-8", html.str());
    return;
  }

  if (method == "GET" && path.rfind("/vault/", 0) == 0) {
    std::string fn = sanitizeFilename(path.substr(7));
    fs::path fp = fs::path(vaultDir_) / fn;
    std::ifstream ifs(fp, std::ios::binary);
    if (!ifs) {
      sendResponse(cfd, "404 Not Found", "text/plain", "Not found");
      return;
    }
    std::ostringstream oss;
    oss << ifs.rdbuf();
    sendResponse(cfd, "200 OK", "application/octet-stream", oss.str());
    return;
  }

  if (method == "POST" && path == "/send-url") {
    std::string body = leftover;
    while (body.size() < contentLength && body.size() < 8192) {
      int n = sockRecv(cfd, tmp, sizeof(tmp));
      if (n <= 0) break;
      body.append(tmp, static_cast<size_t>(n));
    }
    size_t p = body.find("url=");
    if (p != std::string::npos) {
      std::string rawUrl = body.substr(p + 4);
      size_t amp = rawUrl.find('&');
      if (amp != std::string::npos) rawUrl = rawUrl.substr(0, amp);
      std::string decoded = urlDecodeForm(rawUrl);
      if (!decoded.empty()) {
        std::lock_guard<std::mutex> lock(mutex_);
        receivedUrl_ = decoded;
      }
    }
    sendResponse(cfd, "200 OK", "text/html; charset=utf-8",
                 "<html><body><h2>URL sent to Clara AIOS!</h2><p><a href='/'>Back</a></p></body></html>");
    return;
  }

  if (method == "POST" && path == "/upload") {
    size_t bpos = contentType.find("boundary=");
    if (bpos == std::string::npos) {
      sendResponse(cfd, "400 Bad Request", "text/plain", "Missing multipart boundary");
      return;
    }
    std::string boundary = contentType.substr(bpos + 9);
    if (!boundary.empty() && boundary.front() == '"') boundary = boundary.substr(1);
    size_t q = boundary.find_first_of("\"; \r\n");
    if (q != std::string::npos) boundary = boundary.substr(0, q);
    const std::string delim = "--" + boundary;
    const std::string partBreak = "\r\n" + delim;

    size_t remaining = (contentLength > leftover.size()) ? (contentLength - leftover.size()) : 0;
    std::string streamBuf = std::move(leftover);
    std::string destSub = "Downloads";
    std::vector<std::string> savedFiles;

    auto refill = [&](size_t minBytes) -> bool {
      while (streamBuf.size() < minBytes && remaining > 0) {
        char buf[16384];
        size_t toRead = std::min(sizeof(buf), remaining);
        int n = sockRecv(cfd, buf, static_cast<int>(toRead));
        if (n <= 0) {
          remaining = 0;
          break;
        }
        streamBuf.append(buf, static_cast<size_t>(n));
        remaining -= static_cast<size_t>(n);
      }
      return !streamBuf.empty();
    };

    while (refill(delim.size() + 64)) {
      size_t startB = streamBuf.find(delim);
      if (startB == std::string::npos) break;
      streamBuf.erase(0, startB + delim.size());
      if (streamBuf.size() >= 2 && streamBuf[0] == '-' && streamBuf[1] == '-') break;
      if (streamBuf.size() >= 2 && streamBuf[0] == '\r' && streamBuf[1] == '\n') streamBuf.erase(0, 2);

      while (streamBuf.find("\r\n\r\n") == std::string::npos && remaining > 0 && streamBuf.size() < 32768) {
        refill(streamBuf.size() + 1024);
      }
      size_t pHdrEnd = streamBuf.find("\r\n\r\n");
      if (pHdrEnd == std::string::npos) break;
      std::string pHdr = streamBuf.substr(0, pHdrEnd);
      streamBuf.erase(0, pHdrEnd + 4);

      std::string fieldName;
      std::string fileName;
      size_t np = pHdr.find("name=\"");
      if (np != std::string::npos) {
        size_t ne = pHdr.find('"', np + 6);
        if (ne != std::string::npos) fieldName = pHdr.substr(np + 6, ne - (np + 6));
      }
      size_t fp = pHdr.find("filename=\"");
      if (fp != std::string::npos) {
        size_t fe = pHdr.find('"', fp + 10);
        if (fe != std::string::npos) fileName = pHdr.substr(fp + 10, fe - (fp + 10));
      }

      FILE* outFile = nullptr;
      std::string cleanName;
      std::string fieldVal;
      if (!fileName.empty()) {
        cleanName = sanitizeFilename(fileName);
        fs::path targetDir = destSub.empty() ? fs::path(booksDir_) : (fs::path(booksDir_) / destSub);
        std::error_code ec;
        fs::create_directories(targetDir, ec);
        outFile = std::fopen((targetDir / cleanName).string().c_str(), "wb");
      }

      while (true) {
        refill(partBreak.size() + 16384);
        size_t bIdx = streamBuf.find(partBreak);
        if (bIdx != std::string::npos) {
          if (outFile) {
            if (bIdx > 0) std::fwrite(streamBuf.data(), 1, bIdx, outFile);
            std::fclose(outFile);
            savedFiles.push_back((destSub.empty() ? "" : (destSub + "/")) + cleanName);
          } else if (fieldName == "dest") {
            fieldVal.append(streamBuf.data(), bIdx);
            if (fieldVal == "Downloads" || fieldVal == "Manga" || fieldVal == "Transcripts" || fieldVal.empty()) {
              destSub = fieldVal;
            }
          }
          streamBuf.erase(0, bIdx + 2);
          break;
        }
        if (streamBuf.size() > partBreak.size()) {
          size_t safeFlush = streamBuf.size() - partBreak.size();
          if (outFile) {
            std::fwrite(streamBuf.data(), 1, safeFlush, outFile);
          } else if (fieldName == "dest" && fieldVal.size() < 64) {
            fieldVal.append(streamBuf.data(), safeFlush);
          }
          streamBuf.erase(0, safeFlush);
        } else if (remaining == 0) {
          if (outFile) std::fclose(outFile);
          break;
        }
      }
    }

    if (!savedFiles.empty()) {
      {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& f : savedFiles) {
          recentUploads_.insert(recentUploads_.begin(), f);
        }
        if (recentUploads_.size() > 10) recentUploads_.resize(10);
      }
      uploadsDirty_.store(true);
    }

    std::ostringstream resp;
    resp << "<html><body style='font-family:system-ui;max-width:540px;margin:32px auto'>"
         << "<h2>Uploaded " << savedFiles.size() << " file(s) to Clara AIOS!</h2><ul>";
    for (const auto& f : savedFiles) resp << "<li>" << htmlEscape(f) << "</li>";
    resp << "</ul><p><a href='/'>Send more files</a></p></body></html>";
    sendResponse(cfd, "200 OK", "text/html; charset=utf-8", resp.str());
    return;
  }

  sendResponse(cfd, "404 Not Found", "text/plain", "Not found");
}

}  // namespace clara
