#pragma once

#include "gfx/Canvas.h"
#include "gfx/FontEngine.h"
#include "platform/Platform.h"

#include <string>
#include <vector>

namespace clara {

struct HitTarget {
  std::string id;
  Rect rect;
};

enum class ScreenId {
  Workspace,
  Reader,
  KnowledgeGraph,
  Flashcards,
  DaemonConsole,
  Library,
  Copilot,
  Notebook,
  AudioPods,
  FileWorkspace,
  AdvancedSettings,
  LogConsole,
  Transfer,
  Browser,
  VibeStudio,
  VibeAppRun,
  VibeAppSetup,
};

enum class OverlayId {
  None,
  CommandPalette,
  QuickSettings,
  AiHistory,
  TimeSettings,
  TimeZonePicker,
  DockEditor,
  Keyboard,
};

class UiRegistry {
 public:
  void clear() { targets_.clear(); }
  void add(const std::string& id, const Rect& r) {
    if (!id.empty() && !r.empty()) targets_.push_back({id, r});
  }
  std::string hitTest(int x, int y) const {
    for (auto it = targets_.rbegin(); it != targets_.rend(); ++it) {
      if (it->rect.contains(x, y)) return it->id;
    }
    return {};
  }

 private:
  std::vector<HitTarget> targets_;
};

namespace ui {

void drawStatusBar(Canvas& canvas, const FontEngine& fonts, UiRegistry& hits,
                   const std::string& leftTitle, const SystemInfo& sys,
                   bool showBack = false);

// Draws Wi-Fi bars, battery (icon + %) and the clock, right-aligned so the
// clock ends at rightX and everything is vertically centred on centerY.
// Returns the left edge of what was drawn.
int drawSystemIndicators(Canvas& canvas, const FontEngine& fonts, int rightX, int centerY,
                         const SystemInfo& sys, int fontSize = 25);

struct DockTab {
  std::string label;
  IconKind icon = IconKind::Plus;
  std::string initial;  // when set, drawn in a box instead of the icon
};

// Tab i gets the hit id "dock:slot:<i>". activeIdx -1 highlights none.
void drawBottomDock(Canvas& canvas, const FontEngine& fonts, UiRegistry& hits,
                    const std::vector<DockTab>& tabs, int activeIdx);

void drawButton(Canvas& canvas, const FontEngine& fonts, UiRegistry& hits,
                const std::string& id, int x, int y, int w, int h,
                const std::string& label, bool filled = false,
                IconKind icon = IconKind::Sparkle, bool withIcon = false,
                int fontSize = 26, int radius = 16);

void drawCheckbox(Canvas& canvas, const FontEngine& fonts, UiRegistry& hits,
                  const std::string& id, int x, int y, int w, int h,
                  const std::string& label, bool checked);

void drawSlider(Canvas& canvas, const FontEngine& fonts, UiRegistry& hits,
                const std::string& id, int x, int y, int w,
                const std::string& label, const std::string& valueStr,
                float norm01);

void drawToast(Canvas& canvas, const FontEngine& fonts, const std::string& msg);
void drawBusyBanner(Canvas& canvas, const FontEngine& fonts, const std::string& msg);

}  // namespace ui

}  // namespace clara
