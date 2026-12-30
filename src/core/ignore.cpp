#include "core/ignore.h"
#include "core/config.h"
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <sys/stat.h>

namespace {
  constexpr int kMatch = 0;
  constexpr int kNoMatch = 1;
  constexpr int kAbortAll = -1;
  constexpr int kAbortToStarStar = -2;

  using Byte = unsigned char;

  bool isGlobSpecial(Byte c) {
    return c == '*' || c == '?' || c == '[' || c == '\\';
  }

  bool classNameIs(const Byte* start, int length, const char* name) {
    return static_cast<int>(std::strlen(name)) == length
        && std::memcmp(start, name, static_cast<size_t>(length)) == 0;
  }

  int matchCharacterClass(const Byte* name, int length, Byte c) {
    if (classNameIs(name, length, "alnum")) return std::isalnum(c) != 0;
    if (classNameIs(name, length, "alpha")) return std::isalpha(c) != 0;
    if (classNameIs(name, length, "blank")) return c == ' ' || c == '\t';
    if (classNameIs(name, length, "cntrl")) return std::iscntrl(c) != 0;
    if (classNameIs(name, length, "digit")) return std::isdigit(c) != 0;
    if (classNameIs(name, length, "graph")) return std::isgraph(c) != 0;
    if (classNameIs(name, length, "lower")) return std::islower(c) != 0;
    if (classNameIs(name, length, "print")) return std::isprint(c) != 0;
    if (classNameIs(name, length, "punct")) return std::ispunct(c) != 0;
    if (classNameIs(name, length, "space")) return std::isspace(c) != 0;
    if (classNameIs(name, length, "upper")) return std::isupper(c) != 0;
    if (classNameIs(name, length, "xdigit")) return std::isxdigit(c) != 0;
    return -1;
  }

  int doWild(const Byte* p, const Byte* text, unsigned flags) {
    const Byte* pattern = p;
    bool pathname = (flags & kWildmatchPathname) != 0;

    for (; *p != '\0'; text++, p++) {
      Byte pc = *p;
      Byte tc = *text;
      if (tc == '\0' && pc != '*') {
        return kAbortAll;
      }
      switch (pc) {
        case '\\':
          pc = *++p;
          if (tc != pc) return kNoMatch;
          continue;
        default:
          if (tc != pc) return kNoMatch;
          continue;
        case '?':
          if (pathname && tc == '/') return kNoMatch;
          continue;
        case '*': {
          bool matchSlash;
          if (*++p == '*') {
            const Byte* previous = p - 2;
            while (*++p == '*') {}
            bool startsSegment = previous < pattern || *previous == '/';
            bool endsSegment = *p == '\0' || *p == '/' || (p[0] == '\\' && p[1] == '/');
            if (startsSegment && endsSegment) {
              if (p[0] == '/' && doWild(p + 1, text, flags) == kMatch) {
                return kMatch;
              }
              matchSlash = true;
            } else {
              matchSlash = !pathname;
            }
          } else {
            matchSlash = !pathname;
          }

          if (*p == '\0') {
            if (!matchSlash && std::strchr(reinterpret_cast<const char*>(text), '/') != nullptr) {
              return kNoMatch;
            }
            return kMatch;
          }
          if (!matchSlash && *p == '/') {
            const char* slash = std::strchr(reinterpret_cast<const char*>(text), '/');
            if (slash == nullptr) return kNoMatch;
            text = reinterpret_cast<const Byte*>(slash);
            break;
          }
          while (true) {
            if (tc == '\0') break;
            if (!isGlobSpecial(*p)) {
              Byte literal = *p;
              while ((tc = *text) != '\0' && (matchSlash || tc != '/')) {
                if (tc == literal) break;
                text++;
              }
              if (tc != literal) {
                return matchSlash ? kAbortAll : kAbortToStarStar;
              }
            }
            int matched = doWild(p, text, flags);
            if (matched != kNoMatch) {
              if (!matchSlash || matched != kAbortToStarStar) {
                return matched;
              }
            } else if (!matchSlash && tc == '/') {
              return kAbortToStarStar;
            }
            tc = *++text;
          }
          return kAbortAll;
        }
        case '[': {
          pc = *++p;
          if (pc == '^') pc = '!';
          bool negated = pc == '!';
          if (negated) pc = *++p;
          Byte previousChar = 0;
          bool matched = false;
          do {
            if (pc == '\0') return kAbortAll;
            if (pc == '\\') {
              pc = *++p;
              if (pc == '\0') return kAbortAll;
              if (tc == pc) matched = true;
            } else if (pc == '-' && previousChar != 0 && p[1] != '\0' && p[1] != ']') {
              pc = *++p;
              if (pc == '\\') {
                pc = *++p;
                if (pc == '\0') return kAbortAll;
              }
              if (tc <= pc && tc >= previousChar) matched = true;
              pc = 0;
            } else if (pc == '[' && p[1] == ':') {
              const Byte* start = p += 2;
              while ((pc = *p) != '\0' && pc != ']') p++;
              if (pc == '\0') return kAbortAll;
              int length = static_cast<int>(p - start) - 1;
              if (length < 0 || p[-1] != ':') {
                p = start - 2;
                pc = '[';
                if (tc == pc) matched = true;
                previousChar = pc;
                pc = *++p;
                continue;
              }
              int result = matchCharacterClass(start, length, tc);
              if (result < 0) return kAbortAll;
              if (result > 0) matched = true;
              pc = 0;
            } else if (tc == pc) {
              matched = true;
            }
            previousChar = pc;
            pc = *++p;
          } while (pc != ']');
          if (matched == negated || (pathname && tc == '/')) {
            return kNoMatch;
          }
          continue;
        }
      }
    }
    return *text != '\0' ? kNoMatch : kMatch;
  }

