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

enum class RefspecKind { Fetch, Push };

struct Refspec {
  bool force = false;
  bool pattern = false;
  bool hasColon = false;
  std::string source;
  std::string destination;

  static Refspec parse(const std::string& text, RefspecKind kind = RefspecKind::Fetch);
  static Refspec parsePush(const std::string& text) { return parse(text, RefspecKind::Push); }
  static std::optional<Refspec> tryParse(const std::string& text, RefspecKind kind = RefspecKind::Fetch);
  static Refspec defaultFetch(const std::string& remoteName);

  bool isDelete() const { return hasColon && source.empty(); }
  std::string toString() const;
  bool matchesSource(const std::string& ref) const;
  bool matchesDestination(const std::string& ref) const;
  std::optional<std::string> mapToDestination(const std::string& sourceRef) const;
  std::optional<std::string> mapToSource(const std::string& destinationRef) const;
};

std::optional<std::string> mapThroughRefspecs(const std::vector<Refspec>& refspecs, const std::string& refName);

#endif
