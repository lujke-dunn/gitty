#include "core/date.h"
#include <array>
#include <cctype>
#include <cstdio>
#include <ctime>
#include <regex>
#include <vector>

namespace {
  constexpr std::array<const char*, 7> kWeekdays = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
  constexpr std::array<const char*, 12> kMonths = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                                   "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};

  std::tm brokenDown(std::int64_t timestamp, int offsetMinutes) {
    time_t shifted = static_cast<time_t>(timestamp + static_cast<std::int64_t>(offsetMinutes) * 60);
    std::tm parts{};
    gmtime_r(&shifted, &parts);
    return parts;
  }

  int localOffsetMinutes(std::int64_t timestamp) {
    time_t value = static_cast<time_t>(timestamp);
    std::tm parts{};
    localtime_r(&value, &parts);
    return static_cast<int>(parts.tm_gmtoff / 60);
  }

  std::string formatOffset(int offsetMinutes, bool withColon) {
    char sign = offsetMinutes < 0 ? '-' : '+';
    int absolute = offsetMinutes < 0 ? -offsetMinutes : offsetMinutes;
    char buffer[16];
    if (withColon) {
      std::snprintf(buffer, sizeof(buffer), "%c%02d:%02d", sign, absolute / 60, absolute % 60);
    } else {
      std::snprintf(buffer, sizeof(buffer), "%c%02d%02d", sign, absolute / 60, absolute % 60);
    }
    return buffer;
  }

  std::string plural(std::int64_t count, const std::string& unit) {
    return std::to_string(count) + " " + unit + (count == 1 ? "" : "s");
  }

