#include "gfx/Canvas.h"
#include "gfx/QrCode.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace clara {

Canvas::Canvas() : buf_(static_cast<size_t>(WIDTH) * HEIGHT, color::WHITE) {}

Rect Canvas::currentClip() const {
  if (clipStack_.empty()) return {0, 0, WIDTH, HEIGHT};
  return clipStack_.back();
}

void Canvas::pushClip(const Rect& r) {
  clipStack_.push_back(currentClip().intersected(r));
}

void Canvas::popClip() {
  if (!clipStack_.empty()) clipStack_.pop_back();
}

void Canvas::markDirty(const Rect& r) {
  Rect clipped = r.intersected({0, 0, WIDTH, HEIGHT});
  if (!clipped.empty()) {
    dirty_ = dirty_.united(clipped);
  }
}

void Canvas::resetDirty() { dirty_ = {0, 0, 0, 0}; }

void Canvas::clear(uint8_t c) {
  std::memset(buf_.data(), c, buf_.size());
  dirty_ = {0, 0, WIDTH, HEIGHT};
}

void Canvas::setPixel(int x, int y, uint8_t c) {
  const Rect clip = currentClip();
  if (!clip.contains(x, y)) return;
  buf_[static_cast<size_t>(y) * WIDTH + x] = c;
}

uint8_t Canvas::getPixel(int x, int y) const {
  if (x < 0 || x >= WIDTH || y < 0 || y >= HEIGHT) return color::WHITE;
  return buf_[static_cast<size_t>(y) * WIDTH + x];
}

void Canvas::blendPixel(int x, int y, uint8_t c, uint8_t alpha) {
  if (alpha == 0) return;
  const Rect clip = currentClip();
  if (!clip.contains(x, y)) return;
  size_t idx = static_cast<size_t>(y) * WIDTH + x;
  if (alpha == 255) {
    buf_[idx] = c;
    return;
  }
  uint32_t bg = buf_[idx];
  uint32_t fg = c;
  buf_[idx] = static_cast<uint8_t>((fg * alpha + bg * (255u - alpha) + 127u) / 255u);
}

void Canvas::plotAA(int x, int y, uint8_t c, float cov) {
  if (cov <= 0.0f) return;
  if (cov >= 1.0f) {
    setPixel(x, y, c);
    return;
  }
  blendPixel(x, y, c, static_cast<uint8_t>(std::clamp(cov * 255.0f, 0.0f, 255.0f)));
}

void Canvas::fillRect(int x, int y, int w, int h, uint8_t c) {
  Rect r = Rect{x, y, w, h}.intersected(currentClip());
  if (r.empty()) return;
  for (int py = r.y; py < r.y + r.h; ++py) {
    std::memset(buf_.data() + static_cast<size_t>(py) * WIDTH + r.x, c, static_cast<size_t>(r.w));
  }
  markDirty(r);
}

void Canvas::drawRect(int x, int y, int w, int h, uint8_t c, int lineWidth) {
  if (w <= 0 || h <= 0 || lineWidth <= 0) return;
  int lw = std::min(lineWidth, std::min(w, h) / 2 + 1);
  fillRect(x, y, w, lw, c);
  fillRect(x, y + h - lw, w, lw, c);
  fillRect(x, y + lw, lw, std::max(0, h - 2 * lw), c);
  fillRect(x + w - lw, y + lw, lw, std::max(0, h - 2 * lw), c);
}

namespace {
float roundedBoxSdf(float px, float py, float halfW, float halfH, float r) {
  float qx = std::fabs(px) - (halfW - r);
  float qy = std::fabs(py) - (halfH - r);
  float ox = std::max(qx, 0.0f);
  float oy = std::max(qy, 0.0f);
  return std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0f) - r;
}
}  // namespace

