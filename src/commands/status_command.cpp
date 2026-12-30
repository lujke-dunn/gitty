#include "commands/status_command.h"
#include "core/database.h"
#include "core/ignore.h"
#include "core/index.h"
#include "core/pathspec.h"
#include "core/refs.h"
#include "core/tree_reader.h"
#include "core/workspace.h"
#include <iostream>
#include <set>
#include <sstream>

namespace {
  constexpr mode_t kTypeMask = 0170000;
  constexpr mode_t kGitlinkMode = 0160000;
  constexpr size_t kChangeLabelWidth = 12;
  constexpr size_t kUnmergedLabelWidth = 17;

  struct UnmergedState {
    int stages = 0;
  };

  std::string changeLabel(char code) {
    switch (code) {
      case 'A': return "new file:";
      case 'D': return "deleted:";
      case 'T': return "typechange:";
      default: return "modified:";
    }
  }

  std::string unmergedCode(int stages) {
    switch (stages) {
      case 0b001: return "DD";
      case 0b010: return "AU";
      case 0b011: return "UD";
      case 0b100: return "UA";
      case 0b101: return "DU";
      case 0b110: return "AA";
      default: return "UU";
    }
  }

  std::string unmergedLabel(int stages) {
    switch (stages) {
      case 0b001: return "both deleted:";
      case 0b010: return "added by us:";
      case 0b011: return "deleted by them:";
      case 0b100: return "added by them:";
      case 0b101: return "deleted by us:";
      case 0b110: return "both added:";
      default: return "both modified:";
    }
  }

  std::string padded(const std::string& label, size_t width) {
    return label.size() >= width ? label + " " : label + std::string(width - label.size(), ' ');
  }

  bool untrackedMatches(const Pathspec& pathspec, const std::string& entry) {
    if (pathspec.empty()) {
      return true;
    }
    bool directory = !entry.empty() && entry.back() == '/';
    std::string path = directory ? entry.substr(0, entry.size() - 1) : entry;
    if (pathspec.matches(path)) {
      return true;
    }
    if (!directory) {
      return false;
    }
    for (size_t i = 0; i < pathspec.size(); i++) {
      const std::string& item = pathspec[i];
      if (item.size() > path.size() && item.compare(0, path.size(), path) == 0 && item[path.size()] == '/') {
        return true;
      }
    }
    return false;
  }
}

StatusCommand::StatusCommand()
  : shortFormat(false), porcelain(false), porcelainV1(false), showBranch(false), showIgnored(false),
    untrackedNo(false), untrackedNormal(false), untrackedAll(false),
    untrackedFilesAll(false) {
  addOption(std::make_unique<BoolOption>("-s", "--short", &shortFormat, "Give the output in the short-format"));
  addOption(std::make_unique<BoolOption>("", "--porcelain", &porcelain, "Give the output in a stable format"));
  addOption(std::make_unique<BoolOption>("", "--porcelain=v1", &porcelainV1, "Give the output in porcelain v1"));
  addOption(std::make_unique<BoolOption>("-b", "--branch", &showBranch, "Show the branch in short-format"));
  addOption(std::make_unique<BoolOption>("", "--ignored", &showIgnored, "Show ignored files as well"));
  addOption(std::make_unique<BoolOption>("-uno", "--untracked-files=no", &untrackedNo, "Show no untracked files"));
  addOption(std::make_unique<BoolOption>("-unormal", "--untracked-files=normal", &untrackedNormal,
                                         "Show untracked files and directories"));
  addOption(std::make_unique<BoolOption>("-uall", "--untracked-files=all", &untrackedAll,
                                         "Show individual files in untracked directories"));
  addOption(std::make_unique<BoolOption>("-u", "--untracked-files", &untrackedFilesAll,
                                         "Show individual files in untracked directories"));
}

std::string StatusCommand::displayPath(const std::string& path, const std::string& prefix, bool quoteSpaces) const {
  return quotePath(relativeToPrefix(path, prefix), quoteSpaces);
}

