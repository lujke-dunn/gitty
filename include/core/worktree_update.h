#ifndef WORKTREE_UPDATE_H
#define WORKTREE_UPDATE_H

#include "core/database.h"
#include "core/index.h"
#include "core/object_parser.h"
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs = std::filesystem;

using TreeFiles = std::map<std::string, TreeEntry>;

struct WorktreeUpdateOptions {
  bool force = false;
  std::string command = "checkout";
  std::string action = "switch branches";
};

struct WorktreeConflicts {
  std::vector<std::string> wouldOverwrite;
  std::vector<std::string> notUpToDate;
  std::vector<std::string> directoriesWithUntracked;
  std::vector<std::string> untrackedOverwritten;
  std::vector<std::string> untrackedRemoved;

  bool empty() const;
  std::string format(const WorktreeUpdateOptions& options) const;
};

class WorktreeUpdateError : public std::runtime_error {
  private:
    WorktreeConflicts conflicts;

  public:
    WorktreeUpdateError(WorktreeConflicts conflicts, const WorktreeUpdateOptions& options);
    const WorktreeConflicts& getConflicts() const { return conflicts; }
};

struct WorktreeUpdatePlan {
  WorktreeConflicts conflicts;
  std::map<std::string, TreeEntry> writes;
  std::set<std::string> removals;
};

struct WorktreeState {
  std::string oid;
  int mode;
};

enum class LocalChange { Added, Deleted, Modified, TypeChanged };

class WorktreeUpdater {
  private:
    fs::path workTree;
    fs::path gitDir;
    Database database;
    Index index;

    std::optional<TreeEntry> indexEntry(const std::string& path) const;
    bool isUpToDate(const std::string& path, const TreeEntry& entry) const;
    void collectUntrackedConflicts(const std::string& path, const std::set<std::string>& removals,
                                   WorktreeConflicts& conflicts) const;
    bool blocksDirectoryReplacement(const fs::path& directory, const std::set<std::string>& removals) const;
    void prepareParents(const std::string& path);
    void removeFromWorktree(const std::string& path);
    void writeToWorktree(const std::string& path, const TreeEntry& entry);

  public:
    WorktreeUpdater(const fs::path& workTree, const fs::path& gitDir);

    Index& getIndex() { return index; }
    void writeIndex();
    const Index& getIndex() const { return index; }

    WorktreeUpdatePlan planTwoWayMerge(const TreeFiles& current, const TreeFiles& target,
                                       const WorktreeUpdateOptions& options) const;
    void applyPlan(const WorktreeUpdatePlan& plan);
    WorktreeUpdatePlan twoWayMerge(const TreeFiles& current, const TreeFiles& target,
                                   const WorktreeUpdateOptions& options);

    bool checkoutEntry(const std::string& path, const TreeEntry& entry);
    void removeEntry(const std::string& path);

    std::optional<WorktreeState> worktreeState(const std::string& path) const;
    bool worktreeMatches(const std::string& path, const std::string& oid, int mode) const;
    std::map<std::string, LocalChange> localChanges(const TreeFiles& tree) const;
};

TreeFiles indexAsTreeFiles(const Index& index);
std::string formatLocalChanges(const std::map<std::string, LocalChange>& changes);

#endif
