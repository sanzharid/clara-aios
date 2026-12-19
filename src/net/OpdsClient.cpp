#include "net/OpdsClient.h"

#include <algorithm>
#include <cctype>
#include <filesystem>

namespace fs = std::filesystem;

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

std::string decodeBasicXml(std::string s) {
  auto rep = [&](const std::string& from, const std::string& to) {
    size_t p = 0;
    while ((p = s.find(from, p)) != std::string::npos) {
      s.replace(p, from.size(), to);
      p += to.size();
    }
  };
  rep("&amp;", "&");
  rep("&lt;", "<");
  rep("&gt;", ">");
  rep("&quot;", "\"");
  rep("&apos;", "'");
  return s;
}

std::string extractBetween(const std::string& xml, const std::string& openTag, const std::string& closeTag) {
  size_t p = xml.find(openTag);
  if (p == std::string::npos) return {};
  size_t gt = xml.find('>', p);
  if (gt == std::string::npos) return {};
  size_t c = xml.find(closeTag, gt + 1);
  if (c == std::string::npos) return {};
  return trim(decodeBasicXml(xml.substr(gt + 1, c - (gt + 1))));
}

std::string extractAttr(const std::string& tag, const std::string& key) {
  std::string pat = key + "=";
  size_t p = tag.find(pat);
  if (p == std::string::npos) return {};
  size_t q = p + pat.size();
  if (q >= tag.size()) return {};
  char quote = tag[q];
  if (quote != '"' && quote != '\'') return {};
  size_t e = tag.find(quote, q + 1);
  if (e == std::string::npos) return {};
  return decodeBasicXml(tag.substr(q + 1, e - (q + 1)));
}

std::string resolveUrl(const std::string& baseUrl, const std::string& rel) {
  if (rel.rfind("http://", 0) == 0 || rel.rfind("https://", 0) == 0) return rel;
  size_t schemeEnd = baseUrl.find("://");
  if (schemeEnd == std::string::npos) return rel;
  size_t hostEnd = baseUrl.find('/', schemeEnd + 3);
  std::string origin = (hostEnd == std::string::npos) ? baseUrl : baseUrl.substr(0, hostEnd);
  if (!rel.empty() && rel[0] == '/') return origin + rel;
  size_t lastSlash = baseUrl.find_last_of('/');
  if (lastSlash != std::string::npos && lastSlash > schemeEnd + 2) {
    return baseUrl.substr(0, lastSlash + 1) + rel;
  }
  return origin + "/" + rel;
}

}  // namespace

std::vector<OpdsCatalogEntry> OpdsClient::fetchFeed(Platform& platform, const std::string& feedUrl,
                                                    std::string& errOut) {
  std::vector<OpdsCatalogEntry> entries;
  int status = 0;
  std::string xml;
  if (!platform.httpGet(feedUrl, status, xml, 30)) {
    errOut = "Failed to fetch OPDS feed (HTTP " + std::to_string(status) + ")";
    return entries;
  }

  size_t pos = 0;
  while (pos < xml.size()) {
    size_t es = xml.find("<entry", pos);
    if (es == std::string::npos) break;
    size_t ee = xml.find("</entry>", es);
    if (ee == std::string::npos) break;
    std::string chunk = xml.substr(es, ee - es);
    pos = ee + 8;

    OpdsCatalogEntry item;
    item.title = extractBetween(chunk, "<title", "</title>");
    std::string authorBlock = extractBetween(chunk, "<author", "</author>");
    item.author = extractBetween(authorBlock, "<name", "</name>");
    if (item.author.empty()) item.author = "Cloud Catalog";

    // Find acquisition link
    size_t lpos = 0;
    while (lpos < chunk.size()) {
      size_t lt = chunk.find("<link", lpos);
      if (lt == std::string::npos) break;
      size_t gt = chunk.find('>', lt);
      if (gt == std::string::npos) break;
      std::string tag = chunk.substr(lt, gt - lt + 1);
      lpos = gt + 1;

      std::string rel = toLower(extractAttr(tag, "rel"));
      std::string type = toLower(extractAttr(tag, "type"));
      std::string href = extractAttr(tag, "href");
      if (href.empty()) continue;
      if (rel.find("acquisition") != std::string::npos || type.find("epub") != std::string::npos ||
          type.find("pdf") != std::string::npos || type.find("cbz") != std::string::npos ||
          type.find("fb2") != std::string::npos) {
        if (type.find("epub") != std::string::npos || toLower(href).find(".epub") != std::string::npos) {
          item.format = "EPUB";
        } else if (type.find("pdf") != std::string::npos) {
          item.format = "PDF";
        } else if (type.find("cbz") != std::string::npos) {
          item.format = "CBZ";
        } else if (type.find("fb2") != std::string::npos) {
          item.format = "FB2";
        } else {
          item.format = "EPUB";
        }
        item.downloadUrl = resolveUrl(feedUrl, href);
        if (item.format == "EPUB") break;  // prefer EPUB
      }
    }

    if (!item.title.empty() && !item.downloadUrl.empty()) {
      entries.push_back(std::move(item));
      if (entries.size() >= 25) break;
    }
  }

  if (entries.empty()) errOut = "No downloadable entries found in feed";
  return entries;
}

bool OpdsClient::downloadBook(Platform& platform, const std::string& url,
                              const std::string& downloadsDir, std::string& savedPathOut,
                              std::string& errOut) {
  std::error_code ec;
  fs::create_directories(downloadsDir, ec);

  std::string fname = "cloud_book.epub";
  size_t q = url.find_first_of("?#");
  std::string cleanUrl = (q == std::string::npos) ? url : url.substr(0, q);
  size_t sl = cleanUrl.find_last_of('/');
  if (sl != std::string::npos && sl + 1 < cleanUrl.size()) {
    std::string candidate = cleanUrl.substr(sl + 1);
    if (candidate.find('.') != std::string::npos) fname = candidate;
  }
  for (char& c : fname) {
    if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') {
      c = '_';
    }
  }
  fs::path dst = fs::path(downloadsDir) / fname;
  int status = 0;
  if (!platform.httpDownloadToFile(url, dst.string(), status, 90)) {
    errOut = "Download failed (HTTP " + std::to_string(status) + ")";
    return false;
  }
  savedPathOut = dst.string();
  return true;
}

}  // namespace clara
