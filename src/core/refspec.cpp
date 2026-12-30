#include "core/refspec.h"
#include <algorithm>

RefspecError::RefspecError(const std::string& message) : std::runtime_error(message) {}

namespace {
  std::optional<std::string> matchPattern(const std::string& pattern, const std::string& name) {
    size_t star = pattern.find('*');
    if (star == std::string::npos) {
      return pattern == name ? std::optional<std::string>("") : std::nullopt;
    }
    std::string prefix = pattern.substr(0, star);
    std::string suffix = pattern.substr(star + 1);
    if (name.size() < prefix.size() + suffix.size()) {
      return std::nullopt;
    }
    if (name.compare(0, prefix.size(), prefix) != 0) {
      return std::nullopt;
    }
    if (name.compare(name.size() - suffix.size(), suffix.size(), suffix) != 0) {
      return std::nullopt;
    }
    return name.substr(prefix.size(), name.size() - prefix.size() - suffix.size());
  }

  std::string substitute(const std::string& pattern, const std::string& captured) {
    size_t star = pattern.find('*');
    if (star == std::string::npos) {
      return pattern;
    }
    return pattern.substr(0, star) + captured + pattern.substr(star + 1);
  }
}

Refspec Refspec::parse(const std::string& text) {
  Refspec refspec;
  std::string body = text;
  if (!body.empty() && body[0] == '+') {
    refspec.force = true;
    body = body.substr(1);
  }

  size_t colon = body.rfind(':');
  if (colon == std::string::npos) {
    refspec.src = body;
  } else {
    refspec.hasColon = true;
    refspec.src = body.substr(0, colon);
    refspec.dst = body.substr(colon + 1);
  }

  if (refspec.src.empty() && !refspec.hasColon) {
    throw RefspecError("invalid refspec '" + text + "'");
  }

  auto stars = [](const std::string& side) { return std::count(side.begin(), side.end(), '*'); };
  long srcStars = stars(refspec.src);
  long dstStars = stars(refspec.dst);
  if (srcStars > 1 || dstStars > 1) {
    throw RefspecError("invalid refspec '" + text + "'");
  }
  if (refspec.hasColon && !refspec.dst.empty() && srcStars != dstStars) {
    throw RefspecError("invalid refspec '" + text + "'");
  }
  if (refspec.isDelete() && (refspec.force || dstStars > 0)) {
    throw RefspecError("invalid refspec '" + text + "'");
  }
  refspec.pattern = srcStars == 1;
  return refspec;
}

bool Refspec::matchesSource(const std::string& refName) const {
  return matchPattern(src, refName).has_value();
}

bool Refspec::matchesDestination(const std::string& refName) const {
  return matchPattern(dst.empty() ? src : dst, refName).has_value();
}

std::optional<std::string> Refspec::mapToDestination(const std::string& refName) const {
  auto captured = matchPattern(src, refName);
  if (!captured) {
    return std::nullopt;
  }
  return substitute(dst.empty() ? src : dst, *captured);
}

std::optional<std::string> Refspec::mapToSource(const std::string& refName) const {
  auto captured = matchPattern(dst.empty() ? src : dst, refName);
  if (!captured) {
    return std::nullopt;
  }
  return substitute(src, *captured);
}

std::string Refspec::toString() const {
  std::string text = force ? "+" : "";
  text += src;
  if (hasColon) {
    text += ":" + dst;
  }
  return text;
}

std::optional<std::string> mapThroughRefspecs(const std::vector<Refspec>& refspecs, const std::string& refName) {
  for (const auto& refspec : refspecs) {
    if (refspec.isDelete()) {
      continue;
    }
    if (auto mapped = refspec.mapToDestination(refName)) {
      return mapped;
    }
  }
  return std::nullopt;
}
