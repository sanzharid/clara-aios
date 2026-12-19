#pragma once

#include "platform/Platform.h"

#include <string>
#include <vector>

namespace clara {

struct OpdsCatalogEntry {
  std::string title;
  std::string author;
  std::string format;       // "EPUB" | "PDF" | "CBZ" | "FB2"
  std::string downloadUrl;
};

class OpdsClient {
 public:
  static std::vector<OpdsCatalogEntry> fetchFeed(Platform& platform, const std::string& feedUrl,
                                                 std::string& errOut);

  static bool downloadBook(Platform& platform, const std::string& url,
                           const std::string& downloadsDir, std::string& savedPathOut,
                           std::string& errOut);
};

}  // namespace clara