  void trimTrailingSpaces(std::string& line) {
    size_t keep = 0;
    size_t i = 0;
    while (i < line.size()) {
      if (line[i] == '\\' && i + 1 < line.size()) {
        i += 2;
        keep = i;
        continue;
      }
      if (line[i] != ' ') {
        keep = i + 1;
      }
      i++;
    }
    line.resize(keep);
  }

  std::string readWholeFile(const fs::path& file) {
    struct stat st;
    if (::lstat(file.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) {
      return "";
    }
    std::ifstream in(file, std::ios::binary);
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
  }

  std::string parentOf(const std::string& path) {
    size_t slash = path.rfind('/');
    return slash == std::string::npos ? "" : path.substr(0, slash);
  }

  std::string expandUser(const std::string& value) {
    if (value == "~" || value.rfind("~/", 0) == 0) {
      const char* home = std::getenv("HOME");
      if (home != nullptr) {
        return std::string(home) + value.substr(1);
      }
    }
    return value;
  }
}

bool wildmatch(const std::string& pattern, const std::string& text, unsigned flags) {
  return doWild(reinterpret_cast<const Byte*>(pattern.c_str()),
                reinterpret_cast<const Byte*>(text.c_str()), flags) == kMatch;
}

bool hasGlobSpecials(const std::string& text) {
  for (char c : text) {
    if (isGlobSpecial(static_cast<Byte>(c))) return true;
  }
  return false;
}

std::optional<IgnorePattern> IgnorePattern::parse(const std::string& rawLine, const std::string& base) {
  std::string line = rawLine;
  if (!line.empty() && line.back() == '\r') {
    line.pop_back();
  }
  if (line.empty() || line[0] == '#') {
    return std::nullopt;
  }
  trimTrailingSpaces(line);
  if (line.empty()) {
    return std::nullopt;
  }

  IgnorePattern result;
  result.base = base;
  if (line[0] == '!') {
    result.negated = true;
    line.erase(0, 1);
  }
  if (!line.empty() && line.back() == '/') {
    result.directoryOnly = true;
    line.pop_back();
  }
  if (line.empty()) {
    return std::nullopt;
  }
  result.basenameOnly = line.find('/') == std::string::npos;
  if (!result.basenameOnly && line[0] == '/') {
    line.erase(0, 1);
  }
  result.pattern = line;
  return result;
}

bool IgnorePattern::matches(const std::string& path, bool isDirectory) const {
  if (directoryOnly && !isDirectory) {
    return false;
  }
  if (basenameOnly) {
    size_t slash = path.rfind('/');
    std::string name = slash == std::string::npos ? path : path.substr(slash + 1);
    return wildmatch(pattern, name);
  }
  std::string relative = path;
  if (!base.empty()) {
    if (path.size() <= base.size() || path.compare(0, base.size(), base) != 0 || path[base.size()] != '/') {
      return false;
    }
    relative = path.substr(base.size() + 1);
  }
  return wildmatch(pattern, relative, kWildmatchPathname);
}

IgnoreList IgnoreList::fromText(const std::string& text, const std::string& base) {
  IgnoreList list;
  std::string content = text;
  if (content.rfind("\xEF\xBB\xBF", 0) == 0) {
    content.erase(0, 3);
  }
  std::istringstream lines(content);
  std::string line;
  while (std::getline(lines, line)) {
    if (auto pattern = IgnorePattern::parse(line, base)) {
      list.patterns.push_back(std::move(*pattern));
    }
  }
  return list;
}

IgnoreList IgnoreList::fromFile(const fs::path& file, const std::string& base) {
  return fromText(readWholeFile(file), base);
}

void IgnoreList::add(const std::string& line) {
  if (auto pattern = IgnorePattern::parse(line, "")) {
    patterns.push_back(std::move(*pattern));
  }
}

void IgnoreList::addPattern(IgnorePattern pattern) {
  patterns.push_back(std::move(pattern));
}

const IgnorePattern* IgnoreList::lastMatch(const std::string& path, bool isDirectory) const {
  for (auto it = patterns.rbegin(); it != patterns.rend(); ++it) {
    if (it->matches(path, isDirectory)) {
      return &*it;
    }
  }
  return nullptr;
}

IgnoreRules::IgnoreRules(const fs::path& workTree, const fs::path& gitDir, const Config* config)
  : workTree(workTree) {
  if (auto excludesFile = excludesFilePath(config)) {
    globalExcludes = IgnoreList::fromFile(*excludesFile);
  }
  infoExcludes = IgnoreList::fromFile(gitDir / "info" / "exclude");
}

std::optional<fs::path> IgnoreRules::excludesFilePath(const Config* config) {
  if (config != nullptr) {
    if (auto configured = config->get("core.excludesfile")) {
      if (configured->empty()) return std::nullopt;
      return fs::path(expandUser(*configured));
    }
  }
  const char* xdg = std::getenv("XDG_CONFIG_HOME");
  if (xdg != nullptr && *xdg != '\0') {
    return fs::path(xdg) / "git" / "ignore";
  }
  const char* home = std::getenv("HOME");
  if (home != nullptr && *home != '\0') {
    return fs::path(home) / ".config" / "git" / "ignore";
  }
  return std::nullopt;
}

const IgnoreList& IgnoreRules::listFor(const std::string& directory) {
  auto it = directoryLists.find(directory);
  if (it != directoryLists.end()) {
    return it->second;
  }
  fs::path file = directory.empty() ? workTree / ".gitignore" : workTree / directory / ".gitignore";
  return directoryLists.emplace(directory, IgnoreList::fromFile(file, directory)).first->second;
}

const IgnorePattern* IgnoreRules::matchingPattern(const std::string& path, bool isDirectory) {
  std::string directory = parentOf(path);
  while (true) {
    if (const IgnorePattern* match = listFor(directory).lastMatch(path, isDirectory)) {
      return match;
    }
    if (directory.empty()) break;
    directory = parentOf(directory);
  }
  if (const IgnorePattern* match = infoExcludes.lastMatch(path, isDirectory)) {
    return match;
  }
  return globalExcludes.lastMatch(path, isDirectory);
}

bool IgnoreRules::isExcluded(const std::string& path, bool isDirectory) {
  const IgnorePattern* match = matchingPattern(path, isDirectory);
  return match != nullptr && !match->negated;
}

std::optional<std::string> IgnoreRules::excludedAncestorOrSelf(const std::string& path, bool isDirectory) {
  size_t position = 0;
  while ((position = path.find('/', position)) != std::string::npos) {
    std::string ancestor = path.substr(0, position);
    if (isExcluded(ancestor, true)) {
      return ancestor;
    }
    position++;
  }
  if (isExcluded(path, isDirectory)) {
    return path;
  }
  return std::nullopt;
}

bool IgnoreRules::isIgnored(const std::string& path, bool isDirectory) {
  return excludedAncestorOrSelf(path, isDirectory).has_value();
}