  std::string lowercase(std::string text) {
    for (auto& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
  }

  std::int64_t civilToUtc(int year, int month, int day, int hour, int minute, int second) {
    std::tm parts{};
    parts.tm_year = year - 1900;
    parts.tm_mon = month - 1;
    parts.tm_mday = day;
    parts.tm_hour = hour;
    parts.tm_min = minute;
    parts.tm_sec = second;
    return static_cast<std::int64_t>(timegm(&parts));
  }

  std::int64_t civilToLocal(int year, int month, int day, int hour, int minute, int second) {
    std::tm parts{};
    parts.tm_year = year - 1900;
    parts.tm_mon = month - 1;
    parts.tm_mday = day;
    parts.tm_hour = hour;
    parts.tm_min = minute;
    parts.tm_sec = second;
    parts.tm_isdst = -1;
    return static_cast<std::int64_t>(mktime(&parts));
  }

  std::optional<int> parseZone(const std::string& zone) {
    if (zone.empty()) return std::nullopt;
    if (zone == "Z" || zone == "z" || lowercase(zone) == "utc" || lowercase(zone) == "gmt") return 0;
    std::smatch match;
    static const std::regex pattern(R"(^([+-])(\d{2}):?(\d{2})?$)");
    if (!std::regex_match(zone, match, pattern)) return std::nullopt;
    int minutes = std::stoi(match[2]) * 60 + (match[3].matched ? std::stoi(match[3]) : 0);
    return match[1] == "-" ? -minutes : minutes;
  }

  std::int64_t resolveCivil(int year, int month, int day, int hour, int minute, int second,
                            const std::optional<int>& zone) {
    if (zone) {
      return civilToUtc(year, month, day, hour, minute, second) - static_cast<std::int64_t>(*zone) * 60;
    }
    return civilToLocal(year, month, day, hour, minute, second);
  }

  std::optional<int> monthIndex(const std::string& name) {
    std::string lowered = lowercase(name.substr(0, 3));
    for (size_t i = 0; i < kMonths.size(); ++i) {
      if (lowercase(kMonths[i]) == lowered) return static_cast<int>(i) + 1;
    }
    return std::nullopt;
  }

  std::int64_t dateWithCurrentTime(int year, int month, int day, std::int64_t now) {
    time_t current = static_cast<time_t>(now);
    std::tm local{};
    localtime_r(&current, &local);
    return civilToLocal(year, month, day, local.tm_hour, local.tm_min, local.tm_sec);
  }

  std::optional<std::int64_t> parseRelative(const std::string& text, std::int64_t now) {
    std::string lowered = lowercase(text);
    if (lowered == "now") return now;
    if (lowered == "yesterday") return now - 86400;
    std::smatch match;
    static const std::regex pattern(R"(^(\d+)[ .]*(second|sec|minute|min|hour|day|week|month|year)s?[ .]*(ago)?$)");
    if (!std::regex_match(lowered, match, pattern)) return std::nullopt;
    std::int64_t count = std::stoll(match[1]);
    std::string unit = match[2];
    std::int64_t seconds = 0;
    if (unit == "second" || unit == "sec") seconds = 1;
    else if (unit == "minute" || unit == "min") seconds = 60;
    else if (unit == "hour") seconds = 3600;
    else if (unit == "day") seconds = 86400;
    else if (unit == "week") seconds = 7 * 86400;
    else if (unit == "month") seconds = 30 * 86400;
    else seconds = 365 * 86400;
    return now - count * seconds;
  }
}

DateError::DateError(const std::string& message) : std::runtime_error(message) {}

DateMode DateMode::parse(const std::string& text) {
  DateMode mode;
  std::string name = text;
  if (name.rfind("format:", 0) == 0 || name.rfind("format-local:", 0) == 0) {
    mode.style = DateStyle::Format;
    mode.local = name.rfind("format-local:", 0) == 0;
    mode.strftimeFormat = name.substr(name.find(':') + 1);
    return mode;
  }
  const std::string localSuffix = "-local";
  if (name.size() > localSuffix.size() && name.compare(name.size() - localSuffix.size(), localSuffix.size(), localSuffix) == 0) {
    mode.local = true;
    name = name.substr(0, name.size() - localSuffix.size());
  }
  if (name == "default") mode.style = DateStyle::Default;
  else if (name == "local") { mode.style = DateStyle::Default; mode.local = true; }
  else if (name == "iso" || name == "iso8601") mode.style = DateStyle::Iso;
  else if (name == "iso-strict" || name == "iso8601-strict") mode.style = DateStyle::IsoStrict;
  else if (name == "rfc" || name == "rfc2822") mode.style = DateStyle::Rfc2822;
  else if (name == "short") mode.style = DateStyle::Short;
  else if (name == "unix") mode.style = DateStyle::Unix;
  else if (name == "raw") mode.style = DateStyle::Raw;
  else if (name == "relative") mode.style = DateStyle::Relative;
  else throw DateError("unknown date format " + text);
  return mode;
}

int timezoneOffsetMinutes(const std::string& timezone) {
  if (timezone.size() != 5 || (timezone[0] != '+' && timezone[0] != '-')) {
    return 0;
  }
  for (size_t i = 1; i < timezone.size(); ++i) {
    if (!std::isdigit(static_cast<unsigned char>(timezone[i]))) return 0;
  }
  int minutes = std::stoi(timezone.substr(1, 2)) * 60 + std::stoi(timezone.substr(3, 2));
  return timezone[0] == '-' ? -minutes : minutes;
}

std::int64_t currentTime() {
  return static_cast<std::int64_t>(std::time(nullptr));
}

std::string formatRelativeDate(std::int64_t timestamp, std::int64_t now) {
  if (now < timestamp) return "in the future";
  std::int64_t diff = now - timestamp;
  if (diff < 90) return plural(diff, "second") + " ago";
  diff = (diff + 30) / 60;
  if (diff < 90) return plural(diff, "minute") + " ago";
  diff = (diff + 30) / 60;
  if (diff < 36) return plural(diff, "hour") + " ago";
  diff = (diff + 12) / 24;
  if (diff < 14) return plural(diff, "day") + " ago";
  if (diff < 70) return plural((diff + 3) / 7, "week") + " ago";
  if (diff < 365) return plural((diff + 15) / 30, "month") + " ago";
  if (diff < 1825) {
    std::int64_t totalMonths = (diff * 12 * 2 + 365) / (365 * 2);
    std::int64_t years = totalMonths / 12;
    std::int64_t months = totalMonths % 12;
    if (months) return plural(years, "year") + ", " + plural(months, "month") + " ago";
    return plural(years, "year") + " ago";
  }
  return plural((diff + 183) / 365, "year") + " ago";
}

std::string formatDate(std::int64_t timestamp, const std::string& timezone, const DateMode& mode) {
  return formatDate(timestamp, timezone, mode, currentTime());
}

std::string formatDate(std::int64_t timestamp, const std::string& timezone, const DateMode& mode, std::int64_t now) {
  if (mode.style == DateStyle::Unix) return std::to_string(timestamp);
  if (mode.style == DateStyle::Raw) return std::to_string(timestamp) + " " + timezone;
  if (mode.style == DateStyle::Relative) return formatRelativeDate(timestamp, now);

  int offset = mode.local ? localOffsetMinutes(timestamp) : timezoneOffsetMinutes(timezone);
  std::tm parts = brokenDown(timestamp, offset);
  char buffer[256];

  switch (mode.style) {
    case DateStyle::Iso:
      std::snprintf(buffer, sizeof(buffer), "%04d-%02d-%02d %02d:%02d:%02d %s", parts.tm_year + 1900, parts.tm_mon + 1,
                    parts.tm_mday, parts.tm_hour, parts.tm_min, parts.tm_sec, formatOffset(offset, false).c_str());
      return buffer;
    case DateStyle::IsoStrict:
      std::snprintf(buffer, sizeof(buffer), "%04d-%02d-%02dT%02d:%02d:%02d%s", parts.tm_year + 1900, parts.tm_mon + 1,
                    parts.tm_mday, parts.tm_hour, parts.tm_min, parts.tm_sec,
                    offset == 0 ? "Z" : formatOffset(offset, true).c_str());
      return buffer;
    case DateStyle::Rfc2822:
      std::snprintf(buffer, sizeof(buffer), "%s, %d %s %d %02d:%02d:%02d %s", kWeekdays[parts.tm_wday],
                    parts.tm_mday, kMonths[parts.tm_mon], parts.tm_year + 1900, parts.tm_hour, parts.tm_min,
                    parts.tm_sec, formatOffset(offset, false).c_str());
      return buffer;
    case DateStyle::Short:
      std::snprintf(buffer, sizeof(buffer), "%04d-%02d-%02d", parts.tm_year + 1900, parts.tm_mon + 1, parts.tm_mday);
      return buffer;
    case DateStyle::Format: {
      if (mode.strftimeFormat.empty()) return "";
      parts.tm_gmtoff = static_cast<long>(offset) * 60;
      size_t written = std::strftime(buffer, sizeof(buffer), mode.strftimeFormat.c_str(), &parts);
      return std::string(buffer, written);
    }
    default:
      break;
  }

  std::snprintf(buffer, sizeof(buffer), "%s %s %d %02d:%02d:%02d %d", kWeekdays[parts.tm_wday], kMonths[parts.tm_mon],
                parts.tm_mday, parts.tm_hour, parts.tm_min, parts.tm_sec, parts.tm_year + 1900);
  std::string result = buffer;
  if (!mode.local) result += " " + formatOffset(offset, false);
  return result;
}

std::optional<std::int64_t> parseApproxidate(const std::string& input, std::int64_t now) {
  std::string text = input;
  while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.pop_back();
  while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) text.erase(text.begin());
  if (text.empty()) return std::nullopt;

