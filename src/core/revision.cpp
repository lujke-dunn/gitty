#include "core/revision.h"
#include "core/object_parser.h"
#include "core/object_util.h"
#include <cctype>
#include <vector>

namespace {
  constexpr size_t kMinimumShortOidLength = 4;

  RevisionError unknownRevision(const std::string& revision) {
    return RevisionError("ambiguous argument '" + revision + "': unknown revision or path not in the working tree.");
  }

  bool startsWith(const std::string& text, const std::string& prefix) {
    return text.rfind(prefix, 0) == 0;
  }

  size_t readCount(const std::string& revision, size_t& pos, size_t defaultCount) {
    size_t start = pos;
    while (pos < revision.size() && std::isdigit(static_cast<unsigned char>(revision[pos]))) {
      ++pos;
    }
    if (pos == start) {
      return defaultCount;
    }
    try {
      return std::stoul(revision.substr(start, pos - start));
    } catch (const std::exception&) {
      throw unknownRevision(revision);
    }
  }
}

RevisionError::RevisionError(const std::string& message) : std::runtime_error(message) {}

RevisionResolver::RevisionResolver(const fs::path& gitDir) : refs(gitDir), database(gitDir / "objects") {}

std::optional<std::string> RevisionResolver::resolveRefName(const std::string& name) const {
  std::vector<std::string> candidates;
  if (Refs::isPseudoRef(name) || startsWith(name, "refs/")) {
    candidates.push_back(name);
  }
  candidates.push_back("refs/" + name);
  candidates.push_back("refs/tags/" + name);
  candidates.push_back("refs/heads/" + name);
  candidates.push_back("refs/remotes/" + name);
  candidates.push_back("refs/remotes/" + name + "/HEAD");

  for (const auto& candidate : candidates) {
    if (Refs::isPseudoRef(candidate) || Refs::isValidRefName(candidate)) {
      if (refs.exists(candidate)) {
        return candidate;
      }
    }
  }
  return std::nullopt;
}

std::optional<std::string> RevisionResolver::resolveShortOid(const std::string& prefix) const {
  if (prefix.size() < kMinimumShortOidLength || prefix.size() > ObjectUtils::kHexOidLength || !ObjectUtils::isHex(prefix)) {
    return std::nullopt;
  }
  auto matches = database.findOidsWithPrefix(prefix);
  if (matches.size() > 1) {
    throw RevisionError("short object ID " + prefix + " is ambiguous");
  }
  if (matches.empty()) {
    return std::nullopt;
  }
  return *matches.begin();
}

std::string RevisionResolver::resolveBase(const std::string& base, const std::string& revision) const {
  std::string name = base == "@" ? "HEAD" : base;
  if (name.empty()) {
    throw unknownRevision(revision);
  }
  if (ObjectUtils::isFullOid(name)) {
    std::string lowered = ObjectUtils::toHex(ObjectUtils::fromHex(name));
    if (database.exists(lowered)) {
      return lowered;
    }
  }
  if (auto refName = resolveRefName(name)) {
    return *refs.resolve(*refName);
  }
  if (auto oid = resolveShortOid(name)) {
    return *oid;
  }
  throw unknownRevision(revision);
}

std::string RevisionResolver::peelTags(const std::string& oid) const {
  std::string current = oid;
  RawObject object = database.read(current);
  while (object.type == "tag") {
    current = parseTag(object.content).object;
    object = database.read(current);
  }
  return current;
}

std::string RevisionResolver::peelTo(const std::string& oid, const std::string& targetType, const std::string& revision) const {
  std::string current = oid;
  while (true) {
    RawObject object = database.read(current);
    if (object.type == targetType) {
      return current;
    }
    if (object.type == "tag") {
      current = parseTag(object.content).object;
    } else if (object.type == "commit" && targetType == "tree") {
      current = parseCommit(object.content).tree;
    } else {
      throw unknownRevision(revision);
    }
  }
}

std::string RevisionResolver::nthParent(const std::string& oid, size_t n, const std::string& revision) const {
  std::string commitOid = peelTo(oid, "commit", revision);
  if (n == 0) {
    return commitOid;
  }
  CommitData commit = parseCommit(database.read(commitOid).content);
  if (n > commit.parents.size()) {
    throw unknownRevision(revision);
  }
  return commit.parents[n - 1];
}

std::string RevisionResolver::nthAncestor(const std::string& oid, size_t generations, const std::string& revision) const {
  std::string current = peelTo(oid, "commit", revision);
  for (size_t i = 0; i < generations; ++i) {
    current = nthParent(current, 1, revision);
  }
  return current;
}

std::string RevisionResolver::resolve(const std::string& revision) const {
  size_t suffixStart = revision.find_first_of("~^");
  std::string oid = resolveBase(revision.substr(0, suffixStart), revision);

  size_t pos = suffixStart == std::string::npos ? revision.size() : suffixStart;
  while (pos < revision.size()) {
    char op = revision[pos++];
    if (op == '~') {
      oid = nthAncestor(oid, readCount(revision, pos, 1), revision);
      continue;
    }
    if (op != '^') {
      throw unknownRevision(revision);
    }
    if (pos < revision.size() && revision[pos] == '{') {
      size_t close = revision.find('}', pos);
      if (close == std::string::npos) {
        throw unknownRevision(revision);
      }
      std::string peelType = revision.substr(pos + 1, close - pos - 1);
      oid = peelType.empty() ? peelTags(oid) : peelTo(oid, peelType, revision);
      pos = close + 1;
      continue;
    }
    oid = nthParent(oid, readCount(revision, pos, 1), revision);
  }
  return oid;
}

std::string RevisionResolver::resolveCommit(const std::string& revision) const {
  return peelTo(resolve(revision), "commit", revision);
}

std::string RevisionResolver::resolveTree(const std::string& revision) const {
  return peelTo(resolve(revision), "tree", revision);
}
