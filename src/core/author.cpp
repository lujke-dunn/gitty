#include "core/author.h"
#include "core/config.h"
#include "core/object_parser.h"
#include <array>
#include <cstdlib>
#include <cstring>
#include <netdb.h>
#include <pwd.h>
#include <regex>
#include <sstream>
#include <sys/socket.h>
#include <unistd.h>

namespace {
  constexpr std::array<const char*, 7> kWeekdays = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
  constexpr std::array<const char*, 12> kMonths = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                                   "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
  constexpr const char* kCrudCharacters = ".,:;<>\"\\'";

  struct CivilTime {
    int year;
    int month;
    int day;
    int hour;
    int minute;
    int second;
  };

  long long daysFromCivil(long long year, unsigned month, unsigned day) {
    year -= month <= 2;
    const long long era = (year >= 0 ? year : year - 399) / 400;
    const unsigned yearOfEra = static_cast<unsigned>(year - era * 400);
    const unsigned dayOfYear = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
    const unsigned dayOfEra = yearOfEra * 365 + yearOfEra / 4 - yearOfEra / 100 + dayOfYear;
    return era * 146097 + static_cast<long long>(dayOfEra) - 719468;
  }

  bool isValidCivil(const CivilTime& civil) {
    return civil.month >= 1 && civil.month <= 12 && civil.day >= 1 && civil.day <= 31 && civil.hour >= 0
        && civil.hour < 24 && civil.minute >= 0 && civil.minute < 60 && civil.second >= 0 && civil.second <= 60;
  }

  time_t civilToUtc(const CivilTime& civil) {
    long long days = daysFromCivil(civil.year, static_cast<unsigned>(civil.month), static_cast<unsigned>(civil.day));
    return static_cast<time_t>(days * 86400 + civil.hour * 3600 + civil.minute * 60 + civil.second);
  }

  std::optional<GitDate> resolveCivil(const CivilTime& civil, const std::string& zone) {
    if (!isValidCivil(civil)) {
      return std::nullopt;
    }
    if (zone.empty()) {
      std::tm local{};
      local.tm_year = civil.year - 1900;
      local.tm_mon = civil.month - 1;
      local.tm_mday = civil.day;
      local.tm_hour = civil.hour;
      local.tm_min = civil.minute;
      local.tm_sec = civil.second;
      local.tm_isdst = -1;
      time_t timestamp = std::mktime(&local);
      if (timestamp == static_cast<time_t>(-1)) {
        return std::nullopt;
      }
      return GitDate{timestamp, Author::localOffsetMinutes(timestamp)};
    }
    auto offset = Author::parseTimezone(zone);
    if (!offset) {
      return std::nullopt;
    }
    return GitDate{civilToUtc(civil) - static_cast<time_t>(*offset) * 60, *offset};
  }

  std::optional<int> monthIndex(const std::string& name) {
    for (size_t i = 0; i < kMonths.size(); i++) {
      if (strncasecmp(name.c_str(), kMonths[i], 3) == 0) {
        return static_cast<int>(i) + 1;
      }
    }
    return std::nullopt;
  }

  int toInt(const std::string& text) {
    return text.empty() ? 0 : std::stoi(text);
  }

  std::string trim(const std::string& text) {
    size_t start = text.find_first_not_of(" \t\r\n");
    if (start == std::string::npos) {
      return "";
    }
    size_t end = text.find_last_not_of(" \t\r\n");
    return text.substr(start, end - start + 1);
  }

  std::optional<std::string> environment(const std::string& name) {
    const char* value = std::getenv(name.c_str());
    if (!value) {
      return std::nullopt;
    }
    return std::string(value);
  }

  std::optional<std::string> configValue(const Config* config, const std::string& name) {
    if (!config) {
      return std::nullopt;
    }
    return config->get(name);
  }

  std::string detectName() {
    struct passwd* entry = getpwuid(getuid());
    if (!entry) {
      return "";
    }
    std::string gecos = entry->pw_gecos ? entry->pw_gecos : "";
    std::string fullName = gecos.substr(0, gecos.find(','));
    if (!fullName.empty()) {
      return fullName;
    }
    return entry->pw_name ? entry->pw_name : "";
  }

  std::string detectDomain(bool& bogus) {
    std::array<char, 256> buffer{};
    if (gethostname(buffer.data(), buffer.size() - 1) != 0) {
      bogus = true;
      return "(none)";
    }
    std::string host = buffer.data();
    if (host.find('.') != std::string::npos) {
      return host;
    }
    struct addrinfo hints{};
    struct addrinfo* result = nullptr;
    hints.ai_flags = AI_CANONNAME;
    if (getaddrinfo(host.c_str(), nullptr, &hints, &result) == 0 && result) {
      std::string canonical = result->ai_canonname ? result->ai_canonname : "";
      freeaddrinfo(result);
      if (canonical.find('.') != std::string::npos) {
        return canonical;
      }
    }
    bogus = true;
    return host + ".(none)";
  }

