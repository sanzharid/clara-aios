#pragma once

#include "core/AiEngine.h"
#include "gfx/FontEngine.h"
#include "vibe/VibeRuntime.h"

#include <string>

namespace clara {

struct VibeGenerateResult {
  bool ok = false;
  std::string appId;
  std::string appName;
  std::string error;
  bool needsSetup = false;
  int repairAttempts = 0;
};

class VibeStudio {
 public:
  static VibeGenerateResult generateApp(AiEngine& ai,
                                        FontEngine& fonts,
                                        const std::string& dataDir,
                                        const std::string& userPrompt);

  static VibeGenerateResult refineApp(AiEngine& ai,
                                      FontEngine& fonts,
                                      const std::string& dataDir,
                                      const std::string& appId,
                                      const std::string& instruction);
};

}  // namespace clara
