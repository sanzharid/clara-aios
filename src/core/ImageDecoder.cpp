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
  if (!stbi_info_from_memory(encoded, static_cast<int>(encodedLen), &w, &h, &comp)) return false;
  // Transparent pictures (line art, ornaments) sit on white paper, not on black.
  const bool alpha = comp == 2 || comp == 4;
  unsigned char* pixels =
      stbi_load_from_memory(encoded, static_cast<int>(encodedLen), &w, &h, &comp, alpha ? 2 : 1);
  if (!pixels || w <= 0 || h <= 0) {
    if (pixels) stbi_image_free(pixels);
    return false;
  }
  const size_t count = static_cast<size_t>(w) * static_cast<size_t>(h);
  if (alpha) {
    grayOut.resize(count);
    for (size_t i = 0; i < count; ++i) {
      const int a = pixels[i * 2 + 1];
      grayOut[i] = static_cast<uint8_t>((pixels[i * 2] * a + 255 * (255 - a)) / 255);
    }
  } else {
    grayOut.assign(pixels, pixels + count);
  }
  stbi_image_free(pixels);
  wOut = w;
  hOut = h;
  return true;
}

bool imageDimensions(const uint8_t* encoded, size_t encodedLen, int& wOut, int& hOut) {
  int comp = 0;
  return encoded && stbi_info_from_memory(encoded, static_cast<int>(encodedLen), &wOut, &hOut, &comp) != 0 &&
         wOut > 0 && hOut > 0;
}

}  // namespace clara
