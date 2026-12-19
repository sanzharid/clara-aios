#include "core/ImageDecoder.h"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_ONLY_BMP
#define STBI_ONLY_GIF
#include "third_party/stb_image.h"

namespace clara {

bool decodeImageToGray(const uint8_t* encoded, size_t encodedLen,
                       std::vector<uint8_t>& grayOut, int& wOut, int& hOut) {
  grayOut.clear();
  wOut = 0;
  hOut = 0;
  if (!encoded || encodedLen == 0) return false;
  int w = 0, h = 0, comp = 0;
  unsigned char* pixels = stbi_load_from_memory(encoded, static_cast<int>(encodedLen), &w, &h, &comp, 1);
  if (!pixels || w <= 0 || h <= 0) {
    if (pixels) stbi_image_free(pixels);
    return false;
  }
  grayOut.assign(pixels, pixels + static_cast<size_t>(w) * static_cast<size_t>(h));
  stbi_image_free(pixels);
  wOut = w;
  hOut = h;
  return true;
}

}  // namespace clara
