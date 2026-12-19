#include "net/OtaUpdater.h"

#include <ArduinoJson.h>
#include "miniz.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <sstream>
#include <string>
#include <vector>

#if !defined(_WIN32)
#include <sys/stat.h>
#endif

namespace fs = std::filesystem;

namespace clara {

namespace {

// FIPS 180-4 SHA-256 constants
constexpr uint32_t kSha256K[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
};

inline uint32_t rotr32(uint32_t x, uint32_t n) { return (x >> n) | (x << (32u - n)); }

inline uint16_t readLe16(const uint8_t* p) {
  return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

inline uint32_t readLe32(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) |
         (static_cast<uint32_t>(p[1]) << 8) |
         (static_cast<uint32_t>(p[2]) << 16) |
         (static_cast<uint32_t>(p[3]) << 24);
}

std::string toLowerHex(std::string s) {
  std::string out;
  for (unsigned char ch : s) {
    if (!std::isspace(ch)) out.push_back(static_cast<char>(std::tolower(ch)));
  }
  return out;
}

bool writeFileBytes(const fs::path& dst, const uint8_t* data, size_t len, bool executable) {
  std::error_code ec;
  fs::create_directories(dst.parent_path(), ec);
  FILE* f = std::fopen(dst.string().c_str(), "wb");
  if (!f) return false;
  bool ok = (len == 0) || (std::fwrite(data, 1, len, f) == len);
  if (std::fclose(f) != 0) ok = false;
#if !defined(_WIN32)
  if (ok && executable) {
    ::chmod(dst.string().c_str(), 0755);
  }
#else
  (void)executable;
#endif
  return ok;
}

bool atomicReplaceWithBackup(const fs::path& target, const uint8_t* data, size_t len,
                             bool makeBackup, bool executable) {
  fs::path tmpPath = target;
  tmpPath += ".new";
  if (!writeFileBytes(tmpPath, data, len, executable)) {
    return false;
  }

  std::error_code ec;
  if (makeBackup && fs::exists(target, ec)) {
    fs::path bakPath = target;
    bakPath += ".bak";
    fs::remove(bakPath, ec);
    ec.clear();
    fs::rename(target, bakPath, ec);
    if (ec) {
      fs::remove(target, ec);
    }
  } else if (fs::exists(target, ec)) {
    fs::remove(target, ec);
  }

  ec.clear();
  fs::rename(tmpPath, target, ec);
  if (ec) {
    fs::remove(tmpPath, ec);
    return false;
  }
#if !defined(_WIN32)
  if (executable) ::chmod(target.string().c_str(), 0755);
#endif
  return true;
}

std::string normalizeZipName(const std::string& raw) {
  std::string out = raw;
  for (char& c : out) {
    if (c == '\\') c = '/';
  }
  while (out.rfind("./", 0) == 0) out.erase(0, 2);
  while (!out.empty() && out.front() == '/') out.erase(out.begin());
  return out;
}

bool isSafeFilename(const std::string& name) {
  if (name.empty() || name.find("..") != std::string::npos) return false;
  if (name.find('/') != std::string::npos || name.find('\\') != std::string::npos) return false;
  return true;
}

}  // namespace

std::string sha256Hex(const uint8_t* data, size_t len) {
  uint32_t h[8] = {
      0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
      0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u,
  };

  auto compress = [&](const uint8_t block[64]) {
    uint32_t w[64];
    for (int i = 0; i < 16; ++i) {
      w[i] = (static_cast<uint32_t>(block[i * 4]) << 24) |
             (static_cast<uint32_t>(block[i * 4 + 1]) << 16) |
             (static_cast<uint32_t>(block[i * 4 + 2]) << 8) |
             static_cast<uint32_t>(block[i * 4 + 3]);
    }
    for (int i = 16; i < 64; ++i) {
      uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
      uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
    uint32_t e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 64; ++i) {
      uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
      uint32_t ch = (e & f) ^ ((~e) & g);
      uint32_t temp1 = hh + S1 + ch + kSha256K[i] + w[i];
      uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
      uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
      uint32_t temp2 = S0 + maj;

      hh = g;
      g = f;
      f = e;
      e = d + temp1;
      d = c;
      c = b;
      b = a;
      a = temp1 + temp2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d;
    h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
  };

  size_t fullBlocks = len / 64;
  for (size_t i = 0; i < fullBlocks; ++i) {
    compress(data + i * 64);
  }

  uint8_t tail[128] = {};
  size_t rem = len % 64;
  if (rem > 0) std::memcpy(tail, data + fullBlocks * 64, rem);
  tail[rem] = 0x80u;
  size_t padTotal = (rem < 56) ? 64 : 128;
  uint64_t bitLen = static_cast<uint64_t>(len) * 8ull;
  for (int i = 0; i < 8; ++i) {
    tail[padTotal - 1 - i] = static_cast<uint8_t>((bitLen >> (i * 8)) & 0xFFu);
  }
  compress(tail);
  if (padTotal == 128) compress(tail + 64);

  char hex[65];
  for (int i = 0; i < 8; ++i) {
    std::snprintf(hex + i * 8, 9, "%08x", h[i]);
  }
  hex[64] = '\0';
  return std::string(hex);
}

namespace {

std::vector<uint64_t> parseVersionParts(const std::string& raw) {
  std::vector<uint64_t> parts;
  size_t i = 0;
  while (i < raw.size() && std::isspace(static_cast<unsigned char>(raw[i]))) ++i;
  if (i < raw.size() && (raw[i] == 'v' || raw[i] == 'V')) ++i;

  size_t end = raw.find('-', i);
  if (end == std::string::npos) end = raw.size();

  uint64_t cur = 0;
  bool hasDigit = false;
  for (size_t pos = i; pos <= end; ++pos) {
    char ch = (pos < end) ? raw[pos] : '.';
    if (std::isdigit(static_cast<unsigned char>(ch))) {
      cur = cur * 10u + static_cast<uint64_t>(ch - '0');
      hasDigit = true;
    } else if (ch == '.') {
      if (hasDigit) {
        parts.push_back(cur);
        cur = 0;
        hasDigit = false;
      } else if (pos < end) {
        parts.push_back(0);
      }
    } else {
      break;
    }
  }
  if (hasDigit) parts.push_back(cur);
  return parts;
}

bool endsWith(const std::string& s, const std::string& suffix) {
  return s.size() >= suffix.size() &&
         s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

std::string stripVersionTag(const std::string& tag, const std::string& channelSuffix) {
  std::string out = tag;
  if (!out.empty() && (out[0] == 'v' || out[0] == 'V')) out.erase(0, 1);
  if (!channelSuffix.empty() && endsWith(out, channelSuffix)) {
    out.resize(out.size() - channelSuffix.size());
  }
  return out;
}

bool isHexDigitChar(char c) {
  return std::isxdigit(static_cast<unsigned char>(c)) != 0;
}

}  // namespace

int compareVersions(const std::string& a, const std::string& b) {
  auto pa = parseVersionParts(a);
  auto pb = parseVersionParts(b);
  size_t n = std::max(pa.size(), pb.size());
  for (size_t i = 0; i < n; ++i) {
    uint64_t va = (i < pa.size()) ? pa[i] : 0;
    uint64_t vb = (i < pb.size()) ? pb[i] : 0;
    if (va < vb) return -1;
    if (va > vb) return 1;
  }
  return 0;
}

GithubReleaseInfo parseGithubReleasesJson(const std::string& jsonBody,
                                          const std::string& channelSuffix,
                                          const std::string& preferredZipName,
                                          const std::string& preferredBinName,
                                          const std::string& shaFileName) {
  GithubReleaseInfo best;
  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, jsonBody);
  if (err) {
    best.error = std::string("Invalid releases JSON: ") + err.c_str();
    return best;
  }
  if (!doc.is<JsonArrayConst>()) {
    best.error = "Releases response is not an array";
    return best;
  }

  for (JsonObjectConst rel : doc.as<JsonArrayConst>()) {
    if (rel["draft"] | false) continue;
    if (rel["prerelease"] | false) continue;
    std::string tag = rel["tag_name"] | "";
    if (tag.empty() || !endsWith(tag, channelSuffix)) continue;

    std::string zipUrl, zipName;
    size_t zipSize = 0;
    std::string binUrl, binName;
    size_t binSize = 0;
    std::string shaUrl;

    if (rel["assets"].is<JsonArrayConst>()) {
      for (JsonObjectConst asset : rel["assets"].as<JsonArrayConst>()) {
        std::string name = asset["name"] | "";
        std::string url = asset["browser_download_url"] | "";
        size_t sz = asset["size"] | static_cast<size_t>(0);
        if (name.empty() || url.empty()) continue;
        if (name == preferredZipName) {
          zipName = name;
          zipUrl = url;
          zipSize = sz;
        } else if (name == preferredBinName) {
          binName = name;
          binUrl = url;
          binSize = sz;
        } else if (!shaFileName.empty() && name == shaFileName) {
          shaUrl = url;
        }
      }
    }

    std::string chosenName = !zipUrl.empty() ? zipName : binName;
    std::string chosenUrl = !zipUrl.empty() ? zipUrl : binUrl;
    size_t chosenSize = !zipUrl.empty() ? zipSize : binSize;
    if (chosenUrl.empty()) continue;

    GithubReleaseInfo cand;
    cand.found = true;
    cand.tag = tag;
    cand.version = stripVersionTag(tag, channelSuffix);
    cand.title = rel["name"] | tag;
    cand.assetName = chosenName;
    cand.downloadUrl = chosenUrl;
    cand.sha256Url = shaUrl;
    cand.assetSize = chosenSize;

    if (!best.found || compareVersions(cand.version, best.version) > 0) {
      best = std::move(cand);
    }
  }

  if (!best.found) {
    best.error = "No release found for " + channelSuffix;
  }
  return best;
}

std::string extractSha256ForAsset(const std::string& shaText, const std::string& assetName) {
  if (shaText.empty() || assetName.empty()) return "";
  std::istringstream iss(shaText);
  std::string line;
  while (std::getline(iss, line)) {
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n' ||
                             std::isspace(static_cast<unsigned char>(line.back())))) {
      line.pop_back();
    }
    size_t start = 0;
    while (start < line.size() && std::isspace(static_cast<unsigned char>(line[start]))) ++start;
    if (line.size() - start < 65) continue;

    bool validHex = true;
    for (size_t i = 0; i < 64; ++i) {
      if (!isHexDigitChar(line[start + i])) {
        validHex = false;
        break;
      }
    }
    if (!validHex) continue;
    size_t rest = start + 64;
    if (rest >= line.size() || !std::isspace(static_cast<unsigned char>(line[rest]))) continue;
    while (rest < line.size() && std::isspace(static_cast<unsigned char>(line[rest]))) ++rest;
    if (rest < line.size() && line[rest] == '*') ++rest;
    std::string fname = line.substr(rest);
    if (fname == assetName) {
      return toLowerHex(line.substr(start, 64));
    }
  }
  return "";
}

