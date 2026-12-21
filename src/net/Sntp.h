#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace clara {

// Reads the time out of an SNTP server reply. `nonce` is the 8-byte transmit
// timestamp we sent, which the server must echo back.
bool parseSntpReply(const uint8_t* pkt, size_t len, const uint8_t nonce[8], int64_t& epochOut);

// Asks one time server over UDP. Blocks for up to about timeoutSec plus DNS.
bool querySntp(const std::string& host, const std::string& port, int timeoutSec, int64_t& epochOut);

// Tries a few public time servers in turn.
bool fetchInternetTime(int64_t& epochOut);

}  // namespace clara
