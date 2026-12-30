#include "core/refs.h"
#include "core/lock_file.h"
#include "core/object_util.h"
#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>

namespace {
  constexpr const char* kSymbolicPrefix = "ref: ";
  constexpr const char* kHeadsPrefix = "refs/heads/";
  constexpr int kMaxSymbolicDepth = 5;

  std::string trim(const std::string& text) {
    size_t start = text.find_first_not_of(" \t\r\n");
    if (start == std::string::npos) {
      return "";
    }
    size_t end = text.find_last_not_of(" \t\r\n");
    return text.substr(start, end - start + 1);
  }

  bool startsWith(const std::string& text, const std::string& prefix) {
    return text.rfind(prefix, 0) == 0;
  }

  bool endsWith(const std::string& text, const std::string& suffix) {
    return text.size() >= suffix.size() && text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
  }

  bool isForbiddenRefChar(unsigned char c) {
    return c < 0x20 || c == 0x7f || c == ' ' || c == '~' || c == '^' || c == ':'
        || c == '?' || c == '*' || c == '[' || c == '\\';
  }

  bool isValidComponent(const std::string& component) {
    return !component.empty() && component.front() != '.' && !endsWith(component, ".lock");
  }

  std::string oidFromLooseContent(const std::string& content) {
    std::string candidate = content.substr(0, ObjectUtils::kHexOidLength);
    bool terminated = content.size() == candidate.size() || std::isspace(static_cast<unsigned char>(content[candidate.size()]));
    return ObjectUtils::isFullOid(candidate) && terminated ? candidate : "";
  }

  std::string lowercase(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
  }
}

RefError::RefError(const std::string& message) : std::runtime_error(message) {}

Refs::Refs(const fs::path& gitPath) : gitPath(gitPath) {}

bool Refs::isValidRefName(const std::string& name) {
  if (name.empty() || name == "@" || name.front() == '/' || name.back() == '/' || name.back() == '.') {
    return false;
  }
  if (name.find("..") != std::string::npos || name.find("@{") != std::string::npos
      || name.find("//") != std::string::npos) {
    return false;
  }
  if (std::any_of(name.begin(), name.end(), [](char c) { return isForbiddenRefChar(static_cast<unsigned char>(c)); })) {
    return false;
  }
  std::stringstream stream(name);
  std::string component;
  while (std::getline(stream, component, '/')) {
    if (!isValidComponent(component)) {
      return false;
    }
  }
  return true;
}

bool Refs::isValidBranchName(const std::string& branchName) {
  return !branchName.empty() && branchName.front() != '-' && branchName != "HEAD" && branchName != "@"
      && isValidRefName(kHeadsPrefix + branchName);
}

bool Refs::isPseudoRef(const std::string& name) {
  bool onlyUpperOrUnderscore = std::all_of(name.begin(), name.end(),
                                           [](char c) { return (c >= 'A' && c <= 'Z') || c == '_'; });
  return onlyUpperOrUnderscore && endsWith(name, "HEAD");
}

fs::path Refs::pathFor(const std::string& name) const {
  return gitPath / name;
}

std::optional<std::string> Refs::readLooseContent(const std::string& name) const {
  if (!isPseudoRef(name) && !isValidRefName(name)) {
    return std::nullopt;
  }
  fs::path path = pathFor(name);
  if (!fs::is_regular_file(path)) {
    return std::nullopt;
  }
  std::ifstream file(path);
  std::string line;
  std::getline(file, line);
  return trim(line);
}

std::map<std::string, Refs::PackedRef> Refs::readPackedRefs() const {
  std::map<std::string, PackedRef> refs;
  std::ifstream file(gitPath / "packed-refs");
  std::string line;
  std::string lastName;
  while (std::getline(file, line)) {
    line = trim(line);
    if (line.empty() || line[0] == '#') {
      continue;
    }
    if (line[0] == '^') {
      if (!lastName.empty()) {
        refs[lastName].peeled = line.substr(1);
      }
      continue;
    }
    size_t space = line.find(' ');
    if (space == std::string::npos) {
      continue;
    }
    lastName = line.substr(space + 1);
    refs[lastName] = PackedRef{line.substr(0, space), ""};
  }
  return refs;
}

