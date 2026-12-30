#ifndef REFSPEC_H
#define REFSPEC_H

#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

class RefspecError : public std::runtime_error {
  public:
    explicit RefspecError(const std::string& message);
};

struct Refspec {
  bool force = false;
  bool pattern = false;
  std::string src;
  std::string dst;
  bool hasColon = false;

  static Refspec parse(const std::string& text);

  bool isDelete() const { return hasColon && src.empty(); }
  bool matchesSource(const std::string& refName) const;
  bool matchesDestination(const std::string& refName) const;
  std::optional<std::string> mapToDestination(const std::string& refName) const;
  std::optional<std::string> mapToSource(const std::string& refName) const;
  std::string toString() const;
};

std::optional<std::string> mapThroughRefspecs(const std::vector<Refspec>& refspecs, const std::string& refName);

#endif
