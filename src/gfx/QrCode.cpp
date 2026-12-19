#include "gfx/QrCode.h"

#include <algorithm>
#include <array>

namespace clara {

namespace {

struct QrVerSpec {
  int version;
  int size;
  int dataCodewords;
  int eccCodewords;
  int alignPos;  // 0 if none (v1)
};

// Version 2..5 (single block, ECC-L)
constexpr QrVerSpec kSpecs[4] = {
    {2, 25, 34, 10, 18},
    {3, 29, 55, 15, 22},
    {4, 33, 80, 20, 26},
    {5, 37, 108, 26, 30},
};

uint8_t gfMul(uint8_t x, uint8_t y) {
  uint8_t r = 0;
  for (int i = 7; i >= 0; --i) {
    r = static_cast<uint8_t>((r << 1) ^ ((r >> 7) * 0x1D));
    if ((y >> i) & 1) r ^= x;
  }
  return r;
}

std::vector<uint8_t> rsDivisor(int degree) {
  std::vector<uint8_t> result(static_cast<size_t>(degree), 0);
  result[degree - 1] = 1;
  uint8_t root = 1;
  for (int i = 0; i < degree; ++i) {
    for (int j = 0; j < degree; ++j) {
      result[j] = gfMul(result[j], root);
      if (j + 1 < degree) result[j] ^= result[j + 1];
    }
    root = gfMul(root, 0x02);
  }
  return result;
}

std::vector<uint8_t> rsRemainder(const std::vector<uint8_t>& data, const std::vector<uint8_t>& div) {
  std::vector<uint8_t> rem(div.size(), 0);
  for (uint8_t b : data) {
    uint8_t factor = b ^ rem[0];
    rem.erase(rem.begin());
    rem.push_back(0);
    for (size_t i = 0; i < div.size(); ++i) {
      rem[i] ^= gfMul(div[i], factor);
    }
  }
  return rem;
}

void appendBits(std::vector<uint8_t>& bytes, int& bitLen, uint32_t val, int n) {
  for (int i = n - 1; i >= 0; --i) {
    int byteIdx = bitLen / 8;
    if (byteIdx >= static_cast<int>(bytes.size())) bytes.push_back(0);
    if ((val >> i) & 1u) {
      bytes[byteIdx] |= static_cast<uint8_t>(1u << (7 - (bitLen & 7)));
    }
    ++bitLen;
  }
}

}  // namespace

void QrCode::setFunc(int x, int y, bool dark) {
  if (x < 0 || y < 0 || x >= size_ || y >= size_) return;
  size_t idx = static_cast<size_t>(y) * size_ + x;
  modules_[idx] = dark ? 1 : 0;
  isFunc_[idx] = 1;
}

void QrCode::drawFinder(int x, int y) {
  for (int dy = -1; dy <= 7; ++dy) {
    for (int dx = -1; dx <= 7; ++dx) {
      int xx = x + dx;
      int yy = y + dy;
      if (xx < 0 || yy < 0 || xx >= size_ || yy >= size_) continue;
      int dist = std::max(std::abs(dx - 3), std::abs(dy - 3));
      bool dark = (dx >= 0 && dx <= 6 && dy >= 0 && dy <= 6) && (dist != 2);
      setFunc(xx, yy, dark);
    }
  }
}

bool QrCode::encode(const std::string& text) {
  if (text.empty() || text.size() > 106) return false;

  const QrVerSpec* spec = nullptr;
  for (const auto& s : kSpecs) {
    // 4-bit mode + 8-bit count + payload bytes <= dataCodewords*8 bits
    if (12 + static_cast<int>(text.size()) * 8 <= s.dataCodewords * 8) {
      spec = &s;
      break;
    }
  }
  if (!spec) return false;

  // Build data codewords
  std::vector<uint8_t> data;
  int bitLen = 0;
  appendBits(data, bitLen, 0x4, 4);  // Byte mode
  appendBits(data, bitLen, static_cast<uint32_t>(text.size()), 8);
  for (unsigned char ch : text) {
    appendBits(data, bitLen, ch, 8);
  }
  int capBits = spec->dataCodewords * 8;
  appendBits(data, bitLen, 0, std::min(4, capBits - bitLen));
  if ((bitLen & 7) != 0) appendBits(data, bitLen, 0, 8 - (bitLen & 7));
  uint8_t padBytes[2] = {0xEC, 0x11};
  int padIdx = 0;
  while (static_cast<int>(data.size()) < spec->dataCodewords) {
    data.push_back(padBytes[padIdx]);
    padIdx ^= 1;
  }

  auto div = rsDivisor(spec->eccCodewords);
  auto ecc = rsRemainder(data, div);
  std::vector<uint8_t> allCodewords = data;
  allCodewords.insert(allCodewords.end(), ecc.begin(), ecc.end());

  size_ = spec->size;
  modules_.assign(static_cast<size_t>(size_) * size_, 0);
  isFunc_.assign(static_cast<size_t>(size_) * size_, 0);

  // Timing patterns
  for (int i = 0; i < size_; ++i) {
    setFunc(6, i, (i % 2) == 0);
    setFunc(i, 6, (i % 2) == 0);
  }
  // Finder patterns
  drawFinder(0, 0);
  drawFinder(size_ - 7, 0);
  drawFinder(0, size_ - 7);
  // Alignment pattern (1 at (6, alignPos), (alignPos,6), (alignPos,alignPos) -> for v2..5 only (alignPos, alignPos))
  for (int dy = -2; dy <= 2; ++dy) {
    for (int dx = -2; dx <= 2; ++dx) {
      bool dark = (std::max(std::abs(dx), std::abs(dy)) != 1);
      setFunc(spec->alignPos + dx, spec->alignPos + dy, dark);
    }
  }
  // Dark module & reserve format info areas
  setFunc(8, size_ - 8, true);
  for (int i = 0; i <= 8; ++i) {
    if (i != 6) {
      setFunc(8, i, false);
      setFunc(i, 8, false);
    }
  }
  for (int i = 0; i < 8; ++i) {
    setFunc(size_ - 1 - i, 8, false);
    if (i < 7) setFunc(8, size_ - 1 - i, false);
  }

  // Place codewords (zig-zag upward/downward)
  size_t bitIdx = 0;
  size_t totalBits = allCodewords.size() * 8;
  for (int right = size_ - 1; right >= 1; right -= 2) {
    if (right == 6) right = 5;
    for (int vert = 0; vert < size_; ++vert) {
      for (int j = 0; j < 2; ++j) {
        int x = right - j;
        bool upward = (((right + 1) & 2) == 0);
        int y = upward ? (size_ - 1 - vert) : vert;
        size_t idx = static_cast<size_t>(y) * size_ + x;
        if (!isFunc_[idx] && bitIdx < totalBits) {
          bool dark = ((allCodewords[bitIdx >> 3] >> (7 - (bitIdx & 7))) & 1u) != 0;
          modules_[idx] = dark ? 1 : 0;
          ++bitIdx;
        }
      }
    }
  }

  // Choose best mask (0..7) using simple penalty (run + 2x2 + balance)
  auto evalMask = [&](int mask) -> int {
    auto getMod = [&](int x, int y) -> bool {
      size_t idx = static_cast<size_t>(y) * size_ + x;
      bool v = modules_[idx] != 0;
      if (isFunc_[idx]) return v;
      bool inv = false;
      switch (mask) {
        case 0: inv = ((x + y) % 2) == 0; break;
        case 1: inv = (y % 2) == 0; break;
        case 2: inv = (x % 3) == 0; break;
        case 3: inv = ((x + y) % 3) == 0; break;
        case 4: inv = (((y / 2) + (x / 3)) % 2) == 0; break;
        case 5: inv = ((x * y) % 2 + (x * y) % 3) == 0; break;
        case 6: inv = ((((x * y) % 2) + ((x * y) % 3)) % 2) == 0; break;
        default: inv = ((((x + y) % 2) + ((x * y) % 3)) % 2) == 0; break;
      }
      return inv ? !v : v;
    };
    int pen = 0;
    int darkCount = 0;
    for (int y = 0; y < size_; ++y) {
      int run = 1;
      bool prev = getMod(0, y);
      if (prev) ++darkCount;
      for (int x = 1; x < size_; ++x) {
        bool cur = getMod(x, y);
        if (cur) ++darkCount;
        if (cur == prev) {
          ++run;
          if (run == 5) pen += 3;
          else if (run > 5) pen += 1;
        } else {
          run = 1;
          prev = cur;
        }
      }
    }
    int total = size_ * size_;
    int pctDiff = std::abs(darkCount * 100 / total - 50);
    pen += (pctDiff / 5) * 10;
    return pen;
  };

  int bestMask = 0;
  int bestPen = evalMask(0);
  for (int m = 1; m < 8; ++m) {
    int p = evalMask(m);
    if (p < bestPen) {
      bestPen = p;
      bestMask = m;
    }
  }

  // Apply chosen mask
  for (int y = 0; y < size_; ++y) {
    for (int x = 0; x < size_; ++x) {
      size_t idx = static_cast<size_t>(y) * size_ + x;
      if (isFunc_[idx]) continue;
      bool inv = false;
      switch (bestMask) {
        case 0: inv = ((x + y) % 2) == 0; break;
        case 1: inv = (y % 2) == 0; break;
        case 2: inv = (x % 3) == 0; break;
        case 3: inv = ((x + y) % 3) == 0; break;
        case 4: inv = (((y / 2) + (x / 3)) % 2) == 0; break;
        case 5: inv = ((x * y) % 2 + (x * y) % 3) == 0; break;
        case 6: inv = ((((x * y) % 2) + ((x * y) % 3)) % 2) == 0; break;
        default: inv = ((((x + y) % 2) + ((x * y) % 3)) % 2) == 0; break;
      }
      if (inv) modules_[idx] ^= 1;
    }
  }

  // Format bits (ECC-L = 01, mask = bestMask)
  int dataBits = (1 << 3) | bestMask;
  int rem = dataBits;
  for (int i = 0; i < 10; ++i) rem = (rem << 1) ^ (((rem >> 9) & 1) * 0x537);
  int fmt = ((dataBits << 10) | rem) ^ 0x5412;

  for (int i = 0; i <= 5; ++i) setFunc(8, i, ((fmt >> i) & 1) != 0);
  setFunc(8, 7, ((fmt >> 6) & 1) != 0);
  setFunc(8, 8, ((fmt >> 7) & 1) != 0);
  setFunc(7, 8, ((fmt >> 8) & 1) != 0);
  for (int i = 9; i < 15; ++i) setFunc(14 - i, 8, ((fmt >> i) & 1) != 0);

  for (int i = 0; i < 8; ++i) setFunc(size_ - 1 - i, 8, ((fmt >> i) & 1) != 0);
  for (int i = 8; i < 15; ++i) setFunc(8, size_ - 15 + i, ((fmt >> i) & 1) != 0);
  setFunc(8, size_ - 8, true);

  return true;
}

}  // namespace clara
