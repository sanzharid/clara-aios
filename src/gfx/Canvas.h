#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace clara {

struct Rect {
  int x = 0;
  int y = 0;
  int w = 0;
  int h = 0;

  bool empty() const { return w <= 0 || h <= 0; }
  bool contains(int px, int py) const {
    return px >= x && px < x + w && py >= y && py < y + h;
  }
  Rect intersected(const Rect& other) const {
    int x0 = x > other.x ? x : other.x;
    int y0 = y > other.y ? y : other.y;
    int x1 = (x + w) < (other.x + other.w) ? (x + w) : (other.x + other.w);
    int y1 = (y + h) < (other.y + other.h) ? (y + h) : (other.y + other.h);
    if (x1 <= x0 || y1 <= y0) return {0, 0, 0, 0};
    return {x0, y0, x1 - x0, y1 - y0};
  }
  Rect united(const Rect& other) const {
    if (empty()) return other;
    if (other.empty()) return *this;
    int x0 = x < other.x ? x : other.x;
    int y0 = y < other.y ? y : other.y;
    int x1 = (x + w) > (other.x + other.w) ? (x + w) : (other.x + other.w);
    int y1 = (y + h) > (other.y + other.h) ? (y + h) : (other.y + other.h);
    return {x0, y0, x1 - x0, y1 - y0};
  }
};

enum class IconKind {
  Book,
  Sparkle,
  Graph,
  Notebook,
  Headphones,
  Brain,
  Folder,
  Gear,
  Wifi,
  Battery,
  Search,
  Mic,
  Back,
  Close,
  Plus,
  Minus,
  Refresh,
  Log,
  Annotate,
  Cite,
  DividerArrows,
  Check,
  ArrowUpRight,
  Workspace,
  ChevronRight,
  ChevronDown,
  ChevronUp,
  Lock,
  Globe,
  Upload,
  Image,
  Code,
};

namespace color {
inline constexpr uint8_t WHITE = 255;
inline constexpr uint8_t SURFACE = 244;
inline constexpr uint8_t SURFACE_ALT = 230;
inline constexpr uint8_t BORDER_LIGHT = 196;
inline constexpr uint8_t BORDER_MED = 144;
inline constexpr uint8_t INK_MUTED = 96;
inline constexpr uint8_t INK_BODY = 32;
inline constexpr uint8_t BLACK = 0;
}  // namespace color

class Canvas {
 public:
  static constexpr int WIDTH = 1072;
  static constexpr int HEIGHT = 1448;

  Canvas();

  uint8_t* data() { return buf_.data(); }
  const uint8_t* data() const { return buf_.data(); }
  size_t sizeBytes() const { return buf_.size(); }

  void clear(uint8_t c = color::WHITE);
  void blendPixel(int x, int y, uint8_t c, uint8_t alpha);
  void setPixel(int x, int y, uint8_t c);
  uint8_t getPixel(int x, int y) const;

  void fillRect(int x, int y, int w, int h, uint8_t c);
  void drawRect(int x, int y, int w, int h, uint8_t c, int lineWidth = 1);
  void fillRoundedRect(int x, int y, int w, int h, int radius, uint8_t c);
  void drawRoundedRect(int x, int y, int w, int h, int radius, uint8_t c, int lineWidth = 1);

  void drawLine(int x0, int y0, int x1, int y1, uint8_t c, int lineWidth = 1);
  void fillCircle(int cx, int cy, int r, uint8_t c);
  void drawCircle(int cx, int cy, int r, uint8_t c, int lineWidth = 1);

  void dimBackdrop(uint8_t strength = 110);
  void drawSparkle(int cx, int cy, int r, uint8_t c);
  void drawIcon(IconKind kind, int cx, int cy, int size, uint8_t c, bool active = false);
  void drawQrCode(int x, int y, int sizePx, const std::string& text);
  void drawGrayscaleImage(const uint8_t* src, int srcW, int srcH, const Rect& dstRect,
                          bool mangaContrast = true, float zoom = 1.0f,
                          int panX = 0, int panY = 0);

  void pushClip(const Rect& r);
  void popClip();
  Rect currentClip() const;

  void markDirty(const Rect& r);
  void resetDirty();
  Rect dirtyRect() const { return dirty_; }

 private:
  std::vector<uint8_t> buf_;
  std::vector<Rect> clipStack_;
  Rect dirty_{0, 0, WIDTH, HEIGHT};

  void plotAA(int x, int y, uint8_t c, float cov);
};

}  // namespace clara