void Refs::writePackedRefs(const std::map<std::string, PackedRef>& refs) const {
  std::string content = "# pack-refs with: peeled fully-peeled sorted \n";
  for (const auto& [name, ref] : refs) {
    content += ref.oid + " " + name + "\n";
    if (!ref.peeled.empty()) {
      content += "^" + ref.peeled + "\n";
    }
  }
  writeFileAtomically(gitPath / "packed-refs", content);
}

std::optional<std::string> Refs::readSymbolicRef(const std::string& name) const {
  auto content = readLooseContent(name);
  if (!content || !startsWith(*content, kSymbolicPrefix)) {
    return std::nullopt;
  }
  return trim(content->substr(std::string(kSymbolicPrefix).size()));
}

std::string Refs::resolveSymbolicChain(const std::string& name) const {
  std::string current = name;
  for (int depth = 0; depth < kMaxSymbolicDepth; ++depth) {
    auto target = readSymbolicRef(current);
    if (!target) {
      return current;
    }
    current = *target;
  }
  throw RefError("symbolic ref chain too deep starting at '" + name + "'");
}

std::optional<std::string> Refs::resolve(const std::string& name) const {
  std::string finalName = resolveSymbolicChain(name);
  if (auto content = readLooseContent(finalName)) {
    std::string oid = oidFromLooseContent(*content);
    if (!oid.empty()) {
      return lowercase(oid);
    }
  }
  auto packed = readPackedRefs();
  auto it = packed.find(finalName);
  if (it != packed.end()) {
    return it->second.oid;
  }
  return std::nullopt;
}

bool Refs::exists(const std::string& name) const {
  return resolve(name).has_value();
}

std::vector<RefEntry> Refs::list(const std::string& prefix) const {
  std::string effectivePrefix = prefix.empty() ? "refs/" : prefix;
  std::map<std::string, RefEntry> found;

  for (const auto& [name, ref] : readPackedRefs()) {
    if (startsWith(name, effectivePrefix)) {
      found[name] = RefEntry{name, ref.oid, ""};
    }
  }

  fs::path searchRoot = pathFor(effectivePrefix.substr(0, effectivePrefix.rfind('/') + 1));
  if (fs::is_directory(searchRoot)) {
    for (const auto& entry : fs::recursive_directory_iterator(searchRoot)) {
      if (!entry.is_regular_file()) {
        continue;
      }
      std::string name = entry.path().lexically_relative(gitPath).generic_string();
      if (!startsWith(name, effectivePrefix) || !isValidRefName(name)) {
        continue;
      }
      auto oid = resolve(name);
      if (oid) {
        found[name] = RefEntry{name, *oid, readSymbolicRef(name).value_or("")};
      }
    }
  }

  std::vector<RefEntry> refs;
  refs.reserve(found.size());
  for (auto& [name, ref] : found) {
    refs.push_back(std::move(ref));
  }
  return refs;
}

void Refs::validateWritableName(const std::string& name) const {
  bool acceptable = isPseudoRef(name) || (startsWith(name, "refs/") && isValidRefName(name));
  if (!acceptable) {
    throw RefError("refusing to update ref with bad name '" + name + "'");
  }
}

void Refs::ensureNoNameConflict(const std::string& name) const {
  auto packed = readPackedRefs();
  for (size_t slash = name.find('/', 5); slash != std::string::npos; slash = name.find('/', slash + 1)) {
    std::string ancestor = name.substr(0, slash);
    if (fs::is_regular_file(pathFor(ancestor)) || packed.count(ancestor) > 0) {
      throw RefError("cannot lock ref '" + name + "': '" + ancestor + "' exists; cannot create '" + name + "'");
    }
  }

  auto descendants = list(name + "/");
  if (!descendants.empty()) {
    throw RefError("cannot lock ref '" + name + "': '" + descendants.front().name + "' exists; cannot create '" + name + "'");
  }
  if (fs::is_directory(pathFor(name))) {
    fs::remove_all(pathFor(name));
  }
}

