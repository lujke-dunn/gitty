#ifndef REV_WALK_H
#define REV_WALK_H

#include "core/database.h"
#include "core/object_parser.h"
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <regex>
#include <string>
#include <unordered_map>
#include <vector>

namespace fs = std::filesystem;

class RevisionResolver;

class CommitStore {
  public:
    struct Entry {
      CommitData data;
      std::int64_t commitTime;
    };

    explicit CommitStore(const Database& database);

    const Entry& get(const std::string& oid);
    const CommitData& commit(const std::string& oid) { return get(oid).data; }
    std::int64_t commitTime(const std::string& oid) { return get(oid).commitTime; }
    const Database& getDatabase() const { return database; }

  private:
    const Database& database;
    std::unordered_map<std::string, std::unique_ptr<Entry>> cache;
};

enum class RevSort { Default, Topo, Date };

struct RevWalkOptions {
  std::vector<std::string> include;
  std::vector<std::string> exclude;
  RevSort sort = RevSort::Default;
  bool reverse = false;
  bool firstParent = false;
  std::optional<size_t> maxCount;
  size_t skip = 0;
  std::vector<std::string> paths;
  std::vector<std::string> authorPatterns;
  std::vector<std::string> committerPatterns;
  std::vector<std::string> grepPatterns;
  bool allMatch = false;
  bool invertGrep = false;
  bool ignoreCase = false;
  bool extendedRegexp = false;
  bool fixedStrings = false;
  std::optional<std::int64_t> since;
  std::optional<std::int64_t> until;
  std::optional<size_t> minParents;
  std::optional<size_t> maxParents;
  bool rewriteParents = false;
};

struct WalkedCommit {
  std::string oid;
  std::vector<std::string> parents;
};

class RevWalk {
  public:
    explicit RevWalk(const Database& database);

    std::vector<WalkedCommit> run(const RevWalkOptions& options);
    bool isInteresting(const std::string& oid);
    CommitStore& commits() { return store; }

  private:
    CommitStore store;
    std::unordered_map<std::string, std::vector<TreeEntry>> treeCache;
    RevWalkOptions activeOptions;
    std::vector<std::regex> authorRegexes;
    std::vector<std::regex> committerRegexes;
    std::vector<std::regex> grepRegexes;
    std::unordered_map<std::string, bool> interestingCache;

    void compileFilters(const RevWalkOptions& options);
    bool passesCommitFilters(const std::string& oid);

    const std::vector<TreeEntry>& treeEntries(const std::string& treeOid);
    std::optional<std::pair<int, std::string>> entryAt(const std::string& treeOid, const std::string& path);
    bool treesSameForPaths(const std::string& treeA, const std::string& treeB, const std::vector<std::string>& paths);
};

void addRevisionArgument(RevWalkOptions& options, const std::string& argument, const RevisionResolver& resolver,
                         const Database& database);
bool isRevisionRange(const std::string& argument);
std::vector<std::string> allRefTips(const fs::path& gitDir, const Database& database);

std::vector<std::string> mergeBases(const Database& database, const std::string& first,
                                    const std::vector<std::string>& others);
std::vector<std::string> mergeBases(const Database& database, const std::string& first, const std::string& second);
std::optional<std::string> mergeBase(const Database& database, const std::string& first, const std::string& second);
bool isAncestor(const Database& database, const std::string& ancestor, const std::string& descendant);

#endif
