#include "net/WebBrowser.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <sstream>

namespace clara {

namespace {

std::string toLower(std::string s) {
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

std::string trim(std::string s) {
  while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
  size_t b = 0;
  while (b < s.size() && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
  return s.substr(b);
}

std::string urlEncode(const std::string& s) {
  std::string out;
  for (unsigned char c : s) {
    if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
      out.push_back(static_cast<char>(c));
    } else if (c == ' ') {
      out.push_back('+');
    } else {
      char buf[4];
      std::snprintf(buf, sizeof(buf), "%%%02X", c);
      out += buf;
    }
  }
  return out;
}

std::string decodeEntities(const std::string& in) {
  std::string out;
  out.reserve(in.size());
  for (size_t i = 0; i < in.size(); ++i) {
    if (in[i] == '&') {
      size_t semi = in.find(';', i + 1);
      if (semi != std::string::npos && semi - i <= 10) {
        std::string ent = in.substr(i + 1, semi - i - 1);
        if (ent == "amp") { out.push_back('&'); i = semi; continue; }
        if (ent == "lt") { out.push_back('<'); i = semi; continue; }
        if (ent == "gt") { out.push_back('>'); i = semi; continue; }
        if (ent == "quot") { out.push_back('"'); i = semi; continue; }
        if (ent == "apos" || ent == "#39") { out.push_back('\''); i = semi; continue; }
        if (ent == "nbsp") { out.push_back(' '); i = semi; continue; }
        if (ent == "mdash" || ent == "#8212") { out += "—"; i = semi; continue; }
        if (ent == "ndash" || ent == "#8211") { out += "–"; i = semi; continue; }
        if (ent == "rsquo" || ent == "#8217") { out.push_back('\''); i = semi; continue; }
        if (ent == "rdquo" || ent == "#8221") { out.push_back('"'); i = semi; continue; }
        if (ent == "ldquo" || ent == "#8220") { out.push_back('"'); i = semi; continue; }
      }
    }
    out.push_back(in[i]);
  }
  return out;
}

std::string resolveUrl(const std::string& baseUrl, const std::string& rel) {
  if (rel.empty() || rel[0] == '#') return {};
  if (rel.rfind("javascript:", 0) == 0 || rel.rfind("mailto:", 0) == 0) return {};
  if (rel.rfind("http://", 0) == 0 || rel.rfind("https://", 0) == 0) return rel;
  if (rel.rfind("//", 0) == 0) return "https:" + rel;
  size_t schemeEnd = baseUrl.find("://");
  if (schemeEnd == std::string::npos) return rel;
  size_t hostEnd = baseUrl.find('/', schemeEnd + 3);
  std::string origin = (hostEnd == std::string::npos) ? baseUrl : baseUrl.substr(0, hostEnd);
  if (rel[0] == '/') return origin + rel;
  size_t lastSlash = baseUrl.find_last_of('/');
  if (lastSlash != std::string::npos && lastSlash > schemeEnd + 2) {
    return baseUrl.substr(0, lastSlash + 1) + rel;
  }
  return origin + "/" + rel;
}

std::string extractAttr(const std::string& tag, const std::string& attrName) {
  std::string low = toLower(tag);
  std::string pat = toLower(attrName) + "=";
  size_t p = low.find(pat);
  if (p == std::string::npos) return {};
  size_t q = p + pat.size();
  if (q >= tag.size()) return {};
  char quote = tag[q];
  if (quote != '"' && quote != '\'') return {};
  size_t e = tag.find(quote, q + 1);
  if (e == std::string::npos) return {};
  return tag.substr(q + 1, e - (q + 1));
}

}  // namespace

WebBrowser::WebBrowser() { loadStartPage(); }

void WebBrowser::loadStartPage() {
  page_.url = "clara://start";
  page_.title = "Clara E-Ink Reader Browser";
  page_.prose =
      "Welcome to Clara AIOS Reader Mode.\n\n"
      "Tap the address bar above to enter any website URL or search query, or select one of the E-Ink friendly "
      "bookmarks below. Pages are stripped of clutter into crisp 300 PPI serif typography with extracted links.\n\n"
      "Tip: Use '✦ Synthesize' to summarize any web article with Gemini AI, or 'Save Article' to store it as a "
      "Markdown note and book in your library.";
  page_.links = {
      {"Wikipedia — Main / Search", "https://en.m.wikipedia.org/wiki/Special:Search"},
      {"Hacker News (Text)", "https://news.ycombinator.com/"},
      {"NPR Text-Only News", "https://text.npr.org/"},
      {"CNN Lite News", "https://lite.cnn.com/"},
      {"DuckDuckGo Lite Search", "https://lite.duckduckgo.com/lite/"},
      {"Standard Ebooks Catalog", "https://standardebooks.org/ebooks"},
  };
  statusMsg_ = "Ready";
}

std::string WebBrowser::normalizeInput(const std::string& input) {
  std::string s = trim(input);
  if (s.empty()) return "clara://start";
  if (s == "clara://start") return s;
  if (s.rfind("http://", 0) == 0 || s.rfind("https://", 0) == 0) return s;
  if (s.find(' ') == std::string::npos && s.find('.') != std::string::npos) {
    return "https://" + s;
  }
  return "https://lite.duckduckgo.com/lite/?q=" + urlEncode(s);
}

WebPage WebBrowser::parseHtmlToPage(const std::string& baseUrl, const std::string& html) {
  WebPage out;
  out.url = baseUrl;

  std::string proseRaw;
  bool inTag = false;
  int skipDepth = 0;
  std::string skipTagName;
  std::string tagBuf;
  bool lastSpace = true;

  bool inAnchor = false;
  std::string curHref;
  std::string curAnchorText;
  bool inTitle = false;
  std::string titleText;

  for (size_t i = 0; i < html.size(); ++i) {
    char c = html[i];
    if (c == '<') {
      inTag = true;
      tagBuf.clear();
      continue;
    }
    if (inTag) {
      if (c == '>') {
        inTag = false;
        std::string t = trim(tagBuf);
        std::string low = toLower(t);
        std::string name = low;
        size_t sp = name.find_first_of(" \t\r\n/");
        if (sp != std::string::npos) {
          if (low[0] == '/') {
            size_t sp2 = low.find_first_of(" \t\r\n", 1);
            name = (sp2 == std::string::npos) ? low : low.substr(0, sp2);
          } else {
            name = low.substr(0, sp);
          }
        }

        if (skipDepth > 0) {
          if (name == "/" + skipTagName) {
            --skipDepth;
            if (skipDepth == 0) skipTagName.clear();
          } else if (name == skipTagName) {
            ++skipDepth;
          }
          continue;
        }

        if (name == "script" || name == "style" || name == "noscript" || name == "svg" || name == "nav") {
          skipDepth = 1;
          skipTagName = name;
          continue;
        }
        if (name == "title") {
          inTitle = true;
          continue;
        }
        if (name == "/title") {
          inTitle = false;
          continue;
        }
        if (name == "a") {
          std::string href = resolveUrl(baseUrl, extractAttr(t, "href"));
          if (!href.empty()) {
            inAnchor = true;
            curHref = std::move(href);
            curAnchorText.clear();
          }
          continue;
        }
        if (name == "/a") {
          if (inAnchor) {
            std::string lbl = trim(decodeEntities(curAnchorText));
            if (lbl.size() >= 2 && out.links.size() < 40) {
              bool dup = false;
              for (const auto& l : out.links) {
                if (l.url == curHref) { dup = true; break; }
              }
              if (!dup) out.links.push_back({lbl, curHref});
            }
            inAnchor = false;
          }
          if (!proseRaw.empty() && proseRaw.back() != ' ' && proseRaw.back() != '\n') {
            proseRaw.push_back(' ');
            lastSpace = true;
          }
          continue;
        }
        if (name == "p" || name == "/p" || name == "div" || name == "/div" ||
            name == "br" || name == "li" || name == "h1" || name == "/h1" ||
            name == "h2" || name == "/h2" || name == "h3" || name == "/h3" ||
            name == "tr") {
          if (!proseRaw.empty() && proseRaw.back() != '\n') {
            proseRaw.push_back('\n');
            lastSpace = true;
          }
        }
      } else if (tagBuf.size() < 512) {
        tagBuf.push_back(c);
      }
      continue;
    }

    if (skipDepth > 0) continue;
    if (inTitle) {
      if (c != '\r' && c != '\n') titleText.push_back(c);
      continue;
    }
    if (inAnchor && curAnchorText.size() < 120) {
      if (c == '\r' || c == '\n' || c == '\t') curAnchorText.push_back(' ');
      else curAnchorText.push_back(c);
    }
    if (c == '\r' || c == '\n' || c == '\t' || c == ' ') {
      if (!lastSpace) {
        proseRaw.push_back(' ');
        lastSpace = true;
      }
    } else {
      proseRaw.push_back(c);
      lastSpace = false;
    }
  }

  out.title = trim(decodeEntities(titleText));
  if (out.title.empty()) out.title = baseUrl;

  std::string decoded = decodeEntities(proseRaw);
  std::istringstream iss(decoded);
  std::string line;
  while (std::getline(iss, line)) {
    std::string tr = trim(line);
    if (tr.size() < 2) continue;
    if (!out.prose.empty()) out.prose += "\n\n";
    out.prose += tr;
  }
  if (out.prose.empty()) out.prose = "(No readable text extracted from this page.)";
  return out;
}

bool WebBrowser::navigate(Platform& platform, const std::string& urlOrQuery, bool pushHistory) {
  std::string target = normalizeInput(urlOrQuery);
  if (target == "clara://start") {
    if (pushHistory && !page_.url.empty() && page_.url != target) backStack_.push_back(page_.url);
    loadStartPage();
    return true;
  }

  int status = 0;
  std::string html;
  if (!platform.httpGet(target, status, html, 30)) {
    statusMsg_ = "Failed to load URL (HTTP " + std::to_string(status) + ")";
    return false;
  }

  if (pushHistory && !page_.url.empty() && page_.url != target) {
    backStack_.push_back(page_.url);
    forwardStack_.clear();
  }
  page_ = parseHtmlToPage(target, html);
  statusMsg_ = "Loaded (" + std::to_string(page_.links.size()) + " links)";
  return true;
}

bool WebBrowser::back(Platform& platform) {
  if (backStack_.empty()) return false;
  std::string prev = backStack_.back();
  backStack_.pop_back();
  forwardStack_.push_back(page_.url);
  return navigate(platform, prev, false);
}

bool WebBrowser::forward(Platform& platform) {
  if (forwardStack_.empty()) return false;
  std::string nxt = forwardStack_.back();
  forwardStack_.pop_back();
  backStack_.push_back(page_.url);
  return navigate(platform, nxt, false);
}

bool WebBrowser::reload(Platform& platform) {
  return navigate(platform, page_.url, false);
}

std::vector<std::vector<std::string>> WebBrowser::paginate(const FontEngine& fonts, int widthPx, int heightPx) const {
  std::vector<std::vector<std::string>> pages;
  auto lines = fonts.wrapLines(page_.prose, FontStyle::SerifRegular, 28, widthPx);
  int step = fonts.lineHeight(FontStyle::SerifRegular, 28) + 12;
  int linesPerPage = std::max(4, heightPx / std::max(1, step));

  std::vector<std::string> cur;
  for (const auto& l : lines) {
    if (cur.empty() && l.empty()) continue;
    cur.push_back(l);
    if (static_cast<int>(cur.size()) >= linesPerPage) {
      pages.push_back(std::move(cur));
      cur.clear();
    }
  }
  if (!cur.empty()) pages.push_back(std::move(cur));
  if (pages.empty()) pages.push_back({"(Empty page)"});
  return pages;
}

}  // namespace clara
