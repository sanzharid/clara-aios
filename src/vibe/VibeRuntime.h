#pragma once

#include "gfx/Canvas.h"
#include "gfx/FontEngine.h"
#include "platform/Platform.h"
#include "ui/UiChrome.h"

#include <map>
#include <mutex>
#include <string>
#include <vector>

struct lua_State;

namespace clara {

struct VibeField {
  std::string key;
  std::string label;
  std::string type = "text";  // "text" | "secret" | "number" | "choice"
  std::string defaultVal;
  std::string placeholder;
  bool required = false;
  std::vector<std::string> options;
};

struct VibeAppManifest {
  std::string id;
  std::string name;
  std::string subtitle;
  std::string description;
  std::string prompt;
  std::string author = "Vibe Studio";
  std::string version = "1.0";
  int refreshSec = 0;  // 0 = manual only, else >= 10
  std::vector<VibeField> fields;
};

struct VibeAppSummary {
  std::string id;
  std::string name;
  std::string subtitle;
  int refreshSec = 0;
  bool missingRequired = false;
};

class VibeRuntime {
 public:
  VibeRuntime() = default;
  ~VibeRuntime();

  VibeRuntime(const VibeRuntime&) = delete;
  VibeRuntime& operator=(const VibeRuntime&) = delete;

  // --- Static app bundle storage helpers (<dataDir>/apps/<id>/) ---
  static std::string sanitizeAppId(const std::string& raw);
  static std::string appsRootDir(const std::string& dataDir);
  static std::string appDir(const std::string& dataDir, const std::string& appId);

  static std::vector<VibeAppSummary> listApps(const std::string& dataDir);
  static bool loadManifest(const std::string& dataDir, const std::string& appId,
                           VibeAppManifest& out);
  static bool loadLuaSource(const std::string& dataDir, const std::string& appId,
                            std::string& out);
  static bool saveAppBundle(const std::string& dataDir, const VibeAppManifest& manifest,
                            const std::string& luaCode);
  static bool deleteApp(const std::string& dataDir, const std::string& appId);

  static std::map<std::string, std::string> loadConfig(const std::string& dataDir,
                                                       const std::string& appId);
  static bool saveConfig(const std::string& dataDir, const std::string& appId,
                         const std::map<std::string, std::string>& cfg);
  static std::map<std::string, std::string> loadSecrets(const std::string& dataDir,
                                                        const std::string& appId);
  static bool saveSecrets(const std::string& dataDir, const std::string& appId,
                          const std::map<std::string, std::string>& secrets);
  static bool hasMissingRequiredFields(const VibeAppManifest& manifest,
                                       const std::map<std::string, std::string>& cfg,
                                       const std::map<std::string, std::string>& secrets);

  // --- Sandboxed Lua 5.4 VM lifecycle ---
  void setPlatform(Platform* platform);
  void close();

  bool loadApp(const std::string& dataDir, const std::string& appId);
  bool reloadConfigFromDisk();
  bool runFetch();
  bool runRender(Canvas& canvas, FontEngine& fonts, UiRegistry& hits);
  bool runTap(const std::string& hitId, int x, int y);
  bool runSwipe(const std::string& dir);
  bool runEval(const std::string& luaCode, std::string& errOut);

  static bool dryRunScript(const std::string& luaCode,
                           const VibeAppManifest& manifest,
                           const std::map<std::string, std::string>& cfg,
                           Canvas& scratchCanvas,
                           FontEngine& fonts,
                           std::string& errOut);

  const std::string& activeAppId() const { return activeAppId_; }
  const VibeAppManifest& manifest() const { return manifest_; }
  const std::string& lastError() const { return lastError_; }
  void clearError() { lastError_.clear(); }

  bool consumeNeedsFetch();
  bool consumeNeedsSetup();
  std::string consumeToast();

  // Internal hook/callback accessors
  struct VmContext {
    Platform* platform = nullptr;
    Canvas* canvas = nullptr;
    FontEngine* fonts = nullptr;
    UiRegistry* hits = nullptr;
    std::string dataDir;
    std::string appId;
    VibeAppManifest manifest;
    std::map<std::string, std::string> config;
    std::map<std::string, std::string> secrets;
    bool dryRun = false;
    bool needsFetch = false;
    bool needsSetup = false;
    std::string pendingToast;
    int hookTicks = 0;
  };

 private:
  lua_State* L_ = nullptr;
  VmContext ctx_;
  std::string activeAppId_;
  VibeAppManifest manifest_;
  std::string lastError_;
  std::mutex vmMutex_;

  bool initVm();
  bool callGlobalFn(const char* name, int nargs, std::string& errOut);
  void resetWatchdog();
};

}  // namespace clara
