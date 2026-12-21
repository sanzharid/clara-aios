#include "App.h"
#include "ui/UiChrome.h"

#include <algorithm>
#include <cctype>

namespace clara {

namespace {

struct DockShortcut {
  const char* id;     // stored in config.json, so keep these stable
  const char* label;  // short, for the bar
  const char* title;  // full name, for the editor
  IconKind icon;
  ScreenId screen;
};

constexpr DockShortcut kShortcuts[] = {
    {"apps", "Apps", "Apps (vibe coded)", IconKind::Code, ScreenId::VibeStudio},
    {"library", "Library", "Library", IconKind::Book, ScreenId::Library},
    {"reader", "Reading", "Current Book", IconKind::Annotate, ScreenId::Reader},
    {"copilot", "AI Copilot", "AI Copilot", IconKind::Sparkle, ScreenId::Copilot},
    {"workspace", "Workspace", "Workspace", IconKind::Workspace, ScreenId::Workspace},
    {"controls", "Controls", "Controls", IconKind::Gear, ScreenId::DaemonConsole},
    {"knowledge", "Knowledge", "Knowledge Graph", IconKind::Graph, ScreenId::KnowledgeGraph},
    {"notebook", "Notebook", "Notebook", IconKind::Notebook, ScreenId::Notebook},
    {"flashcards", "Flashcards", "Flashcards", IconKind::Brain, ScreenId::Flashcards},
    {"browser", "Browser", "Web Browser", IconKind::Globe, ScreenId::Browser},
    {"transfer", "Transfer", "Wi-Fi Transfer", IconKind::Upload, ScreenId::Transfer},
    {"audio", "Audio", "Audio & Pods", IconKind::Headphones, ScreenId::AudioPods},
    {"files", "Files", "File Workspace", IconKind::Folder, ScreenId::FileWorkspace},
    {"advanced", "Advanced", "Advanced Settings", IconKind::Gear, ScreenId::AdvancedSettings},
    {"logs", "Logs", "System Logs", IconKind::Log, ScreenId::LogConsole},
};
constexpr int kShortcutCount = static_cast<int>(sizeof(kShortcuts) / sizeof(kShortcuts[0]));

const std::string kAppPrefix = "app:";

const DockShortcut* findShortcut(const std::string& id) {
  for (const auto& s : kShortcuts) {
    if (id == s.id) return &s;
  }
  return nullptr;
}

bool isApp(const std::string& id) { return id.rfind(kAppPrefix, 0) == 0; }

}  // namespace

ui::DockTab App::dockTab(const std::string& shortcut) const {
  if (const DockShortcut* s = findShortcut(shortcut)) return {s->label, s->icon, ""};
  if (isApp(shortcut)) {
    for (const auto& a : vibeApps_) {
      if (kAppPrefix + a.id != shortcut) continue;
      const unsigned char c = a.name.empty() ? 0 : static_cast<unsigned char>(a.name[0]);
      const bool plain = c < 128 && std::isalnum(c);
      return {a.name, IconKind::Code, plain ? std::string(1, static_cast<char>(std::toupper(c))) : ""};
    }
  }
  // The app was deleted, or the id is from another version.
  return {"Choose", IconKind::Plus, ""};
}

void App::drawDock(ScreenId parent) {
  const auto& slots = store_.config().dockSlots;
  std::vector<ui::DockTab> tabs;
  int exact = -1;
  int fallback = -1;
  for (size_t i = 0; i < slots.size(); ++i) {
    tabs.push_back(dockTab(slots[i]));
    const DockShortcut* s = findShortcut(slots[i]);
    if (s && s->screen == screen_) exact = static_cast<int>(i);
    if (s && s->screen == parent) fallback = static_cast<int>(i);
  }
  ui::drawBottomDock(canvas_, fonts_, hits_, tabs, exact >= 0 ? exact : fallback);
}

void App::openDockShortcut(int slot) {
  const auto& slots = store_.config().dockSlots;
  if (slot < 0 || slot >= static_cast<int>(slots.size())) return;
  const std::string id = slots[static_cast<size_t>(slot)];
  const DockShortcut* s = findShortcut(id);
  if (!s) {
    const std::string appId = isApp(id) ? id.substr(kAppPrefix.size()) : "";
    const bool installed = std::any_of(vibeApps_.begin(), vibeApps_.end(),
                                       [&](const VibeAppSummary& a) { return a.id == appId; });
    if (installed) openVibeApp(appId);
    else openDockEditor(slot);
    return;
  }
  if (s->screen == ScreenId::Reader && library_.findById(activeBookId_)) {
    openBook(activeBookId_);
    return;
  }
  if (s->screen == ScreenId::LogConsole) logScroll_ = 0;
  navigateTo(s->screen);
}

void App::openDockEditor(int slot) {
  refreshVibeApps();
  dockEditSlot_ = std::clamp(slot, 0, static_cast<int>(kDockSlots) - 1);
  dockEditPage_ = 0;
  overlay_ = OverlayId::DockEditor;
  triggerRedraw(RefreshHint::GrayPartial);
}

void App::assignDockSlot(const std::string& shortcut) {
  auto& slots = store_.config().dockSlots;
  auto& target = slots[static_cast<size_t>(dockEditSlot_)];
  // Already in the bar: the two buttons trade places, which is also how to reorder them.
  auto it = std::find(slots.begin(), slots.end(), shortcut);
  if (it != slots.end()) std::swap(*it, target);
  else target = shortcut;
  store_.saveConfig();
  triggerRedraw(RefreshHint::GrayPartial);
}

void App::renderDockEditor() {
  canvas_.dimBackdrop(95);

  const int dh = 1276;
  canvas_.fillRoundedRect(24, 16, Canvas::WIDTH - 48, dh, 26, color::WHITE);
  canvas_.drawRoundedRect(24, 16, Canvas::WIDTH - 48, dh, 26, color::BLACK, 3);
  hits_.add("dockedit:noop", {0, 0, Canvas::WIDTH, Canvas::HEIGHT});

  fonts_.drawText(canvas_, 58, 42, "Customize Bottom Bar",
                  {FontStyle::SansBold, 28, color::BLACK, TextAlign::Left, 720});
  ui::drawButton(canvas_, fonts_, hits_, "dockedit:close", Canvas::WIDTH - 192, 28, 136, 62,
                 "Done", true, IconKind::Close, false, 23, 14);
  fonts_.drawText(canvas_, 58, 112, "Tap a button in the bar below, then choose what it opens.",
                  {FontStyle::SansRegular, 23, color::INK_MUTED, TextAlign::Left, Canvas::WIDTH - 116});

  const auto& slots = store_.config().dockSlots;
  const std::string& current = slots[static_cast<size_t>(dockEditSlot_)];
  const int rows = 11;
  const int perPage = rows * 2;
  const int total = kShortcutCount + static_cast<int>(vibeApps_.size());
  const int pages = (total + perPage - 1) / perPage;
  dockEditPage_ = std::clamp(dockEditPage_, 0, pages - 1);
  const int colW = (Canvas::WIDTH - 132) / 2;
  for (int i = 0; i < perPage; ++i) {
    const int idx = dockEditPage_ * perPage + i;
    if (idx >= total) break;
    std::string id;
    std::string label;
    IconKind icon = IconKind::Code;
    if (idx < kShortcutCount) {
      id = kShortcuts[idx].id;
      label = kShortcuts[idx].title;
      icon = kShortcuts[idx].icon;
    } else {
      const auto& a = vibeApps_[static_cast<size_t>(idx - kShortcutCount)];
      id = kAppPrefix + a.id;
      label = a.name;
    }
    ui::drawButton(canvas_, fonts_, hits_, "dockedit:set:" + id,
                   58 + (i / rows) * (colW + 16), 172 + (i % rows) * 88, colW, 76,
                   label, id == current, icon, true, 23, 14);
  }

  const int by = 1190;
  ui::drawButton(canvas_, fonts_, hits_, "dockedit:reset", 58, by, 330, 78, "Reset to Default", false, IconKind::Refresh, false, 23, 14);
  if (pages > 1) {
    ui::drawButton(canvas_, fonts_, hits_, "dockedit:prev", Canvas::WIDTH - 594, by, 180, 78, "Previous", false, IconKind::Back, false, 23, 14);
    fonts_.drawText(canvas_, Canvas::WIDTH - 408, by + 20,
                    std::to_string(dockEditPage_ + 1) + " of " + std::to_string(pages),
                    {FontStyle::SansRegular, 23, color::INK_MUTED, TextAlign::Center, 164});
    ui::drawButton(canvas_, fonts_, hits_, "dockedit:next", Canvas::WIDTH - 238, by, 180, 78, "Next", false, IconKind::Back, false, 23, 14);
  }

  std::vector<ui::DockTab> tabs;
  for (const auto& s : slots) tabs.push_back(dockTab(s));
  ui::drawBottomDock(canvas_, fonts_, hits_, tabs, dockEditSlot_);
}

bool App::handleDockEditorHit(const std::string& id) {
  if (id == "dockedit:close") {
    overlay_ = OverlayId::None;
  } else if (id.rfind("dock:slot:", 0) == 0) {
    dockEditSlot_ = std::atoi(id.c_str() + 10);
  } else if (id.rfind("dockedit:set:", 0) == 0) {
    assignDockSlot(id.substr(13));
  } else if (id == "dockedit:reset") {
    store_.config().dockSlots = defaultDockSlots();
    store_.saveConfig();
  } else if (id == "dockedit:prev" || id == "dockedit:next") {
    dockEditPage_ += (id == "dockedit:next") ? 1 : -1;  // clamped when drawn
  } else {
    return true;
  }
  triggerRedraw(RefreshHint::GrayPartial);
  return true;
}

}  // namespace clara