void Canvas::fillRoundedRect(int x, int y, int w, int h, int radius, uint8_t c) {
  if (w <= 0 || h <= 0) return;
  if (radius <= 0) {
    fillRect(x, y, w, h, c);
    return;
  }
  int r = std::min(radius, std::min(w, h) / 2);
  Rect bounds = Rect{x, y, w, h}.intersected(currentClip());
  if (bounds.empty()) return;

  // Fast interior fill
  int flatW = w - 2 * r;
  int flatH = h - 2 * r;
  if (flatW > 0) {
    fillRect(x + r, y, flatW, h, c);
  }
  if (flatH > 0) {
    fillRect(x, y + r, r, flatH, c);
    fillRect(x + w - r, y + r, r, flatH, c);
  }

  const float cx = x + w * 0.5f;
  const float cy = y + h * 0.5f;
  const float hw = w * 0.5f;
  const float hh = h * 0.5f;
  const float rf = static_cast<float>(r);

  // Render only the 4 corner regions
  Rect corners[4] = {
      {x, y, r, r},
      {x + w - r, y, r, r},
      {x, y + h - r, r, r},
      {x + w - r, y + h - r, r, r},
  };
  for (const auto& cr : corners) {
    Rect ic = cr.intersected(bounds);
    for (int py = ic.y; py < ic.y + ic.h; ++py) {
      for (int px = ic.x; px < ic.x + ic.w; ++px) {
        float d = roundedBoxSdf((px + 0.5f) - cx, (py + 0.5f) - cy, hw, hh, rf);
        if (d <= -0.5f) {
          setPixel(px, py, c);
        } else if (d < 0.5f) {
          plotAA(px, py, c, 0.5f - d);
        }
      }
    }
  }
  markDirty(bounds);
}

void Canvas::drawRoundedRect(int x, int y, int w, int h, int radius, uint8_t c, int lineWidth) {
  if (w <= 0 || h <= 0 || lineWidth <= 0) return;
  if (radius <= 0) {
    drawRect(x, y, w, h, c, lineWidth);
    return;
  }
  int r = std::min(radius, std::min(w, h) / 2);
  Rect bounds = Rect{x, y, w, h}.intersected(currentClip());
  if (bounds.empty()) return;

  const float lw = static_cast<float>(lineWidth);
  const float cx = x + w * 0.5f;
  const float cy = y + h * 0.5f;
  const float hw = w * 0.5f;
  const float hh = h * 0.5f;
  const float rf = static_cast<float>(r);

  // Draw straight edges fast
  int flatW = std::max(0, w - 2 * r);
  int flatH = std::max(0, h - 2 * r);
  if (flatW > 0) {
    fillRect(x + r, y, flatW, lineWidth, c);
    fillRect(x + r, y + h - lineWidth, flatW, lineWidth, c);
  }
  if (flatH > 0) {
    fillRect(x, y + r, lineWidth, flatH, c);
    fillRect(x + w - lineWidth, y + r, lineWidth, flatH, c);
  }

  int pad = r + lineWidth + 1;
  Rect corners[4] = {
      {x, y, pad, pad},
      {x + w - pad, y, pad, pad},
      {x, y + h - pad, pad, pad},
      {x + w - pad, y + h - pad, pad, pad},
  };
  for (const auto& cr : corners) {
    Rect ic = cr.intersected(bounds);
    for (int py = ic.y; py < ic.y + ic.h; ++py) {
      for (int px = ic.x; px < ic.x + ic.w; ++px) {
        if ((px >= x + r && px < x + w - r) || (py >= y + r && py < y + h - r)) continue;
        float dOuter = roundedBoxSdf((px + 0.5f) - cx, (py + 0.5f) - cy, hw, hh, rf);
        float dInner = dOuter + lw;
        float covOuter = std::clamp(0.5f - dOuter, 0.0f, 1.0f);
        float covInner = std::clamp(0.5f + dInner, 0.0f, 1.0f);
        float cov = std::min(covOuter, covInner);
        if (cov > 0.0f) plotAA(px, py, c, cov);
      }
    }
  }
  markDirty(bounds);
}

