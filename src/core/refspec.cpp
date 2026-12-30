#include "core/refspec.h"
#include "core/refs.h"
#include <algorithm>

RefspecError::RefspecError(const std::string& message) : std::runtime_error(message) {}

namespace {
  bool startsWith(const std::string& text, const std::string& prefix) {
    return text.rfind(prefix, 0) == 0;
  }

  bool endsWith(const std::string& text, const std::string& suffix) {
    return text.size() >= suffix.size() && text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
  }

  bool isValidRefspecSide(const std::string& side) {
    if (side.empty()) {
      return true;
    }
    if (std::count(side.begin(), side.end(), '*') > 1) {
      return false;
    }
    std::string concrete = side;
    size_t star = concrete.find('*');
    if (star != std::string::npos) {
      concrete.replace(star, 1, "x");
    }
    if (!startsWith(concrete, "refs/") && concrete.find('/') == std::string::npos) {
      return concrete == "@" || Refs::isValidRefName("refs/" + concrete);
    }
    return Refs::isValidRefName(concrete);
  }

  std::optional<std::string> globMatch(const std::string& pattern, const std::string& ref) {
    size_t star = pattern.find('*');
    if (star == std::string::npos) {
      return pattern == ref ? std::optional<std::string>("") : std::nullopt;
    }
    std::string prefix = pattern.substr(0, star);
    std::string suffix = pattern.substr(star + 1);
    if (ref.size() < prefix.size() + suffix.size() || !startsWith(ref, prefix) || !endsWith(ref, suffix)) {
      return std::nullopt;
    }
    return ref.substr(prefix.size(), ref.size() - prefix.size() - suffix.size());
  }

  std::string expandGlob(const std::string& pattern, const std::string& capture) {
    size_t star = pattern.find('*');
    if (star == std::string::npos) {
      return pattern;
    }
    return pattern.substr(0, star) + capture + pattern.substr(star + 1);
  }

  bool validFetchSides(const Refspec& spec) {
    return isValidRefspecSide(spec.source) && isValidRefspecSide(spec.destination);
  }

  bool validPushSides(const Refspec& spec) {
    if (spec.isDelete()) {
      return !spec.force && spec.destination.find('*') == std::string::npos && isValidRefspecSide(spec.destination);
    }
    if (spec.pattern && !isValidRefspecSide(spec.source)) {
      return false;
    }
    if (!spec.hasColon) {
      return isValidRefspecSide(spec.source);
    }
    return !spec.destination.empty() && isValidRefspecSide(spec.destination);
  }
}

std::optional<Refspec> Refspec::tryParse(const std::string& text, RefspecKind kind) {
  Refspec spec;
  std::string body = text;
  if (startsWith(body, "+")) {
    spec.force = true;
    body = body.substr(1);
  }
  size_t colon = body.rfind(':');
  if (colon == std::string::npos) {
    spec.source = body;
  } else {
    spec.hasColon = true;
    spec.source = body.substr(0, colon);
    spec.destination = body.substr(colon + 1);
  }

  if (!spec.hasColon && spec.source.empty()) {
    return std::nullopt;
  }
  long sourceStars = std::count(spec.source.begin(), spec.source.end(), '*');
  long destinationStars = std::count(spec.destination.begin(), spec.destination.end(), '*');
  if (sourceStars > 1 || destinationStars > 1) {
    return std::nullopt;
  }
  if (spec.hasColon && !spec.destination.empty() && sourceStars != destinationStars) {
    return std::nullopt;
  }
  spec.pattern = sourceStars == 1;
  bool valid = kind == RefspecKind::Fetch ? validFetchSides(spec) : validPushSides(spec);
  if (!valid) {
    return std::nullopt;
  }
  return spec;
}

Refspec Refspec::parse(const std::string& text, RefspecKind kind) {
  auto spec = tryParse(text, kind);
  if (!spec) {
    throw RefspecError("invalid refspec '" + text + "'");
  }
  return *spec;
}

Refspec Refspec::defaultFetch(const std::string& remoteName) {
  return parse("+refs/heads/*:refs/remotes/" + remoteName + "/*");
}

std::string Refspec::toString() const {
  std::string text = force ? "+" : "";
  text += source;
  if (hasColon) {
    text += ":" + destination;
  }
  return text;
}

bool Refspec::matchesSource(const std::string& ref) const {
  return globMatch(source, ref).has_value();
}

bool Refspec::matchesDestination(const std::string& ref) const {
  return !destination.empty() && globMatch(destination, ref).has_value();
}

std::optional<std::string> Refspec::mapToDestination(const std::string& sourceRef) const {
  if (destination.empty()) {
    return std::nullopt;
  }
  auto capture = globMatch(source, sourceRef);
  if (!capture) {
    return std::nullopt;
  }
  return expandGlob(destination, *capture);
}

std::optional<std::string> Refspec::mapToSource(const std::string& destinationRef) const {
  if (destination.empty()) {
    return std::nullopt;
  }
  auto capture = globMatch(destination, destinationRef);
  if (!capture) {
    return std::nullopt;
  }
  return expandGlob(source, *capture);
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
