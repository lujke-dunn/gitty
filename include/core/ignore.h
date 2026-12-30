#ifndef IGNORE_H
#define IGNORE_H

#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace fs = std::filesystem;

class Config;

enum WildmatchFlags : unsigned {
  kWildmatchNone = 0,
  kWildmatchPathname = 1
};

bool wildmatch(const std::string& pattern, const std::string& text, unsigned flags = kWildmatchNone);
bool hasGlobSpecials(const std::string& text);

struct IgnorePattern {
  std::string pattern;
  std::string base;
  bool negated = false;
  bool directoryOnly = false;
  bool basenameOnly = false;

  static std::optional<IgnorePattern> parse(const std::string& line, const std::string& base);
  bool matches(const std::string& path, bool isDirectory) const;
};

class IgnoreList {
  private:
    std::vector<IgnorePattern> patterns;

  public:
    IgnoreList() = default;
    static IgnoreList fromText(const std::string& text, const std::string& base = "");
    static IgnoreList fromFile(const fs::path& file, const std::string& base = "");

    void add(const std::string& line);
    void addPattern(IgnorePattern pattern);
    bool empty() const { return patterns.empty(); }
    const IgnorePattern* lastMatch(const std::string& path, bool isDirectory) const;
};

class IgnoreRules {
  private:
    fs::path workTree;
    IgnoreList globalExcludes;
    IgnoreList infoExcludes;
    std::map<std::string, IgnoreList> directoryLists;

    const IgnoreList& listFor(const std::string& directory);

  public:
    IgnoreRules(const fs::path& workTree, const fs::path& gitDir, const Config* config = nullptr);

    static std::optional<fs::path> excludesFilePath(const Config* config);

    const IgnorePattern* matchingPattern(const std::string& path, bool isDirectory);
    bool isExcluded(const std::string& path, bool isDirectory);
    std::optional<std::string> excludedAncestorOrSelf(const std::string& path, bool isDirectory);
    bool isIgnored(const std::string& path, bool isDirectory);
};

#endif