void Canvas::drawLine(int x0, int y0, int x1, int y1, uint8_t c, int lineWidth) {
  if (lineWidth <= 0) return;
  if (x0 == x1 && y0 == y1) {
    fillCircle(x0, y0, std::max(1, lineWidth / 2), c);
    return;
  }
  if (x0 == x1) {
    int top = std::min(y0, y1);
    int h = std::abs(y1 - y0) + 1;
    fillRect(x0 - lineWidth / 2, top, lineWidth, h, c);
    return;
  }
  if (y0 == y1) {
    int left = std::min(x0, x1);
    int w = std::abs(x1 - x0) + 1;
    fillRect(left, y0 - lineWidth / 2, w, lineWidth, c);
    return;
  }

  const float halfW = lineWidth * 0.5f;
  const float dx = static_cast<float>(x1 - x0);
  const float dy = static_cast<float>(y1 - y0);
  const float lenSq = dx * dx + dy * dy;

  int pad = lineWidth + 2;
  Rect box{std::min(x0, x1) - pad, std::min(y0, y1) - pad,
           std::abs(x1 - x0) + 2 * pad, std::abs(y1 - y0) + 2 * pad};
  Rect r = box.intersected(currentClip());
  if (r.empty()) return;

  for (int py = r.y; py < r.y + r.h; ++py) {
    for (int px = r.x; px < r.x + r.w; ++px) {
      float fx = (px + 0.5f) - static_cast<float>(x0);
      float fy = (py + 0.5f) - static_cast<float>(y0);
      float t = std::clamp((fx * dx + fy * dy) / lenSq, 0.0f, 1.0f);
      float distX = fx - t * dx;
      float distY = fy - t * dy;
      float dist = std::sqrt(distX * distX + distY * distY);
      float cov = std::clamp((halfW + 0.5f) - dist, 0.0f, 1.0f);
      if (cov > 0.0f) plotAA(px, py, c, cov);
    }
  }
  markDirty(r);
}

void Canvas::fillCircle(int cx, int cy, int r, uint8_t c) {
  if (r <= 0) return;
  Rect bounds = Rect{cx - r - 1, cy - r - 1, 2 * r + 3, 2 * r + 3}.intersected(currentClip());
  if (bounds.empty()) return;
  const float rf = static_cast<float>(r);
  for (int py = bounds.y; py < bounds.y + bounds.h; ++py) {
    float dy = (py + 0.5f) - static_cast<float>(cy);
    for (int px = bounds.x; px < bounds.x + bounds.w; ++px) {
      float dx = (px + 0.5f) - static_cast<float>(cx);
      float d = std::sqrt(dx * dx + dy * dy) - rf;
      if (d <= -0.5f) {
        setPixel(px, py, c);
      } else if (d < 0.5f) {
        plotAA(px, py, c, 0.5f - d);
      }
    }
  }
  markDirty(bounds);
}

void Canvas::drawCircle(int cx, int cy, int r, uint8_t c, int lineWidth) {
  if (r <= 0 || lineWidth <= 0) return;
  int pad = lineWidth + 2;
  Rect bounds = Rect{cx - r - pad, cy - r - pad, 2 * (r + pad), 2 * (r + pad)}.intersected(currentClip());
  if (bounds.empty()) return;
  const float rf = static_cast<float>(r);
  const float halfW = lineWidth * 0.5f;
  for (int py = bounds.y; py < bounds.y + bounds.h; ++py) {
    float dy = (py + 0.5f) - static_cast<float>(cy);
    for (int px = bounds.x; px < bounds.x + bounds.w; ++px) {
      float dx = (px + 0.5f) - static_cast<float>(cx);
      float d = std::fabs(std::sqrt(dx * dx + dy * dy) - rf);
      float cov = std::clamp((halfW + 0.5f) - d, 0.0f, 1.0f);
      if (cov > 0.0f) plotAA(px, py, c, cov);
    }
  }
  markDirty(bounds);
}

void Canvas::dimBackdrop(uint8_t strength) {
  const Rect clip = currentClip();
  if (clip.empty()) return;
  // Blend toward soft muted gray (90) for E-Ink readability under modal overlays
  const uint32_t alpha = strength;
  const uint32_t inv = 255u - alpha;
  const uint32_t tint = 100u * alpha;
  for (int py = clip.y; py < clip.y + clip.h; ++py) {
    uint8_t* row = buf_.data() + static_cast<size_t>(py) * WIDTH;
    for (int px = clip.x; px < clip.x + clip.w; ++px) {
      // Subtle 2x2 dithered tone for clean e-ink modal dim
      uint8_t pxVal = row[px];
      uint32_t blended = (tint + static_cast<uint32_t>(pxVal) * inv + 127u) / 255u;
      row[px] = static_cast<uint8_t>(blended);
    }
  }
  markDirty(clip);
}

