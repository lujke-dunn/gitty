#ifndef REFLOG_H
#define REFLOG_H

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace fs = std::filesystem;

class Config;

struct ReflogEntry {
  std::string oldOid;
  std::string newOid;
  std::string identity;
  std::string message;
};

class Reflog {
  private:
    fs::path gitDir;

    fs::path logPath(const std::string& refName) const;

  public:
    explicit Reflog(const fs::path& gitDir);

    static std::string identityFor(const Config* config);

    void append(const std::string& refName, const std::string& oldOid, const std::string& newOid,
                const std::string& identity, const std::string& message) const;
    std::vector<ReflogEntry> read(const std::string& refName) const;
    std::optional<std::string> previousCheckout(size_t n) const;
};

#endif