int StatusCommand::execute() {
  bool machine = porcelain || porcelainV1;
  bool compact = shortFormat || machine;
  UntrackedMode mode = UntrackedMode::Normal;
  if (untrackedNo) mode = UntrackedMode::No;
  if (untrackedAll || untrackedFilesAll) mode = UntrackedMode::All;
  if (untrackedNormal) mode = UntrackedMode::Normal;

  std::string prefix = machine ? "" : toRepoRelative(".");
  std::vector<std::string> items;
  for (const auto& argument : positionalArgs) {
    items.push_back(toRepoRelative(argument));
  }
  Pathspec pathspec(items);

  Refs refs(gitPath);
  std::string branch = refs.getCurrentBranch();
  std::string headCommit = refs.getHeadCommit();
  bool unborn = headCommit.empty();

  std::map<std::string, TreeEntry> headTree;
  if (!unborn) {
    headTree = flattenCommitTree(Database(dbPath), headCommit);
  }

  Index index(gitPath, rootPath);
  index.tryLockForUpdate();
  Workspace workspace(rootPath);

  std::map<std::string, Change> changes;
  std::map<std::string, UnmergedState> unmerged;
  for (const auto& entry : index.getUnmergedEntries()) {
    if (pathspec.matches(entry.path)) {
      unmerged[entry.path].stages |= 1 << (entry.stage() - 1);
    }
  }

  for (const auto& [path, entry] : index.getEntries()) {
    if (!pathspec.matches(path)) continue;
    auto head = headTree.find(path);
    if (head == headTree.end()) {
      changes[path].staged = 'A';
    } else if (head->second.oid != entry.oid || static_cast<mode_t>(head->second.mode) != entry.mode) {
      bool typeChanged = (static_cast<mode_t>(head->second.mode) & kTypeMask) != (entry.mode & kTypeMask);
      changes[path].staged = typeChanged ? 'T' : 'M';
    }

    auto st = workspace.lstatFile(path);
    if (!st || (S_ISDIR(st->st_mode) && entry.mode != kGitlinkMode)) {
      changes[path].unstaged = 'D';
      continue;
    }
    if (entry.mode == kGitlinkMode) {
      continue;
    }
    mode_t worktreeMode = IndexEntry::modeFromStat(*st);
    if ((worktreeMode & kTypeMask) != (entry.mode & kTypeMask)) {
      changes[path].unstaged = 'T';
      continue;
    }
    if (entry.matchesStat(*st) && !index.isRacy(entry)) {
      continue;
    }
    if (worktreeMode == entry.mode && workspace.hashFile(path) == entry.oid) {
      index.refreshStat(path, *st);
      continue;
    }
    changes[path].unstaged = 'M';
  }

  for (const auto& [path, entry] : headTree) {
    if (index.isStaged(path) || unmerged.count(path) || !pathspec.matches(path)) continue;
    changes[path].staged = 'D';
  }

  for (auto it = changes.begin(); it != changes.end();) {
    if (it->second.staged == ' ' && it->second.unstaged == ' ') {
      it = changes.erase(it);
    } else {
      ++it;
    }
  }

  IgnoreRules rules(rootPath, gitPath, config.get());
  UntrackedScan scan = workspace.findUntracked(index, rules, mode, showIgnored);
  std::vector<std::string> untracked;
  std::vector<std::string> ignored;
  for (const auto& path : scan.untracked) {
    if (untrackedMatches(pathspec, path)) untracked.push_back(path);
  }
  for (const auto& path : scan.ignored) {
    if (untrackedMatches(pathspec, path)) ignored.push_back(path);
  }

  if (index.isLocked()) {
    try {
      if (index.hasPendingChanges()) {
        index.writeUpdates();
      } else {
        index.releaseLock();
      }
    } catch (const std::exception&) {
      index.releaseLock();
    }
  }

  std::ostringstream out;
  if (compact) {
    if (showBranch) {
      out << "## ";
      if (branch.empty()) {
        out << "HEAD (no branch)";
      } else if (unborn) {
        out << "No commits yet on " << branch;
      } else {
        out << branch;
      }
      out << "\n";
    }
    std::set<std::string> paths;
    for (const auto& [path, change] : changes) paths.insert(path);
    for (const auto& [path, state] : unmerged) paths.insert(path);
    for (const auto& path : paths) {
      auto conflict = unmerged.find(path);
      if (conflict != unmerged.end()) {
        out << unmergedCode(conflict->second.stages);
      } else {
        out << changes[path].staged << changes[path].unstaged;
      }
      out << " " << displayPath(path, prefix, true) << "\n";
    }
    for (const auto& path : untracked) {
      out << "?? " << displayPath(path, prefix, true) << "\n";
    }
    for (const auto& path : ignored) {
      out << "!! " << displayPath(path, prefix, true) << "\n";
    }
    std::cout << out.str();
    return 0;
  }

  if (branch.empty()) {
    out << "HEAD detached at " << headCommit.substr(0, 7) << "\n";
  } else {
    out << "On branch " << branch << "\n";
  }
  if (unborn) {
    out << "\nNo commits yet\n\n";
  }

  bool hasStaged = false;
  bool hasUnstaged = !unmerged.empty();
  bool hasDeletion = false;
  for (const auto& [path, change] : changes) {
    hasStaged = hasStaged || change.staged != ' ';
    hasUnstaged = hasUnstaged || change.unstaged != ' ';
    hasDeletion = hasDeletion || change.unstaged == 'D';
  }

  if (hasStaged) {
    out << "Changes to be committed:\n";
    out << (unborn ? "  (use \"git rm --cached <file>...\" to unstage)\n"
                   : "  (use \"git restore --staged <file>...\" to unstage)\n");
    for (const auto& [path, change] : changes) {
      if (change.staged == ' ') continue;
      out << "\t" << padded(changeLabel(change.staged), kChangeLabelWidth) << displayPath(path, prefix, false) << "\n";
    }
    out << "\n";
  }

  if (!unmerged.empty()) {
    out << "Unmerged paths:\n";
    out << (unborn ? "  (use \"git rm --cached <file>...\" to unstage)\n"
                   : "  (use \"git restore --staged <file>...\" to unstage)\n");
    out << "  (use \"git add <file>...\" to mark resolution)\n";
    for (const auto& [path, state] : unmerged) {
      out << "\t" << padded(unmergedLabel(state.stages), kUnmergedLabelWidth) << displayPath(path, prefix, false)
          << "\n";
    }
    out << "\n";
  }

  bool hasUnstagedChanges = false;
  for (const auto& [path, change] : changes) {
    hasUnstagedChanges = hasUnstagedChanges || change.unstaged != ' ';
  }
  if (hasUnstagedChanges) {
    out << "Changes not staged for commit:\n";
    out << (hasDeletion ? "  (use \"git add/rm <file>...\" to update what will be committed)\n"
                        : "  (use \"git add <file>...\" to update what will be committed)\n");
    out << "  (use \"git restore <file>...\" to discard changes in working directory)\n";
    for (const auto& [path, change] : changes) {
      if (change.unstaged == ' ') continue;
      out << "\t" << padded(changeLabel(change.unstaged), kChangeLabelWidth) << displayPath(path, prefix, false)
          << "\n";
    }
    out << "\n";
  }

  if (!untracked.empty()) {
    out << "Untracked files:\n";
    out << "  (use \"git add <file>...\" to include in what will be committed)\n";
    for (const auto& path : untracked) {
      out << "\t" << displayPath(path, prefix, false) << "\n";
    }
    out << "\n";
  }

  if (!ignored.empty()) {
    out << "Ignored files:\n";
    out << "  (use \"git add -f <file>...\" to include in what will be committed)\n";
    for (const auto& path : ignored) {
      out << "\t" << displayPath(path, prefix, false) << "\n";
    }
    out << "\n";
  }

  if (hasStaged) {
    if (mode == UntrackedMode::No) {
      out << "Untracked files not listed (use -u option to show untracked files)\n";
    }
  } else if (hasUnstaged) {
    out << "no changes added to commit (use \"git add\" and/or \"git commit -a\")\n";
  } else if (!untracked.empty()) {
    out << "nothing added to commit but untracked files present (use \"git add\" to track)\n";
  } else if (unborn) {
    out << "nothing to commit (create/copy files and use \"git add\" to track)\n";
  } else if (mode == UntrackedMode::No) {
    out << "nothing to commit (use -u to show untracked files)\n";
  } else {
    out << "nothing to commit, working tree clean\n";
  }
  std::cout << out.str();
  return 0;
}
