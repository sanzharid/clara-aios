#pragma once

#include <cstdint>
#include <vector>

namespace clara {

bool decodeImageToGray(const uint8_t* encoded, size_t encodedLen,
                       std::vector<uint8_t>& grayOut, int& wOut, int& hOut);

}  // namespace clara
