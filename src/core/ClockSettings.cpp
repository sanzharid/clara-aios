#include "core/ClockSettings.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <ctime>

namespace clara {

namespace {

struct tm localTime(int64_t epoch) {
  const std::time_t t = static_cast<std::time_t>(epoch);
  struct tm lt {};
#if defined(_WIN32)
  localtime_s(&lt, &t);
#else
  localtime_r(&t, &lt);
#endif
  return lt;
}

int daysInMonth(int year, int month0) {
  static const int kDays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
  return kDays[month0] + ((month0 == 1 && leap) ? 1 : 0);
}

std::string offsetLabel(int minutes) {
  if (minutes == 0) return "UTC";
  const int a = std::abs(minutes);
  char buf[32];
  if (a % 60 == 0) std::snprintf(buf, sizeof(buf), "UTC%c%d", minutes < 0 ? '-' : '+', a / 60);
  else std::snprintf(buf, sizeof(buf), "UTC%c%d:%02d", minutes < 0 ? '-' : '+', a / 60, a % 60);
  return buf;
}

}  // namespace

const std::vector<TimeZoneOption>& timeZoneOptions() {
  // Rules from tzdata 2026e (the footer of each zoneinfo file).
  static const std::vector<TimeZoneOption> kZones = {
      {"Pacific/Honolulu", "Honolulu", "HST10"},
      {"America/Anchorage", "Anchorage", "AKST9AKDT,M3.2.0,M11.1.0"},
      {"America/Los_Angeles", "Los Angeles, Seattle", "PST8PDT,M3.2.0,M11.1.0"},
      {"America/Phoenix", "Phoenix", "MST7"},
      {"America/Vancouver", "Vancouver", "MST7"},
      {"America/Denver", "Denver", "MST7MDT,M3.2.0,M11.1.0"},
      {"America/Edmonton", "Calgary, Edmonton", "CST6"},
      {"America/Chicago", "Chicago, Dallas", "CST6CDT,M3.2.0,M11.1.0"},
      {"America/Mexico_City", "Mexico City", "CST6"},
      {"America/New_York", "New York, Toronto", "EST5EDT,M3.2.0,M11.1.0"},
      {"America/Bogota", "Bogotá, Lima", "<-05>5"},
      {"America/Halifax", "Halifax", "AST4ADT,M3.2.0,M11.1.0"},
      {"America/Santiago", "Santiago", "<-04>4<-03>,M9.1.6/24,M4.1.6/24"},
      {"America/St_Johns", "St. John's", "NST3:30NDT,M3.2.0,M11.1.0"},
      {"America/Sao_Paulo", "São Paulo, Rio", "<-03>3"},
      {"America/Argentina/Buenos_Aires", "Buenos Aires", "<-03>3"},
      {"Atlantic/Azores", "Azores", "<-01>1<+00>,M3.5.0/0,M10.5.0/1"},
      {"UTC", "UTC", "UTC0"},
      {"Europe/London", "London, Dublin, Lisbon", "GMT0BST,M3.5.0/1,M10.5.0"},
      {"Africa/Lagos", "Lagos, Algiers", "WAT-1"},
      {"Europe/Amsterdam", "Amsterdam, Brussels", "CET-1CEST,M3.5.0,M10.5.0/3"},
      {"Europe/Berlin", "Berlin, Vienna", "CET-1CEST,M3.5.0,M10.5.0/3"},
      {"Europe/Paris", "Paris, Madrid", "CET-1CEST,M3.5.0,M10.5.0/3"},
      {"Europe/Rome", "Rome, Warsaw", "CET-1CEST,M3.5.0,M10.5.0/3"},
      {"Europe/Athens", "Athens, Helsinki", "EET-2EEST,M3.5.0/3,M10.5.0/4"},
      {"Europe/Kyiv", "Kyiv, Bucharest", "EET-2EEST,M3.5.0/3,M10.5.0/4"},
      {"Africa/Cairo", "Cairo", "EET-2EEST,M4.5.5/0,M10.5.4/24"},
      {"Asia/Jerusalem", "Jerusalem", "IST-2IDT,M3.4.4/26,M10.5.0"},
      {"Africa/Johannesburg", "Johannesburg", "SAST-2"},
      {"Europe/Istanbul", "Istanbul", "<+03>-3"},
      {"Europe/Moscow", "Moscow", "MSK-3"},
      {"Africa/Nairobi", "Nairobi, Riyadh", "EAT-3"},
      {"Asia/Tehran", "Tehran", "<+0330>-3:30"},
      {"Asia/Dubai", "Dubai, Baku", "<+04>-4"},
      {"Asia/Kabul", "Kabul", "<+0430>-4:30"},
      {"Asia/Almaty", "Almaty, Tashkent", "<+05>-5"},
      {"Asia/Karachi", "Karachi", "PKT-5"},
      {"Asia/Kolkata", "Mumbai, Delhi", "IST-5:30"},
      {"Asia/Kathmandu", "Kathmandu", "<+0545>-5:45"},
      {"Asia/Dhaka", "Dhaka, Bishkek", "<+06>-6"},
      {"Asia/Yangon", "Yangon", "<+0630>-6:30"},
      {"Asia/Bangkok", "Bangkok, Jakarta", "<+07>-7"},
      {"Asia/Shanghai", "Beijing, Shanghai", "CST-8"},
      {"Asia/Singapore", "Singapore, Manila", "<+08>-8"},
      {"Australia/Perth", "Perth", "AWST-8"},
      {"Asia/Tokyo", "Tokyo, Seoul", "JST-9"},
      {"Australia/Adelaide", "Adelaide", "ACST-9:30ACDT,M10.1.0,M4.1.0/3"},
      {"Australia/Darwin", "Darwin", "ACST-9:30"},
      {"Australia/Brisbane", "Brisbane", "AEST-10"},
      {"Australia/Sydney", "Sydney, Melbourne", "AEST-10AEDT,M10.1.0,M4.1.0/3"},
      {"Pacific/Auckland", "Auckland", "NZST-12NZDT,M9.5.0,M4.1.0/3"},
  };
  return kZones;
}

const TimeZoneOption* findTimeZone(const std::string& id) {
  for (const auto& tz : timeZoneOptions()) {
    if (id == tz.id) return &tz;
  }
  return nullptr;
}

void applyTimeZone(const std::string& id) {
#if defined(_WIN32)
  (void)id;  // The PC emulator always uses the Windows time zone.
#else
  static const char* const kDeviceTz = std::getenv("TZ");
  static const bool kHadDeviceTz = kDeviceTz != nullptr;
  static const std::string kDeviceTzValue = kHadDeviceTz ? kDeviceTz : "";
  if (const TimeZoneOption* tz = findTimeZone(id)) ::setenv("TZ", tz->posix, 1);
  else if (kHadDeviceTz) ::setenv("TZ", kDeviceTzValue.c_str(), 1);
  else ::unsetenv("TZ");
  ::tzset();
#endif
}

std::string standardOffsetLabel(const TimeZoneOption& tz) {
  const char* p = tz.posix;
  if (*p == '<') {
    while (*p && *p != '>') ++p;
    if (*p) ++p;
  } else {
    while ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z')) ++p;
  }
  // POSIX offsets count west of UTC as positive.
  const int sign = (*p == '-') ? 1 : -1;
  if (*p == '-' || *p == '+') ++p;
  int h = 0;
  int m = 0;
  std::sscanf(p, "%d:%d", &h, &m);
  return offsetLabel(sign * (h * 60 + m));
}

std::string currentOffsetLabel(int64_t epoch) {
#if defined(_WIN32)
  (void)epoch;
  return "";
#else
  return offsetLabel(static_cast<int>(localTime(epoch).tm_gmtoff / 60));
#endif
}

std::string formatClockTime(int64_t epoch) {
  const struct tm lt = localTime(epoch);
  char buf[32];
  std::strftime(buf, sizeof(buf), "%I:%M %p", &lt);
  return buf[0] == '0' ? buf + 1 : buf;
}

std::string formatClockDate(int64_t epoch) {
  const struct tm lt = localTime(epoch);
  char buf[48];
  std::strftime(buf, sizeof(buf), "%a, %b %d %Y", &lt);
  return buf;
}

int64_t stepClockField(int64_t epoch, ClockField field, int delta) {
  if (field == ClockField::Hour) return epoch + delta * 3600;
  struct tm lt = localTime(epoch);
  // Start the chosen minute at :00 so it can be matched to another clock.
  if (field == ClockField::Minute) return epoch - lt.tm_sec + delta * 60;

  int year = lt.tm_year + 1900;
  if (field == ClockField::Year) {
    year = std::clamp(year + delta, 2024, 2037);
  } else if (field == ClockField::Month) {
    lt.tm_mon = (lt.tm_mon + delta + 12) % 12;
  } else {
    const int n = daysInMonth(year, lt.tm_mon);
    lt.tm_mday = (lt.tm_mday - 1 + delta + n) % n + 1;
  }
  lt.tm_year = year - 1900;
  lt.tm_mday = std::min(lt.tm_mday, daysInMonth(year, lt.tm_mon));
  lt.tm_isdst = -1;
  return static_cast<int64_t>(std::mktime(&lt));
}

}  // namespace clara