  std::string detectEmail(bool& bogus) {
    struct passwd* entry = getpwuid(getuid());
    std::string user = entry && entry->pw_name ? entry->pw_name : "";
    if (user.empty()) {
      bogus = true;
    }
    return user + "@" + detectDomain(bogus);
  }
}

Author::Author(const std::string& authorName, const std::string& authorEmail, time_t authorTimestamp, int timezoneOffsetMinutes)
  : name(authorName), email(authorEmail), timestamp(authorTimestamp), offsetMinutes(timezoneOffsetMinutes) {}

Author::Author(const std::string& authorName, const std::string& authorEmail, time_t authorTimestamp)
  : Author(authorName, authorEmail, authorTimestamp, localOffsetMinutes(authorTimestamp)) {}

Author::Author(const std::string& authorName, const std::string& authorEmail)
  : Author(authorName, authorEmail, std::time(nullptr)) {}

Author Author::fromSignatureLine(const std::string& signatureLine) {
  Signature signature = parseSignature(signatureLine);
  int offset = parseTimezone(signature.timezone).value_or(0);
  return Author(signature.name, signature.email, static_cast<time_t>(signature.timestamp), offset);
}

int Author::localOffsetMinutes(time_t timestamp) {
  std::tm local{};
  localtime_r(&timestamp, &local);
  return static_cast<int>(local.tm_gmtoff / 60);
}

std::string Author::formatTimezone(int offsetMinutes) {
  char sign = offsetMinutes < 0 ? '-' : '+';
  int magnitude = offsetMinutes < 0 ? -offsetMinutes : offsetMinutes;
  std::ostringstream oss;
  oss << sign;
  oss.width(2);
  oss.fill('0');
  oss << magnitude / 60;
  oss.width(2);
  oss << magnitude % 60;
  return oss.str();
}

std::optional<int> Author::parseTimezone(const std::string& text) {
  if (text == "Z" || text == "z" || text == "UTC" || text == "GMT") {
    return 0;
  }
  static const std::regex pattern(R"(^([+-])(\d{2})(?::?(\d{2}))?$)");
  std::smatch match;
  if (!std::regex_match(text, match, pattern)) {
    return std::nullopt;
  }
  int hours = toInt(match[2].str());
  int minutes = toInt(match[3].str());
  if (hours > 14 || minutes >= 60) {
    return std::nullopt;
  }
  int offset = hours * 60 + minutes;
  return match[1].str() == "-" ? -offset : offset;
}

std::optional<GitDate> Author::parseDate(const std::string& input) {
  std::string text = trim(input);
  std::smatch match;

  static const std::regex internal(R"(^@?(\d+)(?:\s+([+-]\d{4}))?$)");
  if (std::regex_match(text, match, internal)) {
    time_t timestamp = static_cast<time_t>(std::stoll(match[1].str()));
    if (!match[2].matched) {
      return GitDate{timestamp, localOffsetMinutes(timestamp)};
    }
    auto offset = parseTimezone(match[2].str());
    if (!offset) {
      return std::nullopt;
    }
    return GitDate{timestamp, *offset};
  }

  static const std::regex iso(
      R"(^(\d{4})-(\d{1,2})-(\d{1,2})(?:[T ]|\s+)(\d{1,2}):(\d{2})(?::(\d{2}))?(?:[.,]\d+)?\s*(Z|z|UTC|GMT|[+-]\d{2}(?::?\d{2})?)?$)");
  if (std::regex_match(text, match, iso)) {
    CivilTime civil{toInt(match[1].str()), toInt(match[2].str()), toInt(match[3].str()),
                    toInt(match[4].str()), toInt(match[5].str()), toInt(match[6].str())};
    return resolveCivil(civil, match[7].str());
  }

  static const std::regex rfc2822(
      R"(^(?:[A-Za-z]{3},?\s+)?(\d{1,2})\s+([A-Za-z]{3})[a-z]*\s+(\d{4})\s+(\d{1,2}):(\d{2})(?::(\d{2}))?\s*([+-]\d{4}|UTC|GMT|Z)?$)");
  if (std::regex_match(text, match, rfc2822)) {
    auto month = monthIndex(match[2].str());
    if (!month) {
      return std::nullopt;
    }
    CivilTime civil{toInt(match[3].str()), *month, toInt(match[1].str()),
                    toInt(match[4].str()), toInt(match[5].str()), toInt(match[6].str())};
    return resolveCivil(civil, match[7].str());
  }

  static const std::regex gitDefault(
      R"(^(?:[A-Za-z]{3}\s+)?([A-Za-z]{3})\s+(\d{1,2})\s+(\d{1,2}):(\d{2}):(\d{2})\s+(\d{4})\s*([+-]\d{4})?$)");
  if (std::regex_match(text, match, gitDefault)) {
    auto month = monthIndex(match[1].str());
    if (!month) {
      return std::nullopt;
    }
    CivilTime civil{toInt(match[6].str()), *month, toInt(match[2].str()),
                    toInt(match[3].str()), toInt(match[4].str()), toInt(match[5].str())};
    return resolveCivil(civil, match[7].str());
  }

  return std::nullopt;
}

