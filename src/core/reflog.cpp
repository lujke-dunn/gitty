#include "core/reflog.h"
#include "core/author.h"
#include "core/config.h"
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace {
  const std::string kZeroOid(40, '0');
  const std::string kCheckoutPrefix = "checkout: moving from ";

  std::string envOr(const char* name, const std::string& fallback) {
    const char* value = std::getenv(name);
    return (value != nullptr && *value != '\0') ? std::string(value) : fallback;
  }

  std::string sanitize(const std::string& message) {
    std::string result;
    for (char c : message) {
      result += (c == '\n') ? ' ' : c;
    }
    return result;
  }
}

Reflog::Reflog(const fs::path& gitDir) : gitDir(gitDir) {}

fs::path Reflog::logPath(const std::string& refName) const {
  return gitDir / "logs" / refName;
}

std::string Reflog::identityFor(const Config* config) {
  std::string name = config ? config->getOr("user.name", "") : "";
  std::string email = config ? config->getOr("user.email", "") : "";
  name = envOr("GIT_COMMITTER_NAME", name);
  email = envOr("GIT_COMMITTER_EMAIL", email);
  if (name.empty()) {
    name = envOr("USER", "unknown");
  }
  return Author(name, email).toString();
}

void Reflog::append(const std::string& refName, const std::string& oldOid, const std::string& newOid,
                    const std::string& identity, const std::string& message) const {
  fs::path path = logPath(refName);
  fs::create_directories(path.parent_path());
  std::ofstream out(path, std::ios::binary | std::ios::app);
  out << (oldOid.empty() ? kZeroOid : oldOid) << ' ' << (newOid.empty() ? kZeroOid : newOid) << ' '
      << identity << '\t' << sanitize(message) << '\n';
}

std::vector<ReflogEntry> Reflog::read(const std::string& refName) const {
  std::vector<ReflogEntry> entries;
  std::ifstream in(logPath(refName), std::ios::binary);
  std::string line;
  while (std::getline(in, line)) {
    if (line.size() < 82 || line[40] != ' ' || line[81] != ' ') {
      continue;
    }
    ReflogEntry entry;
    entry.oldOid = line.substr(0, 40);
    entry.newOid = line.substr(41, 40);
    size_t tab = line.find('\t', 82);
    entry.identity = line.substr(82, tab == std::string::npos ? std::string::npos : tab - 82);
    entry.message = tab == std::string::npos ? "" : line.substr(tab + 1);
    entries.push_back(std::move(entry));
  }
  return entries;
}

std::optional<std::string> Reflog::previousCheckout(size_t n) const {
  if (n == 0) {
    return std::nullopt;
  }
  auto entries = read("HEAD");
  size_t seen = 0;
  for (auto it = entries.rbegin(); it != entries.rend(); ++it) {
    if (it->message.rfind(kCheckoutPrefix, 0) != 0) {
      continue;
    }
    std::string rest = it->message.substr(kCheckoutPrefix.size());
    size_t separator = rest.find(" to ");
    if (separator == std::string::npos) {
      continue;
    }
    if (++seen == n) {
      return rest.substr(0, separator);
    }
  }
  return std::nullopt;
}