void Canvas::drawSparkle(int cx, int cy, int r, uint8_t c) {
  if (r <= 1) {
    setPixel(cx, cy, c);
    return;
  }
  Rect bounds = Rect{cx - r - 1, cy - r - 1, 2 * r + 3, 2 * r + 3}.intersected(currentClip());
  if (bounds.empty()) return;
  const float rf = static_cast<float>(r);
  // Crisp 4-point concave astroid star
  for (int py = bounds.y; py < bounds.y + bounds.h; ++py) {
    float ny = std::fabs((py + 0.5f) - static_cast<float>(cy)) / rf;
    for (int px = bounds.x; px < bounds.x + bounds.w; ++px) {
      float nx = std::fabs((px + 0.5f) - static_cast<float>(cx)) / rf;
      if (nx + ny > 1.2f) continue;
      // Astroid curve: (nx^0.55 + ny^0.55) <= 1.0
      float metric = std::pow(nx, 0.58f) + std::pow(ny, 0.58f);
      float dist = (metric - 1.0f) * rf * 0.65f;
      if (dist <= -0.5f) {
        setPixel(px, py, c);
      } else if (dist < 0.5f) {
        plotAA(px, py, c, 0.5f - dist);
      }
    }
  }
  markDirty(bounds);
}

void Canvas::drawIcon(IconKind kind, int cx, int cy, int size, uint8_t c, bool active) {
  int r = std::max(4, size / 2);
  int lw = std::max(2, size / 14);
  switch (kind) {
    case IconKind::Sparkle:
      drawSparkle(cx, cy, r, c);
      if (r >= 10) drawSparkle(cx + r - 3, cy - r + 4, std::max(3, r / 3), c);
      break;

    case IconKind::Book: {
      int w = static_cast<int>(size * 0.86f);
      int h = static_cast<int>(size * 0.68f);
      int x0 = cx - w / 2;
      int y0 = cy - h / 2;
      drawRoundedRect(x0, y0, w / 2 + 1, h, 3, c, lw);
      drawRoundedRect(cx - 1, y0, w / 2 + 1, h, 3, c, lw);
      drawLine(cx, y0 + 2, cx, y0 + h - 2, c, lw);
      int ly1 = y0 + h / 3;
      int ly2 = y0 + (2 * h) / 3;
      drawLine(x0 + 6, ly1, cx - 5, ly1, c, std::max(1, lw - 1));
      drawLine(x0 + 6, ly2, cx - 5, ly2, c, std::max(1, lw - 1));
      drawLine(cx + 5, ly1, x0 + w - 6, ly1, c, std::max(1, lw - 1));
      drawLine(cx + 5, ly2, x0 + w - 6, ly2, c, std::max(1, lw - 1));
      break;
    }

    case IconKind::Graph: {
      int nr = std::max(3, size / 8);
      int xL = cx - r + nr + 2;
      int xR = cx + r - nr - 2;
      int yT = cy - r + nr + 2;
      int yB = cy + r - nr - 2;
      drawLine(xL, yT, xR, yT, c, lw);
      drawLine(xL, yT, cx, cy, c, lw);
      drawLine(xR, yT, cx, cy, c, lw);
      drawLine(cx, cy, xL, yB, c, lw);
      drawLine(cx, cy, xR, yB, c, lw);
      fillCircle(xL, yT, nr, active ? c : color::WHITE);
      drawCircle(xL, yT, nr, c, lw);
      fillCircle(xR, yT, nr, active ? c : color::WHITE);
      drawCircle(xR, yT, nr, c, lw);
      fillCircle(cx, cy, nr + 1, c);
      fillCircle(xL, yB, nr, color::WHITE);
      drawCircle(xL, yB, nr, c, lw);
      fillCircle(xR, yB, nr, color::WHITE);
      drawCircle(xR, yB, nr, c, lw);
      break;
    }

    case IconKind::Notebook: {
      int w = static_cast<int>(size * 0.68f);
      int h = static_cast<int>(size * 0.84f);
      int x0 = cx - w / 2;
      int y0 = cy - h / 2;
      drawRoundedRect(x0, y0, w, h, 4, c, lw);
      drawLine(x0 + w / 4, y0, x0 + w / 4, y0 + h, c, lw);
      drawLine(x0 + w / 2, y0 + h / 3, x0 + w - 6, y0 + h / 3, c, std::max(1, lw - 1));
      drawLine(x0 + w / 2, y0 + h / 2, x0 + w - 6, y0 + h / 2, c, std::max(1, lw - 1));
      drawLine(x0 + w / 2, y0 + (2 * h) / 3, x0 + w - 6, y0 + (2 * h) / 3, c, std::max(1, lw - 1));
      break;
    }

    case IconKind::Headphones: {
      int arcR = static_cast<int>(r * 0.78f);
      drawCircle(cx, cy + 2, arcR, c, lw);
      fillRect(cx - arcR - lw - 2, cy + 2, (arcR + lw + 2) * 2, arcR + lw + 3, color::WHITE);
      int cupW = std::max(5, size / 5);
      int cupH = std::max(10, size / 3);
      fillRoundedRect(cx - arcR - cupW / 2, cy, cupW, cupH, 3, c);
      fillRoundedRect(cx + arcR - cupW / 2, cy, cupW, cupH, 3, c);
      break;
    }

    case IconKind::Brain: {
      int cr = static_cast<int>(r * 0.45f);
      drawCircle(cx - cr + 2, cy - 2, cr, c, lw);
      drawCircle(cx + cr - 2, cy - 2, cr, c, lw);
      drawCircle(cx - cr + 3, cy + cr - 2, cr - 2, c, lw);
      drawCircle(cx + cr - 3, cy + cr - 2, cr - 2, c, lw);
      drawLine(cx, cy - r + 2, cx, cy + r - 2, c, lw);
      break;
    }

    case IconKind::Folder: {
      int w = static_cast<int>(size * 0.84f);
      int h = static_cast<int>(size * 0.64f);
      int x0 = cx - w / 2;
      int y0 = cy - h / 2 + 2;
      fillRoundedRect(x0, y0 - 5, w * 2 / 5, 8, 2, c);
      drawRoundedRect(x0, y0, w, h, 4, c, lw);
      if (active) {
        fillRoundedRect(x0 + lw, y0 + lw, w - 2 * lw, h - 2 * lw, 2, color::SURFACE_ALT);
      }
      break;
    }

    case IconKind::Gear: {
      int outer = static_cast<int>(r * 0.72f);
      int inner = static_cast<int>(r * 0.34f);
      drawCircle(cx, cy, outer, c, lw + 1);
      drawCircle(cx, cy, inner, c, lw);
      for (int a = 0; a < 8; ++a) {
        float ang = a * 0.785398f;
        int sx = cx + static_cast<int>(std::cos(ang) * (outer - 1));
        int sy = cy + static_cast<int>(std::sin(ang) * (outer - 1));
        int ex = cx + static_cast<int>(std::cos(ang) * (r));
        int ey = cy + static_cast<int>(std::sin(ang) * (r));
        drawLine(sx, sy, ex, ey, c, lw + 1);
      }
      break;
    }

    case IconKind::Wifi: {
      fillCircle(cx, cy + r / 2, std::max(2, lw), c);
      for (int ring = 1; ring <= 2; ++ring) {
        int rr = (r * ring) / 2;
        for (int deg = -130; deg <= -50; deg += 4) {
          float rad = deg * 0.0174533f;
          int px = cx + static_cast<int>(std::cos(rad) * rr);
          int py = cy + r / 2 + static_cast<int>(std::sin(rad) * rr);
          fillCircle(px, py, std::max(1, lw / 2), c);
        }
      }
      break;
    }

    case IconKind::Battery: {
      int w = static_cast<int>(size * 0.84f);
      int h = static_cast<int>(size * 0.50f);
      int x0 = cx - w / 2;
      int y0 = cy - h / 2;
      drawRoundedRect(x0, y0, w - 3, h, 3, c, lw);
      fillRect(x0 + w - 3, y0 + h / 4, 4, h / 2, c);
      fillRect(x0 + lw + 2, y0 + lw + 2, std::max(2, w - 2 * lw - 9), std::max(2, h - 2 * lw - 4), c);
      break;
    }

    case IconKind::Search: {
      int cr = static_cast<int>(r * 0.58f);
      int ocx = cx - 2;
      int ocy = cy - 2;
      drawCircle(ocx, ocy, cr, c, lw);
      drawLine(ocx + static_cast<int>(cr * 0.7f), ocy + static_cast<int>(cr * 0.7f), cx + r - 1, cy + r - 1, c, lw + 1);
      break;
    }

    case IconKind::Mic: {
      int mw = std::max(6, size / 3);
      int mh = std::max(10, size / 2);
      drawRoundedRect(cx - mw / 2, cy - mh / 2 - 2, mw, mh, mw / 2, c, lw);
      drawLine(cx, cy + mh / 2 - 1, cx, cy + r - 1, c, lw);
      drawLine(cx - mw / 2, cy + r - 1, cx + mw / 2, cy + r - 1, c, lw);
      break;
    }

    case IconKind::Back: {
      int s = std::max(5, r * 2 / 3);
      drawLine(cx + s / 2, cy - s, cx - s / 2, cy, c, lw + 1);
      drawLine(cx - s / 2, cy, cx + s / 2, cy + s, c, lw + 1);
      break;
    }

    case IconKind::Close: {
      int s = std::max(5, r * 2 / 3);
      drawLine(cx - s, cy - s, cx + s, cy + s, c, lw + 1);
      drawLine(cx + s, cy - s, cx - s, cy + s, c, lw + 1);
      break;
    }

    case IconKind::Plus: {
      int s = std::max(5, r * 2 / 3);
      drawLine(cx - s, cy, cx + s, cy, c, lw);
      drawLine(cx, cy - s, cx, cy + s, c, lw);
      break;
    }

    case IconKind::Minus: {
      int s = std::max(5, r * 2 / 3);
      drawLine(cx - s, cy, cx + s, cy, c, lw);
      break;
    }

    case IconKind::Refresh: {
      int cr = static_cast<int>(r * 0.72f);
      drawCircle(cx, cy, cr, c, lw);
      fillRect(cx + 1, cy - cr - lw - 1, cr + lw + 2, cr + lw + 1, color::WHITE);
      drawLine(cx + cr - 2, cy - 2, cx + cr + 4, cy - 7, c, lw);
      drawLine(cx + cr - 2, cy - 2, cx + cr - 7, cy - 7, c, lw);
      break;
    }

    case IconKind::Log: {
      int w = static_cast<int>(size * 0.76f);
      int h = static_cast<int>(size * 0.76f);
      drawRoundedRect(cx - w / 2, cy - h / 2, w, h, 4, c, lw);
      drawLine(cx - w / 3, cy - h / 5, cx + w / 3, cy - h / 5, c, lw);
      drawLine(cx - w / 3, cy, cx + w / 3, cy, c, lw);
      drawLine(cx - w / 3, cy + h / 5, cx + w / 6, cy + h / 5, c, lw);
      break;
    }

    case IconKind::Annotate: {
      int s = std::max(5, r * 3 / 4);
      drawLine(cx - s, cy + s, cx + s - 3, cy - s + 3, c, lw + 1);
      drawLine(cx - s, cy + s, cx - s + 5, cy + s, c, lw);
      break;
    }

    case IconKind::Cite:
    case IconKind::ArrowUpRight: {
      int s = std::max(5, r * 2 / 3);
      drawLine(cx - s, cy + s, cx + s, cy - s, c, lw);
      drawLine(cx + s, cy - s, cx, cy - s, c, lw);
      drawLine(cx + s, cy - s, cx + s, cy, c, lw);
      break;
    }

    case IconKind::DividerArrows: {
      int s = std::max(4, r * 3 / 4);
      drawLine(cx, cy - s, cx, cy + s, c, lw);
      drawLine(cx - 5, cy - s + 5, cx, cy - s, c, lw);
      drawLine(cx + 5, cy - s + 5, cx, cy - s, c, lw);
      drawLine(cx - 5, cy + s - 5, cx, cy + s, c, lw);
      drawLine(cx + 5, cy + s - 5, cx, cy + s, c, lw);
      break;
    }

    case IconKind::Check: {
      int s = std::max(4, r * 2 / 3);
      drawLine(cx - s, cy, cx - s / 4, cy + s * 2 / 3, c, lw + 1);
      drawLine(cx - s / 4, cy + s * 2 / 3, cx + s, cy - s * 2 / 3, c, lw + 1);
      break;
    }

    case IconKind::Workspace: {
      int s = static_cast<int>(r * 0.72f);
      int b = std::max(4, s - 2);
      drawRoundedRect(cx - s, cy - s, b, b, 2, c, lw);
      drawRoundedRect(cx + 2, cy - s, b, b, 2, c, lw);
      drawRoundedRect(cx - s, cy + 2, b, b, 2, c, lw);
      drawRoundedRect(cx + 2, cy + 2, b, b, 2, c, lw);
      break;
    }

    case IconKind::ChevronRight: {
      int s = std::max(4, r / 2);
      drawLine(cx - s / 2, cy - s, cx + s / 2, cy, c, lw);
      drawLine(cx + s / 2, cy, cx - s / 2, cy + s, c, lw);
      break;
    }

    case IconKind::ChevronDown: {
      int s = std::max(4, r / 2);
      drawLine(cx - s, cy - s / 2, cx, cy + s / 2, c, lw);
      drawLine(cx, cy + s / 2, cx + s, cy - s / 2, c, lw);
      break;
    }

    case IconKind::ChevronUp: {
      int s = std::max(4, r / 2);
      drawLine(cx - s, cy + s / 2, cx, cy - s / 2, c, lw);
      drawLine(cx, cy - s / 2, cx + s, cy + s / 2, c, lw);
      break;
    }

    case IconKind::Lock: {
      int w = static_cast<int>(size * 0.6f);
      int h = static_cast<int>(size * 0.45f);
      drawCircle(cx, cy - h / 2, w / 3, c, lw);
      fillRoundedRect(cx - w / 2, cy - 2, w, h, 3, c);
      break;
    }

    case IconKind::Code: {
      int s = static_cast<int>(r * 0.85f);
      int h = s * 2 / 3;
      drawLine(cx - s / 2, cy - h, cx - s, cy, c, lw + 1);
      drawLine(cx - s, cy, cx - s / 2, cy + h, c, lw + 1);
      drawLine(cx + s / 2, cy - h, cx + s, cy, c, lw + 1);
      drawLine(cx + s, cy, cx + s / 2, cy + h, c, lw + 1);
      drawLine(cx + s / 5, cy - h, cx - s / 5, cy + h, c, lw + 1);
      break;
    }

    case IconKind::Globe: {
      int cr = static_cast<int>(r * 0.82f);
      drawCircle(cx, cy, cr, c, lw);
      drawLine(cx - cr, cy, cx + cr, cy, c, lw);
      drawLine(cx, cy - cr, cx, cy + cr, c, lw);
      drawLine(cx - cr + 4, cy - cr / 2, cx + cr - 4, cy - cr / 2, c, std::max(1, lw - 1));
      drawLine(cx - cr + 4, cy + cr / 2, cx + cr - 4, cy + cr / 2, c, std::max(1, lw - 1));
      break;
    }

    case IconKind::Upload: {
      int s = static_cast<int>(r * 0.72f);
      drawLine(cx, cy + s / 2, cx, cy - s, c, lw + 1);
      drawLine(cx - s / 2, cy - s / 2 + 2, cx, cy - s, c, lw + 1);
      drawLine(cx + s / 2, cy - s / 2 + 2, cx, cy - s, c, lw + 1);
      drawLine(cx - s, cy + s - 2, cx + s, cy + s - 2, c, lw + 1);
      drawLine(cx - s, cy + s / 2, cx - s, cy + s - 2, c, lw + 1);
      drawLine(cx + s, cy + s / 2, cx + s, cy + s - 2, c, lw + 1);
      break;
    }

    case IconKind::Image: {
      int w = static_cast<int>(size * 0.86f);
      int h = static_cast<int>(size * 0.70f);
      int x0 = cx - w / 2;
      int y0 = cy - h / 2;
      drawRoundedRect(x0, y0, w, h, 4, c, lw);
      fillCircle(x0 + w / 4 + 2, y0 + h / 3, std::max(3, size / 10), c);
      drawLine(x0 + 4, y0 + h - 4, cx - 2, cy + 2, c, lw);
      drawLine(cx - 2, cy + 2, cx + 6, cy + 8, c, lw);
      drawLine(cx + 6, cy + 8, x0 + w - 4, y0 + h - 6, c, lw);
      break;
    }
  }
}