std::string Author::stripCrud(const std::string& text) {
  auto isCrud = [](unsigned char c) { return c <= ' ' || std::strchr(kCrudCharacters, c) != nullptr; };
  size_t start = 0;
  while (start < text.size() && isCrud(static_cast<unsigned char>(text[start]))) {
    start++;
  }
  size_t end = text.size();
  while (end > start && isCrud(static_cast<unsigned char>(text[end - 1]))) {
    end--;
  }
  std::string result;
  for (size_t i = start; i < end; i++) {
    if (text[i] != '\n' && text[i] != '<' && text[i] != '>') {
      result += text[i];
    }
  }
  return result;
}

Author Author::withIdentity(const std::string& newName, const std::string& newEmail) const {
  return Author(newName, newEmail, timestamp, offsetMinutes);
}

Author Author::withDate(const GitDate& date) const {
  return Author(name, email, date.timestamp, date.offsetMinutes);
}

std::string Author::ident() const {
  return name + " <" + email + ">";
}

std::string Author::formatDate() const {
  time_t shifted = timestamp + static_cast<time_t>(offsetMinutes) * 60;
  std::tm utc{};
  gmtime_r(&shifted, &utc);
  char clock[16];
  std::snprintf(clock, sizeof(clock), "%02d:%02d:%02d", utc.tm_hour, utc.tm_min, utc.tm_sec);
  std::ostringstream oss;
  oss << kWeekdays[utc.tm_wday] << " " << kMonths[utc.tm_mon] << " " << utc.tm_mday << " " << clock << " "
      << utc.tm_year + 1900 << " " << formatTimezone(offsetMinutes);
  return oss.str();
}

std::string Author::toString() const {
  std::ostringstream oss;
  oss << ident() << " " << timestamp << " " << formatTimezone(offsetMinutes);
  return oss.str();
}

IdentityError::IdentityError(const std::string& message, const std::string& explanation)
  : std::runtime_error(message), explanation(explanation) {}

std::string identityUnknownExplanation(IdentityRole role) {
  std::string who = role == IdentityRole::Author ? "Author" : "Committer";
  return who + " identity unknown\n"
         "\n"
         "*** Please tell me who you are.\n"
         "\n"
         "Run\n"
         "\n"
         "  git config --global user.email \"you@example.com\"\n"
         "  git config --global user.name \"Your Name\"\n"
         "\n"
         "to set your account's default identity.\n"
         "Omit --global to set the identity only in this repository.\n";
}

Identity resolveIdentity(const Config* config, IdentityRole role) {
  std::string envPrefix = role == IdentityRole::Author ? "GIT_AUTHOR_" : "GIT_COMMITTER_";
  std::string configSection = role == IdentityRole::Author ? "author" : "committer";

  std::optional<std::string> name = environment(envPrefix + "NAME");
  if (!name) name = configValue(config, configSection + ".name");
  if (!name) name = configValue(config, "user.name");
  bool nameGiven = name.has_value();

  std::optional<std::string> email = environment(envPrefix + "EMAIL");
  if (!email) email = configValue(config, configSection + ".email");
  if (!email) email = configValue(config, "user.email");
  if (!email) email = environment("EMAIL");
  bool emailGiven = email.has_value();

  bool bogusEmail = false;
  std::string finalEmail = Author::stripCrud(emailGiven ? *email : detectEmail(bogusEmail));
  std::string finalName = Author::stripCrud(nameGiven ? *name : detectName());

  if (bogusEmail) {
    throw IdentityError("unable to auto-detect email address (got '" + finalEmail + "')",
                        identityUnknownExplanation(role));
  }
  if (finalName.empty()) {
    throw IdentityError("empty ident name (for <" + finalEmail + ">) not allowed",
                        nameGiven ? "" : identityUnknownExplanation(role));
  }

  GitDate date{std::time(nullptr), 0};
  date.offsetMinutes = Author::localOffsetMinutes(date.timestamp);
  if (auto rawDate = environment(envPrefix + "DATE")) {
    auto parsed = Author::parseDate(*rawDate);
    if (!parsed) {
      throw IdentityError("invalid date format: " + *rawDate);
    }
    date = *parsed;
  }

  return Identity{Author(finalName, finalEmail, date.timestamp, date.offsetMinutes), nameGiven && emailGiven};
}
