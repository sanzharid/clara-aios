#include "net/Sntp.h"

#include <cstring>
#include <random>

#if !defined(_WIN32)
#include <netdb.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#endif

namespace clara {

bool parseSntpReply(const uint8_t* pkt, size_t len, const uint8_t nonce[8], int64_t& epochOut) {
  if (len < 48) return false;
  const int leap = pkt[0] >> 6;
  const int mode = pkt[0] & 7;
  const int stratum = pkt[1];
  if (leap == 3 || mode != 4 || stratum < 1 || stratum > 15) return false;
  if (std::memcmp(pkt + 24, nonce, 8) != 0) return false;
  int64_t secs = (static_cast<int64_t>(pkt[40]) << 24) | (pkt[41] << 16) | (pkt[42] << 8) | pkt[43];
  if (secs == 0) return false;
  if (secs < 0x80000000LL) secs += 0x100000000LL;  // NTP seconds wrap around in 2036
  if (pkt[44] >= 0x80) ++secs;                     // round to the nearest second
  epochOut = secs - 2208988800LL;                  // 1900 -> 1970
  return true;
}

bool querySntp(const std::string& host, const std::string& port, int timeoutSec, int64_t& epochOut) {
#if defined(_WIN32)
  (void)host; (void)port; (void)timeoutSec; (void)epochOut;
  return false;
#else
  struct addrinfo hints {};
  hints.ai_family = AF_INET;
  hints.ai_socktype = SOCK_DGRAM;
  struct addrinfo* res = nullptr;
  if (::getaddrinfo(host.c_str(), port.c_str(), &hints, &res) != 0 || !res) return false;
  bool ok = false;
  const int fd = ::socket(res->ai_family, res->ai_socktype | SOCK_CLOEXEC, res->ai_protocol);
  if (fd >= 0) {
    struct timeval tv {};
    tv.tv_sec = timeoutSec;
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    uint8_t pkt[48] = {};
    pkt[0] = 0x23;  // version 4, client
    std::random_device rd;
    for (int i = 40; i < 48; ++i) pkt[i] = static_cast<uint8_t>(rd());
    uint8_t reply[128];
    // connect() makes the kernel drop packets from any other address.
    if (::connect(fd, res->ai_addr, res->ai_addrlen) == 0 &&
        ::send(fd, pkt, sizeof(pkt), 0) == static_cast<ssize_t>(sizeof(pkt))) {
      const ssize_t n = ::recv(fd, reply, sizeof(reply), 0);
      ok = n > 0 && parseSntpReply(reply, static_cast<size_t>(n), pkt + 40, epochOut);
    }
    ::close(fd);
  }
  ::freeaddrinfo(res);
  return ok;
#endif
}

bool fetchInternetTime(int64_t& epochOut) {
  for (const char* host : {"pool.ntp.org", "time.google.com", "time.cloudflare.com"}) {
    if (querySntp(host, "123", 3, epochOut)) return true;
  }
  return false;
}

}  // namespace clara
