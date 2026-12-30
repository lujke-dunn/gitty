#ifndef PATHSPEC_H
#define PATHSPEC_H

#include <optional>
#include <string>
#include <vector>

class Pathspec {
  private:
    std::vector<std::string> items;

  public:
    Pathspec() = default;
    explicit Pathspec(std::vector<std::string> repoRelativeItems);

    static bool itemMatches(const std::string& item, const std::string& path);
    static bool isGlob(const std::string& item);

    bool empty() const { return items.empty(); }
    size_t size() const { return items.size(); }
    const std::string& operator[](size_t i) const { return items[i]; }

    bool matches(const std::string& path) const;
    std::vector<size_t> matchingItems(const std::string& path) const;
};

std::string relativeToPrefix(const std::string& path, const std::string& prefix);
std::string quotePath(const std::string& path, bool quoteSpaces);

#endif
