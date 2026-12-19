#pragma once

#include "gfx/FontEngine.h"
#include "platform/Platform.h"

#include <string>
#include <vector>

namespace clara {

struct WebLink {
  std::string label;
  std::string url;
};

struct WebPage {
  std::string url;
  std::string title;
  std::string prose;
  std::vector<WebLink> links;
};

class WebBrowser {
 public:
  WebBrowser();

  bool navigate(Platform& platform, const std::string& urlOrQuery, bool pushHistory = true);
  bool back(Platform& platform);
  bool forward(Platform& platform);
  bool reload(Platform& platform);

  bool canBack() const { return !backStack_.empty(); }
  bool canForward() const { return !forwardStack_.empty(); }
  const WebPage& currentPage() const { return page_; }
  const std::string& statusMsg() const { return statusMsg_; }

  std::vector<std::vector<std::string>> paginate(const FontEngine& fonts, int widthPx, int heightPx) const;

 private:
  WebPage page_;
  std::vector<std::string> backStack_;
  std::vector<std::string> forwardStack_;
  std::string statusMsg_;

  void loadStartPage();
  static std::string normalizeInput(const std::string& input);
  static WebPage parseHtmlToPage(const std::string& baseUrl, const std::string& html);
};

}  // namespace clara
