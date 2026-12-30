#include "core/repository.h"
#include <cstdlib>
#include <fstream>
#include <set>
#include <sstream>

namespace {
  constexpr const char* kGitFilePrefix = "gitdir: ";

  fs::path canonicalOrSelf(const fs::path& path) {
    std::error_code error;
    fs::path resolved = fs::weakly_canonical(path, error);
    return error ? path.lexically_normal() : resolved;
  }

  fs::path canonicalKeepingLeaf(const fs::path& path) {
    fs::path normal = path.lexically_normal();
    if (!normal.has_filename()) {
      return canonicalOrSelf(normal);
    }
    return canonicalOrSelf(normal.parent_path()) / normal.filename();
  }

  std::set<fs::path> ceilingDirectories() {
    std::set<fs::path> ceilings;
    const char* raw = std::getenv("GIT_CEILING_DIRECTORIES");
    if (raw == nullptr) {
      return ceilings;
    }
    std::stringstream stream(raw);
    std::string entry;
    while (std::getline(stream, entry, ':')) {
      if (!entry.empty()) {
        ceilings.insert(canonicalOrSelf(entry));
      }
    }
    return ceilings;
  }

  std::optional<fs::path> readGitFile(const fs::path& gitFile) {
    std::ifstream file(gitFile);
    std::string line;
    if (!std::getline(file, line) || line.rfind(kGitFilePrefix, 0) != 0) {
      return std::nullopt;
    }
    fs::path target = line.substr(std::string(kGitFilePrefix).size());
    if (target.is_relative()) {
      target = gitFile.parent_path() / target;
    }
    return canonicalOrSelf(target);
  }

  std::optional<fs::path> gitDirAt(const fs::path& directory) {
    fs::path dotGit = directory / ".git";
    if (fs::is_directory(dotGit) && Repository::isGitDirectory(dotGit)) {
      return dotGit;
    }
    if (fs::is_regular_file(dotGit)) {
      auto target = readGitFile(dotGit);
      if (target && Repository::isGitDirectory(*target)) {
        return target;
      }
    }
    return std::nullopt;
  }
}

NotARepositoryError::NotARepositoryError()
  : std::runtime_error("not a git repository (or any of the parent directories): .git") {}

PathOutsideRepositoryError::PathOutsideRepositoryError(const std::string& userPath, const fs::path& workTree)
  : std::runtime_error(userPath + ": '" + userPath + "' is outside repository at '" + workTree.string() + "'") {}

Repository::Repository(fs::path workTree, fs::path gitDir)
  : workTree(std::move(workTree)), gitDir(std::move(gitDir)) {}

bool Repository::isGitDirectory(const fs::path& candidate) {
  return fs::is_regular_file(candidate / "HEAD")
      && fs::is_directory(candidate / "objects")
      && fs::is_directory(candidate / "refs");
}

std::optional<Repository> Repository::discover(const fs::path& startDirectory) {
  std::set<fs::path> ceilings = ceilingDirectories();
  fs::path directory = canonicalOrSelf(fs::absolute(startDirectory));

  while (true) {
    if (auto gitDir = gitDirAt(directory)) {
      return Repository(directory, *gitDir);
    }
    fs::path parent = directory.parent_path();
    if (parent == directory || ceilings.count(parent) > 0) {
      return std::nullopt;
    }
    directory = parent;
  }
}

Repository Repository::discoverOrThrow(const fs::path& startDirectory) {
  auto repository = discover(startDirectory);
  if (!repository) {
    throw NotARepositoryError();
  }
  return *repository;
}

Repository Repository::discoverFromCwd() {
  const char* gitDirOverride = std::getenv("GIT_DIR");
  const char* workTreeOverride = std::getenv("GIT_WORK_TREE");
  bool hasWorkTreeOverride = workTreeOverride != nullptr && *workTreeOverride != '\0';

  if (gitDirOverride != nullptr && *gitDirOverride != '\0') {
    fs::path gitDir = canonicalOrSelf(fs::absolute(gitDirOverride));
    if (!isGitDirectory(gitDir)) {
      throw std::runtime_error("not a git repository: '" + std::string(gitDirOverride) + "'");
    }
    fs::path workTree = hasWorkTreeOverride ? fs::path(workTreeOverride) : fs::current_path();
    return Repository(canonicalOrSelf(fs::absolute(workTree)), gitDir);
  }

  Repository repository = discoverOrThrow(fs::current_path());
  if (hasWorkTreeOverride) {
    repository.workTree = canonicalOrSelf(fs::absolute(workTreeOverride));
  }
  return repository;
}

std::string Repository::toRepoRelative(const std::string& userPath, const fs::path& cwd) const {
  fs::path requested = fs::path(userPath).is_absolute() ? fs::path(userPath) : fs::absolute(cwd) / userPath;
  fs::path resolved = canonicalKeepingLeaf(requested);
  fs::path relative = resolved.lexically_relative(workTree);

  std::string text = relative.generic_string();
  bool outside = relative.empty() || text == ".." || text.rfind("../", 0) == 0;
  if (outside) {
    throw PathOutsideRepositoryError(userPath, workTree);
  }
  if (text == ".") {
    return "";
  }
  while (!text.empty() && text.back() == '/') {
    text.pop_back();
  }
  return text;
}

std::string Repository::toRepoRelative(const std::string& userPath) const {
  return toRepoRelative(userPath, fs::current_path());
}