bool validateArmStaticElf(const uint8_t* data, size_t len, std::string& errOut, size_t minSize) {
  if (!data || len < std::max<size_t>(52, minSize)) {
    errOut = "ELF binary too small";
    return false;
  }
  if (data[0] != 0x7Fu || data[1] != 'E' || data[2] != 'L' || data[3] != 'F') {
    errOut = "Invalid ELF magic";
    return false;
  }
  if (data[4] != 1 || data[5] != 1) {
    errOut = "Expected 32-bit little-endian ELF";
    return false;
  }
  uint16_t eMachine = readLe16(data + 18);
  if (eMachine != 40) {
    errOut = "Expected ARM ELF (e_machine=40)";
    return false;
  }
  uint32_t ePhoff = readLe32(data + 28);
  uint16_t ePhentsize = readLe16(data + 42);
  uint16_t ePhnum = readLe16(data + 44);
  if (ePhnum == 0 || ePhentsize < 32) {
    errOut = "Invalid ELF program headers";
    return false;
  }
  size_t phEnd = static_cast<size_t>(ePhoff) + static_cast<size_t>(ePhentsize) * static_cast<size_t>(ePhnum);
  if (phEnd > len) {
    errOut = "Truncated ELF program headers";
    return false;
  }
  for (uint16_t i = 0; i < ePhnum; ++i) {
    uint32_t pType = readLe32(data + ePhoff + static_cast<size_t>(i) * ePhentsize);
    if (pType == 3) {  // PT_INTERP -> dynamically linked
      errOut = "Dynamic ELF rejected (PT_INTERP present; must be static)";
      return false;
    }
  }
  return true;
}

