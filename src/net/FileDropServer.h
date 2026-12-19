#pragma once

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace clara {

struct VibeWebAction {
  std::string type;    // "generate" | "refine" | "config_updated"
  std::string appId;
  std::string prompt;
};

class FileDropServer {
 public:
  FileDropServer() = default;
  ~FileDropServer();

  bool start(const std::string& booksDir, const std::string& vaultDir, int port = 8080,
             const std::string& appDir = "", const std::string& dataDir = "");
  void stop();

  bool isRunning() const { return running_.load(); }
  int port() const { return port_; }

  bool consumeUploadsDirty();
  std::vector<std::string> recentUploads() const;
  std::string consumeReceivedUrl();
  std::string peekReceivedUrl() const;
  bool consumeOtaRestartRequested();
  std::string lastOtaStatus() const;
  bool consumeVibeAction(VibeWebAction& out);

 private:
  std::string booksDir_;
  std::string vaultDir_;
  std::string appDir_;
  std::string dataDir_;
  int port_ = 8080;
  int listenFd_ = -1;
  std::atomic<bool> running_{false};
  std::atomic<bool> stopRequested_{false};
  std::atomic<bool> uploadsDirty_{false};
  std::atomic<bool> otaRestartPending_{false};
  std::thread worker_;

  mutable std::mutex mutex_;
  std::vector<std::string> recentUploads_;
  std::string receivedUrl_;
  std::string lastOtaStatus_;
  std::vector<VibeWebAction> vibeQueue_;

  void serveLoop();
  void handleClient(int clientFd);
};

}  // namespace clara
