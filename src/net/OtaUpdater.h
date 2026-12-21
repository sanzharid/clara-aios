#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

// Single source of truth for the app version. release.py reads this line, refuses to
// publish a release whose tag does not match it, and checks that the built binary
// carries kClaraVersionMarker, so a device never installs a build that still reports
// an older version (which would make it offer the same update again forever).
#ifndef CLARA_VERSION_STR
#define CLARA_VERSION_STR "4.4"
#endif

namespace clara {

inline constexpr const char* kClaraVersion = CLARA_VERSION_STR;
inline constexpr const char* kClaraVersionMarker = "CLARA_AIOS_VERSION=" CLARA_VERSION_STR;
inline constexpr const char* kClaraUserAgent = "ClaraAIOS/" CLARA_VERSION_STR;
inline constexpr const char* kGithubReleasesApiUrl =
    "https://api.github.com/repos/sanzharid/clara-aios/releases?per_page=15";
#ifdef CLARA_KINDLE
inline constexpr const char* kOtaChannelSuffix = "-kindle-pw3";
inline constexpr const char* kOtaChannelLabel = "kindle-pw3";
inline constexpr const char* kOtaPreferredZip = "clara-ota-kindle.zip";
inline constexpr const char* kOtaPreferredBin = "clara-aios-kindle";
inline constexpr const char* kOtaShaFile = "SHA256SUMS-kindle-pw3.txt";
#else
inline constexpr const char* kOtaChannelSuffix = "-clara-2e";
inline constexpr const char* kOtaChannelLabel = "clara-2e";
inline constexpr const char* kOtaPreferredZip = "clara-ota.zip";
inline constexpr const char* kOtaPreferredBin = "clara-aios";
inline constexpr const char* kOtaShaFile = "SHA256SUMS-clara-2e.txt";
#endif

struct GithubReleaseInfo {
  bool found = false;
  std::string tag;
  std::string version;
  std::string title;
  std::string assetName;
  std::string downloadUrl;
  std::string sha256Url;
  size_t assetSize = 0;
  std::string error;
};

struct OtaResult {
  bool ok = false;
  std::string sha256;
  int filesUpdated = 0;
  std::string message;
};

// Computes lowercase hex SHA-256 digest of arbitrary byte buffer.
std::string sha256Hex(const uint8_t* data, size_t len);

// Compares dotted numeric versions (strips leading 'v'/'V' and stops at first '-').
// Returns -1 if a < b, 0 if equal, 1 if a > b.
int compareVersions(const std::string& a, const std::string& b);

// Parses GitHub Releases API JSON array and selects the highest stable release matching channelSuffix.
GithubReleaseInfo parseGithubReleasesJson(const std::string& jsonBody,
                                          const std::string& channelSuffix,
                                          const std::string& preferredZipName,
                                          const std::string& preferredBinName,
                                          const std::string& shaFileName);

// Extracts lowercase 64-char SHA-256 hex digest for assetName from a SHA256SUMS text file.
std::string extractSha256ForAsset(const std::string& shaText, const std::string& assetName);

// Validates that buffer is a static 32-bit little-endian ARM ELF executable (no PT_INTERP).
bool validateArmStaticElf(const uint8_t* data, size_t len, std::string& errOut,
                          size_t minSize = 131072);

// Validates and atomically installs either a raw ELF32 ARM static binary or a clara-ota.zip
// bundle (containing clara-aios, optional fonts/*.ttf, and optional LF-only clara.sh).
OtaResult applyOtaPayload(const std::string& appDir, const uint8_t* data, size_t len,
                          const std::string& expectedSha256Hex = "",
                          size_t minElfBytes = 131072);

}  // namespace clara