void Canvas::drawQrCode(int x, int y, int sizePx, const std::string& text) {
  QrCode qr;
  if (!qr.encode(text) || qr.size() <= 0) {
    drawRoundedRect(x, y, sizePx, sizePx, 8, color::BORDER_MED, 2);
    return;
  }
  const int quiet = 4;
  const int totalMods = qr.size() + 2 * quiet;
  const int modPx = std::max(2, sizePx / totalMods);
  const int actualSize = modPx * totalMods;
  const int ox = x + (sizePx - actualSize) / 2;
  const int oy = y + (sizePx - actualSize) / 2;

  fillRect(x, y, sizePx, sizePx, color::WHITE);
  for (int my = 0; my < qr.size(); ++my) {
    for (int mx = 0; mx < qr.size(); ++mx) {
      if (qr.module(mx, my)) {
        fillRect(ox + (mx + quiet) * modPx, oy + (my + quiet) * modPx, modPx, modPx, color::BLACK);
      }
    }
  }
}

void Canvas::drawGrayscaleImage(const uint8_t* src, int srcW, int srcH, const Rect& dstRect,
                                bool mangaContrast, float zoom, int panX, int panY) {
  if (!src || srcW <= 0 || srcH <= 0 || dstRect.empty()) return;
  Rect clip = dstRect.intersected(currentClip());
  if (clip.empty()) return;

  float baseScale = std::min(static_cast<float>(dstRect.w) / static_cast<float>(srcW),
                             static_cast<float>(dstRect.h) / static_cast<float>(srcH));
  float effScale = baseScale * std::max(0.5f, zoom);
  float drawW = static_cast<float>(srcW) * effScale;
  float drawH = static_cast<float>(srcH) * effScale;
  float ox = static_cast<float>(dstRect.x) + (static_cast<float>(dstRect.w) - drawW) * 0.5f + static_cast<float>(panX);
  float oy = static_cast<float>(dstRect.y) + (static_cast<float>(dstRect.h) - drawH) * 0.5f + static_cast<float>(panY);

  uint8_t lut[256];
  for (int i = 0; i < 256; ++i) {
    if (!mangaContrast) {
      lut[i] = static_cast<uint8_t>(i);
    } else {
      // Crisp E-Ink manga tone curve: dark blacks <42 -> 0, bright paper >222 -> 255, smooth screentone mid
      if (i <= 42) lut[i] = 0;
      else if (i >= 222) lut[i] = 255;
      else lut[i] = static_cast<uint8_t>(((i - 42) * 255) / 180);
    }
  }

  for (int py = clip.y; py < clip.y + clip.h; ++py) {
    float syf = (static_cast<float>(py) + 0.5f - oy) / effScale;
    int sy0 = static_cast<int>(std::floor(syf));
    if (sy0 < 0 || sy0 >= srcH) continue;
    int sy1 = std::min(srcH - 1, sy0 + 1);
    float fy = syf - static_cast<float>(sy0);
    uint8_t* dstRow = buf_.data() + static_cast<size_t>(py) * WIDTH;
    const uint8_t* row0 = src + static_cast<size_t>(sy0) * srcW;
    const uint8_t* row1 = src + static_cast<size_t>(sy1) * srcW;

    for (int px = clip.x; px < clip.x + clip.w; ++px) {
      float sxf = (static_cast<float>(px) + 0.5f - ox) / effScale;
      int sx0 = static_cast<int>(std::floor(sxf));
      if (sx0 < 0 || sx0 >= srcW) continue;
      int sx1 = std::min(srcW - 1, sx0 + 1);
      float fx = sxf - static_cast<float>(sx0);

      float v00 = row0[sx0];
      float v10 = row0[sx1];
      float v01 = row1[sx0];
      float v11 = row1[sx1];
      float v0 = v00 + (v10 - v00) * fx;
      float v1 = v01 + (v11 - v01) * fx;
      int g = std::clamp(static_cast<int>(v0 + (v1 - v0) * fy + 0.5f), 0, 255);
      dstRow[px] = lut[g];
    }
  }
  markDirty(clip);
}

}  // namespace clara
