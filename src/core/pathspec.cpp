#include "core/pathspec.h"
#include "core/ignore.h"
#include <cstdio>
#include <sstream>

namespace {
  std::vector<std::string> splitComponents(const std::string& path) {
    std::vector<std::string> components;
    std::stringstream stream(path);
    std::string component;
    while (std::getline(stream, component, '/')) {
      if (!component.empty()) {
        components.push_back(component);
      }
    }
    return components;
  }

  bool needsQuoting(unsigned char c, bool quoteSpaces) {
    return c < 0x20 || c == 0x7f || c >= 0x80 || c == '"' || c == '\\' || (quoteSpaces && c == ' ');
  }
}

Pathspec::Pathspec(std::vector<std::string> repoRelativeItems) : items(std::move(repoRelativeItems)) {}

bool Pathspec::isGlob(const std::string& item) {
  return item.find_first_of("*?[") != std::string::npos;
}

bool Pathspec::itemMatches(const std::string& item, const std::string& path) {
  if (item.empty() || path == item) {
    return true;
  }
  if (path.size() > item.size() && path.compare(0, item.size(), item) == 0 && path[item.size()] == '/') {
    return true;
  }
  return isGlob(item) && wildmatch(item, path);
}

bool Pathspec::matches(const std::string& path) const {
  if (items.empty()) {
    return true;
  }
  for (const auto& item : items) {
    if (itemMatches(item, path)) {
      return true;
    }
  }
  return false;
}

std::vector<size_t> Pathspec::matchingItems(const std::string& path) const {
  std::vector<size_t> matched;
  for (size_t i = 0; i < items.size(); i++) {
    if (itemMatches(items[i], path)) {
      matched.push_back(i);
    }
  }
  return matched;
}

std::string relativeToPrefix(const std::string& path, const std::string& prefix) {
  if (prefix.empty()) {
    return path;
  }
  bool directory = !path.empty() && path.back() == '/';
  std::vector<std::string> base = splitComponents(prefix);
  std::vector<std::string> target = splitComponents(path);

  size_t common = 0;
  while (common < base.size() && common < target.size() && base[common] == target[common]) {
    common++;
  }

  std::string result;
  for (size_t i = common; i < base.size(); i++) {
    result += "../";
  }
  for (size_t i = common; i < target.size(); i++) {
    result += target[i];
    if (i + 1 < target.size()) {
      result += '/';
    }
  }
  if (result.empty()) {
    return "./";
  }
  if (directory && result.back() != '/') {
    result += '/';
  }
  return result;
}

std::string quotePath(const std::string& path, bool quoteSpaces) {
  bool quote = false;
  for (unsigned char c : path) {
    if (needsQuoting(c, quoteSpaces)) {
      quote = true;
      break;
    }
  }
  if (!quote) {
    return path;
  }

  std::string result = "\"";
  for (unsigned char c : path) {
    switch (c) {
      case '\a': result += "\\a"; break;
      case '\b': result += "\\b"; break;
      case '\t': result += "\\t"; break;
      case '\n': result += "\\n"; break;
      case '\v': result += "\\v"; break;
      case '\f': result += "\\f"; break;
      case '\r': result += "\\r"; break;
      case '"': result += "\\\""; break;
      case '\\': result += "\\\\"; break;
      default:
        if (c < 0x20 || c >= 0x7f) {
          char octal[8];
          std::snprintf(octal, sizeof(octal), "\\%03o", c);
          result += octal;
        } else {
          result += static_cast<char>(c);
        }
    }
  }
  result += '"';
  return result;
}
