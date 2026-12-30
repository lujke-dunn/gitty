#ifndef WORKSPACE_H
#define WORKSPACE_H

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <sys/stat.h>
#include <vector>

namespace fs = std::filesystem;

class Index;
class IgnoreRules;

enum class UntrackedMode {
  No,
  Normal,
  All
};

struct UntrackedScan {
  std::vector<std::string> untracked;
  std::vector<std::string> ignored;
};

class Workspace {
  public:
    using ExcludeFilter = std::function<bool(const std::string& path, bool isDirectory)>;

  private:
    fs::path pathname;

    void collectFiles(const std::string& directory, const ExcludeFilter& exclude, std::vector<std::string>& out) const;
    void scanDirectory(const std::string& directory, const Index& index, IgnoreRules& rules, UntrackedMode mode,
                       bool showIgnored, bool insideIgnored, UntrackedScan& out) const;

  public:
    explicit Workspace(const fs::path& path);

    const fs::path& getRoot() const { return pathname; }

    static bool isNestedRepository(const fs::path& directory);
    static std::vector<std::string> listDirectory(const fs::path& directory);

    std::vector<std::string> listFiles() const;
    std::vector<std::string> listFiles(const std::string& directory, const ExcludeFilter& exclude = nullptr) const;

    std::string readFile(const std::string& path) const;
    std::string hashFile(const std::string& path) const;
    fs::file_status statFile(const std::string& path) const;
    std::optional<struct stat> lstatFile(const std::string& path) const;

    UntrackedScan findUntracked(const Index& index, IgnoreRules& rules, UntrackedMode mode, bool showIgnored) const;
};

#endif