OtaResult applyOtaPayload(const std::string& appDir, const uint8_t* data, size_t len,
                          const std::string& expectedSha256Hex, size_t minElfBytes) {
  OtaResult res;
  if (appDir.empty()) {
    res.message = "OTA app directory not configured";
    return res;
  }
  if (!data || len < 16) {
    res.message = "Empty or truncated OTA payload";
    return res;
  }

  res.sha256 = sha256Hex(data, len);
  if (!expectedSha256Hex.empty()) {
    std::string want = toLowerHex(expectedSha256Hex);
    if (want.size() != 64 || want != res.sha256) {
      res.message = "SHA-256 mismatch (expected " + want + ", got " + res.sha256 + ")";
      return res;
    }
  }

  std::error_code ec;
  fs::create_directories(fs::path(appDir), ec);

  // Case 1: Raw ELF32 ARM static binary
  if (data[0] == 0x7Fu && data[1] == 'E' && data[2] == 'L' && data[3] == 'F') {
    std::string elfErr;
    if (!validateArmStaticElf(data, len, elfErr, minElfBytes)) {
      res.message = elfErr;
      return res;
    }
    fs::path binPath = fs::path(appDir) / "clara-aios";
    if (!atomicReplaceWithBackup(binPath, data, len, true, true)) {
      res.message = "Failed to write updated clara-aios binary";
      return res;
    }
    res.ok = true;
    res.filesUpdated = 1;
    res.message = "Updated clara-aios binary";
    return res;
  }

  // Case 2: ZIP bundle (clara-ota.zip)
  if (data[0] == 'P' && data[1] == 'K' && data[2] == 0x03 && data[3] == 0x04) {
    mz_zip_archive zip{};
    if (!mz_zip_reader_init_mem(&zip, data, len, 0)) {
      res.message = "Invalid OTA ZIP archive";
      return res;
    }

    int binIdx = -1;
    int claraShIdx = -1;
    std::vector<std::pair<int, std::string>> fontEntries;

    mz_uint numFiles = mz_zip_reader_get_num_files(&zip);
    for (mz_uint i = 0; i < numFiles; ++i) {
      mz_zip_archive_file_stat st{};
      if (!mz_zip_reader_file_stat(&zip, i, &st) || st.m_is_directory) continue;
      std::string name = normalizeZipName(st.m_filename);
      if (name == "clara-aios") {
        binIdx = static_cast<int>(i);
      } else if (name == "clara.sh") {
        claraShIdx = static_cast<int>(i);
      } else if (name.rfind("fonts/", 0) == 0) {
        std::string fn = name.substr(6);
        if (isSafeFilename(fn) && fn.size() > 4) {
          std::string ext = fn.substr(fn.size() - 4);
          for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
          if (ext == ".ttf" || ext == ".otf") {
            fontEntries.emplace_back(static_cast<int>(i), fn);
          }
        }
      }
    }

    if (binIdx < 0) {
      mz_zip_reader_end(&zip);
      res.message = "OTA ZIP missing clara-aios binary";
      return res;
    }

    // Validate clara-aios BEFORE touching disk
    size_t binLen = 0;
    void* binPtr = mz_zip_reader_extract_to_heap(&zip, static_cast<mz_uint>(binIdx), &binLen, 0);
    if (!binPtr) {
      mz_zip_reader_end(&zip);
      res.message = "Failed to extract clara-aios from ZIP";
      return res;
    }
    std::string elfErr;
    bool elfOk = validateArmStaticElf(static_cast<const uint8_t*>(binPtr), binLen, elfErr, minElfBytes);
    if (!elfOk) {
      mz_free(binPtr);
      mz_zip_reader_end(&zip);
      res.message = elfErr;
      return res;
    }

    // Pre-extract & validate clara.sh (must be LF-only) before writing anything
    void* shPtr = nullptr;
    size_t shLen = 0;
    if (claraShIdx >= 0) {
      shPtr = mz_zip_reader_extract_to_heap(&zip, static_cast<mz_uint>(claraShIdx), &shLen, 0);
      if (!shPtr) {
        mz_free(binPtr);
        mz_zip_reader_end(&zip);
        res.message = "Failed to extract clara.sh from ZIP";
        return res;
      }
      if (std::memchr(shPtr, '\r', shLen) != nullptr) {
        mz_free(shPtr);
        mz_free(binPtr);
        mz_zip_reader_end(&zip);
        res.message = "clara.sh contains CR bytes (must be LF-only)";
        return res;
      }
    }

    // Write binary atomically with backup
    bool binWritten = atomicReplaceWithBackup(fs::path(appDir) / "clara-aios",
                                              static_cast<const uint8_t*>(binPtr), binLen, true, true);
    mz_free(binPtr);
    if (!binWritten) {
      if (shPtr) mz_free(shPtr);
      mz_zip_reader_end(&zip);
      res.message = "Failed to replace clara-aios binary";
      return res;
    }
    res.filesUpdated = 1;

    if (shPtr) {
      if (atomicReplaceWithBackup(fs::path(appDir) / "clara.sh",
                                  static_cast<const uint8_t*>(shPtr), shLen, true, true)) {
        ++res.filesUpdated;
      }
      mz_free(shPtr);
    }

    if (!fontEntries.empty()) {
      fs::path fDir = fs::path(appDir) / "fonts";
      fs::create_directories(fDir, ec);
      for (const auto& [fIdx, fn] : fontEntries) {
        size_t fLen = 0;
        void* fPtr = mz_zip_reader_extract_to_heap(&zip, static_cast<mz_uint>(fIdx), &fLen, 0);
        if (fPtr) {
          if (atomicReplaceWithBackup(fDir / fn, static_cast<const uint8_t*>(fPtr), fLen, false, false)) {
            ++res.filesUpdated;
          }
          mz_free(fPtr);
        }
      }
    }

    mz_zip_reader_end(&zip);
    res.ok = true;
    res.message = "Updated " + std::to_string(res.filesUpdated) + " file(s) from OTA ZIP";
    return res;
  }

  res.message = "Unsupported OTA payload (expected ARM32 static ELF or ZIP)";
  return res;
}

}  // namespace clara
