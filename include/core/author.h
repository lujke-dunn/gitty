#ifndef AUTHOR_H
#define AUTHOR_H

#include <ctime>
#include <optional>
#include <stdexcept>
#include <string>

class Config;

struct GitDate {
  time_t timestamp;
  int offsetMinutes;
};

class Author {
  private:
    std::string name;
    std::string email;
    time_t timestamp;
    int offsetMinutes;

  public:
    Author(const std::string& authorName, const std::string& authorEmail, time_t authorTimestamp, int timezoneOffsetMinutes);
    Author(const std::string& authorName, const std::string& authorEmail, time_t authorTimestamp);
    Author(const std::string& authorName, const std::string& authorEmail);

    static Author fromSignatureLine(const std::string& signatureLine);
    static std::optional<GitDate> parseDate(const std::string& text);
    static std::optional<int> parseTimezone(const std::string& text);
    static int localOffsetMinutes(time_t timestamp);
    static std::string formatTimezone(int offsetMinutes);
    static std::string stripCrud(const std::string& text);

    const std::string& getName() const { return name; }
    const std::string& getEmail() const { return email; }
    time_t getTimestamp() const { return timestamp; }
    int getOffsetMinutes() const { return offsetMinutes; }

    Author withIdentity(const std::string& newName, const std::string& newEmail) const;
    Author withDate(const GitDate& date) const;

    std::string ident() const;
    std::string formatDate() const;
    std::string toString() const;
};

enum class IdentityRole { Author, Committer };

struct Identity {
  Author person;
  bool explicitlyGiven;
};

class IdentityError : public std::runtime_error {
  private:
    std::string explanation;

  public:
    IdentityError(const std::string& message, const std::string& explanation = "");
    const std::string& getExplanation() const { return explanation; }
};

Identity resolveIdentity(const Config* config, IdentityRole role);
std::string identityUnknownExplanation(IdentityRole role);

#endif
