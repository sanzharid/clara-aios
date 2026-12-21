#pragma once

// Wi-Fi signal strength helpers shared by the Kobo and Kindle platforms.
// Pure functions so the host test build can check them without hardware.

#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <string>

namespace clara {

struct WifiSignalSample {
  bool valid = false;
  int linkQuality = -1;  // /proc/net/wireless "link" column (usually out of 70)
  int levelDbm = 0;      // signal level in dBm (negative), 0 if unknown
};

// Parses the /proc/net/wireless table for one interface. Example line:
//   " wlan0: 0000   54.  -56.  -256        0      0      0      0      0        0"
// Some drivers report the level as an unsigned byte (e.g. 200 meaning -56 dBm).
inline WifiSignalSample parseProcNetWireless(const std::string& content, const std::string& iface) {
  WifiSignalSample out;
  std::istringstream iss(content);
  std::string line;
  while (std::getline(iss, line)) {
    size_t colon = line.find(':');
    if (colon == std::string::npos) continue;
    size_t start = line.find_first_not_of(" \t");
    if (start == std::string::npos || start >= colon) continue;
    std::string name = line.substr(start, colon - start);
    if (!iface.empty() && name != iface) continue;

    std::istringstream fields(line.substr(colon + 1));
    std::string status, link, level;
    if (!(fields >> status >> link >> level)) continue;
    char* end = nullptr;
    double q = std::strtod(link.c_str(), &end);
    if (end == link.c_str()) continue;
    double lv = std::strtod(level.c_str(), &end);
    bool haveLevel = (end != level.c_str());

    out.valid = true;
    out.linkQuality = static_cast<int>(q);
    if (haveLevel) {
      int l = static_cast<int>(lv);
      if (l > 0 && l <= 255 && l > 63) l -= 256;  // unsigned dBm encoding
      if (l < 0 && l > -120) out.levelDbm = l;
    }
    return out;
  }
  return out;
}

// Parses `wpa_cli signal_poll` output ("RSSI=-56" line). Returns 0 if absent.
inline int parseWpaSignalPollRssi(const std::string& content) {
  std::istringstream iss(content);
  std::string line;
  while (std::getline(iss, line)) {
    if (line.rfind("RSSI=", 0) == 0) {
      int v = std::atoi(line.c_str() + 5);
      if (v < 0 && v > -120) return v;
    }
  }
  return 0;
}

// 0..4 bars from a dBm reading.
inline int wifiBarsFromDbm(int dbm) {
  if (dbm >= -55) return 4;
  if (dbm >= -65) return 3;
  if (dbm >= -75) return 2;
  if (dbm >= -85) return 1;
  return 0;
}

// 0..4 bars from a link-quality value out of `maxQuality` (70 on most drivers).
inline int wifiBarsFromQuality(int quality, int maxQuality = 70) {
  if (quality <= 0 || maxQuality <= 0) return 0;
  int pct = quality * 100 / maxQuality;
  if (pct >= 75) return 4;
  if (pct >= 50) return 3;
  if (pct >= 30) return 2;
  return 1;
}

inline std::string readProcNetWireless() {
  std::string out;
  FILE* f = std::fopen("/proc/net/wireless", "r");
  if (!f) return out;
  char buf[1024];
  size_t n = 0;
  while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) out.append(buf, n);
  std::fclose(f);
  return out;
}

// Best bar estimate from a sample; -1 if nothing usable.
inline int wifiBarsFromSample(const WifiSignalSample& s) {
  if (!s.valid) return -1;
  if (s.levelDbm < 0) return wifiBarsFromDbm(s.levelDbm);
  if (s.linkQuality > 0) return wifiBarsFromQuality(s.linkQuality);
  return -1;
}

}  // namespace clara
