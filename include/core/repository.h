#ifndef REPOSITORY_H
#define REPOSITORY_H

#include <filesystem>
#include <optional>
#include <stdexcept>
#include <string>

namespace fs = std::filesystem;

class NotARepositoryError : public std::runtime_error {
  public:
    NotARepositoryError();
};

class PathOutsideRepositoryError : public std::runtime_error {
  public:
    PathOutsideRepositoryError(const std::string& userPath, const fs::path& workTree);
};

class Repository {
  private:
    fs::path workTree;
    fs::path gitDir;

    Repository(fs::path workTree, fs::path gitDir);

  public:
    static std::optional<Repository> discover(const fs::path& startDirectory);
    static Repository discoverOrThrow(const fs::path& startDirectory);
    static Repository discoverFromCwd();
    static bool isGitDirectory(const fs::path& candidate);

    const fs::path& getWorkTree() const { return workTree; }
    const fs::path& getGitDir() const { return gitDir; }
    fs::path getObjectsDir() const { return gitDir / "objects"; }

    std::string toRepoRelative(const std::string& userPath, const fs::path& cwd) const;
    std::string toRepoRelative(const std::string& userPath) const;
};

#endif
