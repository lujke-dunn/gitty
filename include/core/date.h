#ifndef DATE_H
#define DATE_H

#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>

class DateError : public std::runtime_error {
  public:
    explicit DateError(const std::string& message);
};

enum class DateStyle {
  Default,
  Local,
  Iso,
  IsoStrict,
  Rfc2822,
  Short,
  Unix,
  Raw,
  Relative,
  Format
};

struct DateMode {
  DateStyle style = DateStyle::Default;
  bool local = false;
  std::string strftimeFormat;

  static DateMode parse(const std::string& text);
};

int timezoneOffsetMinutes(const std::string& timezone);

std::string formatDate(std::int64_t timestamp, const std::string& timezone, const DateMode& mode);
std::string formatDate(std::int64_t timestamp, const std::string& timezone, const DateMode& mode, std::int64_t now);
std::string formatRelativeDate(std::int64_t timestamp, std::int64_t now);

std::optional<std::int64_t> parseApproxidate(const std::string& text, std::int64_t now);
std::int64_t currentTime();

#endif
