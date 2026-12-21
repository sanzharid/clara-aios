#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace clara {

struct TimeZoneOption {
  const char* id;     // saved in config.json
  const char* label;  // shown in the menu
  const char* posix;  // POSIX TZ rule: the devices don't ship a usable zoneinfo database
};

// Ordered from west to east.
const std::vector<TimeZoneOption>& timeZoneOptions();
const TimeZoneOption* findTimeZone(const std::string& id);

// Makes localtime() use the given zone. An empty or unknown id goes back to
// whatever zone the device itself was using when the app started.
void applyTimeZone(const std::string& id);

// "UTC", "UTC+1", "UTC-3:30": the zone's standard (winter) offset.
std::string standardOffsetLabel(const TimeZoneOption& tz);
// Same format, but the offset in effect in the current zone at `epoch`.
std::string currentOffsetLabel(int64_t epoch);

std::string formatClockTime(int64_t epoch);  // "9:08 PM"
std::string formatClockDate(int64_t epoch);  // "Mon, Dec 21 2026"

enum class ClockField { Hour, Minute, Day, Month, Year };

// Moves one field of the local date/time by delta (+1/-1). Hours and minutes
// run on into the next day like a real clock; days wrap within the month.
int64_t stepClockField(int64_t epoch, ClockField field, int delta);

}  // namespace clara