  std::smatch match;
  static const std::regex unixPattern(R"(^@?(\d{9,})$)");
  if (std::regex_match(text, match, unixPattern)) return std::stoll(match[1]);

  static const std::regex isoPattern(
      R"(^(\d{4})-(\d{1,2})-(\d{1,2})(?:[T ](\d{1,2}):(\d{2})(?::(\d{2}))?(?:\.\d+)?)? *(Z|z|[+-]\d{2}:?\d{2}|UTC|GMT)?$)");
  if (std::regex_match(text, match, isoPattern)) {
    int year = std::stoi(match[1]);
    int month = std::stoi(match[2]);
    int day = std::stoi(match[3]);
    if (!match[4].matched) return dateWithCurrentTime(year, month, day, now);
    int hour = std::stoi(match[4]);
    int minute = std::stoi(match[5]);
    int second = match[6].matched ? std::stoi(match[6]) : 0;
    return resolveCivil(year, month, day, hour, minute, second, parseZone(match[7].matched ? match[7].str() : ""));
  }

  static const std::regex rfcPattern(
      R"(^(?:[A-Za-z]{3},? +)?(\d{1,2}) +([A-Za-z]{3}) +(\d{4}) +(\d{1,2}):(\d{2})(?::(\d{2}))? *([+-]\d{4}|Z|UTC|GMT)?$)");
  if (std::regex_match(text, match, rfcPattern)) {
    auto month = monthIndex(match[2]);
    if (month) {
      int second = match[6].matched ? std::stoi(match[6]) : 0;
      return resolveCivil(std::stoi(match[3]), *month, std::stoi(match[1]), std::stoi(match[4]), std::stoi(match[5]),
                          second, parseZone(match[7].matched ? match[7].str() : ""));
    }
  }

  static const std::regex defaultPattern(
      R"(^(?:[A-Za-z]{3} +)?([A-Za-z]{3}) +(\d{1,2}) +(\d{1,2}):(\d{2}):(\d{2}) +(\d{4})(?: +([+-]\d{4}))?$)");
  if (std::regex_match(text, match, defaultPattern)) {
    auto month = monthIndex(match[1]);
    if (month) {
      return resolveCivil(std::stoi(match[6]), *month, std::stoi(match[2]), std::stoi(match[3]), std::stoi(match[4]),
                          std::stoi(match[5]), parseZone(match[7].matched ? match[7].str() : ""));
    }
  }

  static const std::regex monthDayYear(R"(^([A-Za-z]{3})[a-z]* +(\d{1,2}),? +(\d{4})$)");
  if (std::regex_match(text, match, monthDayYear)) {
    auto month = monthIndex(match[1]);
    if (month) return dateWithCurrentTime(std::stoi(match[3]), *month, std::stoi(match[2]), now);
  }

  return parseRelative(text, now);
}
