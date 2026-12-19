#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace clara {

class QrCode {
 public:
  // Encodes text in Byte mode with ECC-L (auto version 2..5, up to 106 bytes).
  bool encode(const std::string& text);

  int size() const { return size_; }
  bool module(int x, int y) const {
    if (x < 0 || y < 0 || x >= size_ || y >= size_) return false;
    return modules_[static_cast<size_t>(y) * size_ + x] != 0;
  }

 private:
  int size_ = 0;
  std::vector<uint8_t> modules_;
  std::vector<uint8_t> isFunc_;

  void setFunc(int x, int y, bool dark);
  void drawFinder(int x, int y);
};

}  // namespace clara