void Refs::writeRefFile(const std::string& name, const std::string& content) const {
  writeFileAtomically(pathFor(name), content);
}

void Refs::removeEmptyParents(const fs::path& start) const {
  fs::path stop = gitPath / "refs";
  for (fs::path dir = start; dir != stop && dir.string().size() > stop.string().size(); dir = dir.parent_path()) {
    std::error_code error;
    if (!fs::is_directory(dir, error) || !fs::is_empty(dir, error) || !fs::remove(dir, error)) {
      return;
    }
  }
}

void Refs::updateRef(const std::string& name, const std::string& oid) {
  validateWritableName(name);
  if (!ObjectUtils::isFullOid(oid)) {
    throw RefError("invalid object id '" + oid + "' for ref '" + name + "'");
  }
  if (!isPseudoRef(name)) {
    ensureNoNameConflict(name);
  }
  writeRefFile(name, lowercase(oid) + "\n");
}

void Refs::updateSymbolicRef(const std::string& name, const std::string& target) {
  validateWritableName(name);
  if (!startsWith(target, "refs/") || !isValidRefName(target)) {
    throw RefError("refusing to point " + name + " outside of refs/: " + target);
  }
  writeRefFile(name, std::string(kSymbolicPrefix) + target + "\n");
}

void Refs::deleteRef(const std::string& name) {
  validateWritableName(name);
  fs::path loose = pathFor(name);
  bool removed = false;

  if (fs::is_regular_file(loose)) {
    LockFile lock(loose);
    fs::remove(loose);
    removed = true;
  }

  auto packed = readPackedRefs();
  if (packed.erase(name) > 0) {
    writePackedRefs(packed);
    removed = true;
  }

  if (!removed) {
    throw RefError("ref '" + name + "' not found");
  }
  removeEmptyParents(loose.parent_path());
}

void Refs::advanceHead(const std::string& oid) {
  updateRef(resolveSymbolicChain("HEAD"), oid);
}

std::string Refs::getCurrentBranch() const {
  auto target = readSymbolicRef("HEAD");
  if (!target || !startsWith(*target, kHeadsPrefix)) {
    return "";
  }
  return target->substr(std::string(kHeadsPrefix).size());
}

std::string Refs::getHeadCommit() const {
  return resolve("HEAD").value_or("");
}

bool Refs::isDetachedHead() const {
  return !readSymbolicRef("HEAD").has_value();
}

bool Refs::branchExists(const std::string& branchName) const {
  return isValidBranchName(branchName) && exists(kHeadsPrefix + branchName);
}

std::string Refs::getBranchCommit(const std::string& branchName) const {
  if (!isValidBranchName(branchName)) {
    return "";
  }
  return resolve(kHeadsPrefix + branchName).value_or("");
}

void Refs::setHeadToBranch(const std::string& branchName) {
  if (!isValidBranchName(branchName)) {
    throw RefError("'" + branchName + "' is not a valid branch name");
  }
  updateSymbolicRef("HEAD", kHeadsPrefix + branchName);
}

void Refs::detachHead(const std::string& commitOid) {
  updateRef("HEAD", commitOid);
}

void Refs::createBranch(const std::string& branchName, const std::string& commitOid) {
  if (!isValidBranchName(branchName)) {
    throw RefError("'" + branchName + "' is not a valid branch name");
  }
  if (branchExists(branchName)) {
    throw RefError("a branch named '" + branchName + "' already exists");
  }
  updateRef(kHeadsPrefix + branchName, commitOid);
}

void Refs::deleteBranch(const std::string& branchName) {
  if (!branchExists(branchName)) {
    throw RefError("branch '" + branchName + "' not found.");
  }
  deleteRef(kHeadsPrefix + branchName);
}
