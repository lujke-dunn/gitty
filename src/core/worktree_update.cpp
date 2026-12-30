#include "core/worktree_update.h"
#include "core/object_util.h"
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <sstream>
#include <sys/stat.h>
#include <unistd.h>

namespace {
  constexpr int kRegularMode = 0100644;
  constexpr int kExecutableMode = 0100755;
  constexpr int kSymlinkMode = 0120000;
  constexpr int kGitlinkMode = 0160000;
  constexpr int kFileTypeMask = 0170000;

  int normalizeMode(int mode) {
    switch (mode & kFileTypeMask) {
      case kSymlinkMode:
        return kSymlinkMode;
      case kGitlinkMode:
        return kGitlinkMode;
      default:
        return (mode & 0111) ? kExecutableMode : kRegularMode;
    }
  }

  bool sameEntry(const std::optional<TreeEntry>& a, const std::optional<TreeEntry>& b) {
    if (!a || !b) {
      return !a && !b;
    }
    return a->oid == b->oid && normalizeMode(a->mode) == normalizeMode(b->mode);
  }

  std::optional<TreeEntry> lookup(const TreeFiles& files, const std::string& path) {
    auto it = files.find(path);
    if (it == files.end()) {
      return std::nullopt;
    }
    return it->second;
  }

  bool lstatPath(const fs::path& path, struct stat& st) {
    return ::lstat(path.c_str(), &st) == 0;
  }

  int modeFromStat(const struct stat& st) {
    if (S_ISLNK(st.st_mode)) {
      return kSymlinkMode;
    }
    return (st.st_mode & S_IXUSR) ? kExecutableMode : kRegularMode;
  }

  uint32_t mtimeNanoseconds(const struct stat& st) {
#ifdef __APPLE__
    return static_cast<uint32_t>(st.st_mtimespec.tv_nsec);
#else
    return static_cast<uint32_t>(st.st_mtim.tv_nsec);
#endif
  }

  std::string readWorktreeContent(const fs::path& path, const struct stat& st) {
    if (S_ISLNK(st.st_mode)) {
      std::string target(static_cast<size_t>(st.st_size) + 1, '\0');
      ssize_t length = ::readlink(path.c_str(), target.data(), target.size());
      if (length < 0) {
        throw std::runtime_error("unable to read symlink '" + path.string() + "'");
      }
      target.resize(static_cast<size_t>(length));
      return target;
    }
    std::ifstream file(path, std::ios::binary);
    if (!file) {
      throw std::runtime_error("unable to read '" + path.string() + "'");
    }
    std::ostringstream buffer;
    buffer << file.rdbuf();
    return buffer.str();
  }

  void appendSection(std::string& out, const std::vector<std::string>& paths, const std::string& header,
                     const std::string& advice) {
    if (paths.empty()) {
      return;
    }
    out += "error: " + header + "\n";
    for (const auto& path : paths) {
      out += "\t" + path + "\n";
    }
    out += advice + "\n";
  }

  void pruneEmptyParents(const fs::path& root, fs::path directory) {
    std::error_code error;
    while (directory != root && directory.string().size() > root.string().size()) {
      if (!fs::is_directory(fs::symlink_status(directory, error)) || !fs::is_empty(directory, error)) {
        return;
      }
      if (!fs::remove(directory, error)) {
        return;
      }
      directory = directory.parent_path();
    }
  }

  std::vector<std::string> parentPrefixes(const std::string& path) {
    std::vector<std::string> prefixes;
    for (size_t slash = path.find('/'); slash != std::string::npos; slash = path.find('/', slash + 1)) {
      prefixes.push_back(path.substr(0, slash));
    }
    return prefixes;
  }
}

bool WorktreeConflicts::empty() const {
  return wouldOverwrite.empty() && notUpToDate.empty() && directoriesWithUntracked.empty() &&
         untrackedOverwritten.empty() && untrackedRemoved.empty();
}

std::string WorktreeConflicts::format(const WorktreeUpdateOptions& options) const {
  std::string localHeader = "Your local changes to the following files would be overwritten by " + options.command + ":";
  std::string localAdvice = "Please commit your changes or stash them before you " + options.action + ".";
  std::string untrackedAdvice = "Please move or remove them before you " + options.action + ".";

  std::string out;
  appendSection(out, wouldOverwrite, localHeader, localAdvice);
  appendSection(out, notUpToDate, localHeader, localAdvice);
  appendSection(out, directoriesWithUntracked,
                "Updating the following directories would lose untracked files in them:", "");
  appendSection(out, untrackedOverwritten,
                "The following untracked working tree files would be overwritten by " + options.command + ":",
                untrackedAdvice);
  appendSection(out, untrackedRemoved,
                "The following untracked working tree files would be removed by " + options.command + ":",
                untrackedAdvice);
  out += "Aborting\n";
  return out;
}

WorktreeUpdateError::WorktreeUpdateError(WorktreeConflicts conflicts, const WorktreeUpdateOptions& options)
: std::runtime_error(conflicts.format(options)), conflicts(std::move(conflicts)) {}

WorktreeUpdater::WorktreeUpdater(const fs::path& workTree, const fs::path& gitDir)
: workTree(workTree), gitDir(gitDir), database(gitDir / "objects"), index(gitDir, workTree) {
  index.lockForUpdate();
}

void WorktreeUpdater::writeIndex() {
  index.writeUpdates();
}

std::optional<TreeEntry> WorktreeUpdater::indexEntry(const std::string& path) const {
  const auto& entries = index.getEntries();
  auto it = entries.find(path);
  if (it == entries.end()) {
    return std::nullopt;
  }
  return TreeEntry{static_cast<int>(it->second.mode), fs::path(path).filename().string(), it->second.oid};
}

std::optional<WorktreeState> WorktreeUpdater::worktreeState(const std::string& path) const {
  fs::path fullPath = workTree / path;
  struct stat st;
  if (!lstatPath(fullPath, st)) {
    return std::nullopt;
  }

  const auto& entries = index.getEntries();
  auto it = entries.find(path);
  const IndexEntry* cached = it == entries.end() ? nullptr : &it->second;

  if (S_ISDIR(st.st_mode)) {
    if (cached && normalizeMode(static_cast<int>(cached->mode)) == kGitlinkMode) {
      return WorktreeState{cached->oid, kGitlinkMode};
    }
    return std::nullopt;
  }
  if (!S_ISREG(st.st_mode) && !S_ISLNK(st.st_mode)) {
    return std::nullopt;
  }

  int mode = modeFromStat(st);
  if (cached && normalizeMode(static_cast<int>(cached->mode)) == mode &&
      cached->size == static_cast<uint32_t>(st.st_size) &&
      cached->mtime_sec == static_cast<uint32_t>(st.st_mtime) &&
      (cached->mtime_nsec == 0 || cached->mtime_nsec == mtimeNanoseconds(st)) &&
      (cached->ino == 0 || cached->ino == static_cast<uint32_t>(st.st_ino))) {
    struct stat indexStat;
    bool racy = !lstatPath(gitDir / "index", indexStat) ||
                cached->mtime_sec >= static_cast<uint32_t>(indexStat.st_mtime);
    if (!racy) {
      return WorktreeState{cached->oid, mode};
    }
  }

  return WorktreeState{ObjectUtils::hashObject("blob", readWorktreeContent(fullPath, st)), mode};
}

bool WorktreeUpdater::worktreeMatches(const std::string& path, const std::string& oid, int mode) const {
  int expected = normalizeMode(mode);
  if (expected == kGitlinkMode) {
    struct stat st;
    return lstatPath(workTree / path, st) && S_ISDIR(st.st_mode);
  }
  auto state = worktreeState(path);
  return state && state->mode == expected && state->oid == oid;
}

bool WorktreeUpdater::isUpToDate(const std::string& path, const TreeEntry& entry) const {
  struct stat st;
  if (!lstatPath(workTree / path, st)) {
    return true;
  }
  if (normalizeMode(entry.mode) == kGitlinkMode) {
    return true;
  }
  return worktreeMatches(path, entry.oid, entry.mode);
}

bool WorktreeUpdater::blocksDirectoryReplacement(const fs::path& directory,
                                                 const std::set<std::string>& removals) const {
  std::error_code error;
  for (auto it = fs::recursive_directory_iterator(directory, error); !error && it != fs::recursive_directory_iterator();
       it.increment(error)) {
    if (it->is_directory(error) && !it->is_symlink(error)) {
      continue;
    }
    std::string relative = fs::path(it->path()).lexically_relative(workTree).generic_string();
    if (removals.count(relative) == 0) {
      return true;
    }
  }
  return false;
}

void WorktreeUpdater::collectUntrackedConflicts(const std::string& path, const std::set<std::string>& removals,
                                                WorktreeConflicts& conflicts) const {
  struct stat st;
  for (const auto& prefix : parentPrefixes(path)) {
    if (!lstatPath(workTree / prefix, st)) {
      return;
    }
    if (S_ISDIR(st.st_mode)) {
      continue;
    }
    if (removals.count(prefix) == 0) {
      conflicts.untrackedOverwritten.push_back(prefix);
    }
    return;
  }

  if (!lstatPath(workTree / path, st)) {
    return;
  }
  if (S_ISDIR(st.st_mode)) {
    if (blocksDirectoryReplacement(workTree / path, removals)) {
      conflicts.directoriesWithUntracked.push_back(path);
    }
    return;
  }
  conflicts.untrackedOverwritten.push_back(path);
}

WorktreeUpdatePlan WorktreeUpdater::planTwoWayMerge(const TreeFiles& current, const TreeFiles& target,
                                                    const WorktreeUpdateOptions& options) const {
  std::set<std::string> paths;
  for (const auto& [path, entry] : current) paths.insert(path);
  for (const auto& [path, entry] : target) paths.insert(path);
  for (const auto& [path, entry] : index.getEntries()) paths.insert(path);

  WorktreeUpdatePlan plan;
  std::vector<std::string> newPaths;

  for (const auto& path : paths) {
    auto head = lookup(current, path);
    auto merge = lookup(target, path);
    auto staged = indexEntry(path);

    if (options.force) {
      if (merge) {
        if (!(sameEntry(staged, merge) && worktreeMatches(path, merge->oid, merge->mode))) {
          plan.writes[path] = *merge;
        }
      } else if (staged) {
        plan.removals.insert(path);
      }
      continue;
    }

    if (!staged && !merge) {
      struct stat st;
      if (head && lstatPath(workTree / path, st) && !S_ISDIR(st.st_mode)) {
        plan.conflicts.untrackedRemoved.push_back(path);
      }
      continue;
    }
    if (sameEntry(staged, merge)) {
      continue;
    }
    if (staged && sameEntry(staged, head)) {
      if (!isUpToDate(path, *staged)) {
        plan.conflicts.notUpToDate.push_back(path);
      }
      if (merge) {
        plan.writes[path] = *merge;
      } else {
        plan.removals.insert(path);
      }
      continue;
    }
    if (!staged && !head) {
      plan.writes[path] = *merge;
      newPaths.push_back(path);
      continue;
    }
    if (sameEntry(head, merge)) {
      continue;
    }
    plan.conflicts.wouldOverwrite.push_back(path);
  }

  for (const auto& path : newPaths) {
    collectUntrackedConflicts(path, plan.removals, plan.conflicts);
  }
  return plan;
}

void WorktreeUpdater::prepareParents(const std::string& path) {
  struct stat st;
  for (const auto& prefix : parentPrefixes(path)) {
    fs::path full = workTree / prefix;
    if (!lstatPath(full, st)) {
      break;
    }
    if (!S_ISDIR(st.st_mode)) {
      fs::remove(full);
      break;
    }
  }
  fs::create_directories((workTree / path).parent_path());
}

void WorktreeUpdater::removeFromWorktree(const std::string& path) {
  fs::path full = workTree / path;
  struct stat st;
  if (lstatPath(full, st)) {
    std::error_code error;
    if (S_ISDIR(st.st_mode)) {
      fs::remove(full, error);
    } else {
      fs::remove(full);
    }
  }
  pruneEmptyParents(workTree, full.parent_path());
}

void WorktreeUpdater::writeToWorktree(const std::string& path, const TreeEntry& entry) {
  prepareParents(path);
  fs::path full = workTree / path;
  struct stat st;
  if (lstatPath(full, st)) {
    if (S_ISDIR(st.st_mode)) {
      if (normalizeMode(entry.mode) == kGitlinkMode) {
        return;
      }
      fs::remove_all(full);
    } else {
      fs::remove(full);
    }
  }

  int mode = normalizeMode(entry.mode);
  if (mode == kGitlinkMode) {
    fs::create_directory(full);
    return;
  }

  std::string content = database.readTyped(entry.oid, "blob").content;
  if (mode == kSymlinkMode) {
    if (::symlink(content.c_str(), full.c_str()) != 0) {
      throw std::runtime_error("unable to create symlink '" + path + "': " + std::strerror(errno));
    }
    return;
  }

  mode_t permissions = mode == kExecutableMode ? 0777 : 0666;
  int descriptor = ::open(full.c_str(), O_WRONLY | O_CREAT | O_EXCL, permissions);
  if (descriptor < 0) {
    throw std::runtime_error("unable to create file '" + path + "': " + std::strerror(errno));
  }
  size_t offset = 0;
  while (offset < content.size()) {
    ssize_t written = ::write(descriptor, content.data() + offset, content.size() - offset);
    if (written < 0) {
      if (errno == EINTR) {
        continue;
      }
      int savedErrno = errno;
      ::close(descriptor);
      throw std::runtime_error("unable to write file '" + path + "': " + std::strerror(savedErrno));
    }
    offset += static_cast<size_t>(written);
  }
  if (::close(descriptor) != 0) {
    throw std::runtime_error("unable to write file '" + path + "': " + std::strerror(errno));
  }
}

void WorktreeUpdater::applyPlan(const WorktreeUpdatePlan& plan) {
  for (const auto& path : plan.removals) {
    removeEntry(path);
  }
  for (const auto& [path, entry] : plan.writes) {
    writeToWorktree(path, entry);
    index.add(path, entry.oid, static_cast<mode_t>(normalizeMode(entry.mode)));
  }
}

WorktreeUpdatePlan WorktreeUpdater::twoWayMerge(const TreeFiles& current, const TreeFiles& target,
                                                const WorktreeUpdateOptions& options) {
  WorktreeUpdatePlan plan = planTwoWayMerge(current, target, options);
  if (!plan.conflicts.empty()) {
    throw WorktreeUpdateError(plan.conflicts, options);
  }
  applyPlan(plan);
  return plan;
}

bool WorktreeUpdater::checkoutEntry(const std::string& path, const TreeEntry& entry) {
  bool written = false;
  if (!worktreeMatches(path, entry.oid, entry.mode)) {
    writeToWorktree(path, entry);
    written = true;
  }
  index.add(path, entry.oid, static_cast<mode_t>(normalizeMode(entry.mode)));
  return written;
}

void WorktreeUpdater::removeEntry(const std::string& path) {
  removeFromWorktree(path);
  if (index.isStaged(path)) {
    index.remove(path);
  }
}

std::map<std::string, LocalChange> WorktreeUpdater::localChanges(const TreeFiles& tree) const {
  std::map<std::string, LocalChange> changes;
  for (const auto& [path, entry] : tree) {
    if (!index.isStaged(path)) {
      changes[path] = LocalChange::Deleted;
    }
  }
  for (const auto& [path, cached] : index.getEntries()) {
    auto head = lookup(tree, path);
    auto state = worktreeState(path);
    if (!state) {
      if (head) {
        changes[path] = LocalChange::Deleted;
      }
      continue;
    }
    if (!head) {
      changes[path] = LocalChange::Added;
      continue;
    }
    int headMode = normalizeMode(head->mode);
    bool headIsLink = headMode == kSymlinkMode;
    bool worktreeIsLink = state->mode == kSymlinkMode;
    if (headIsLink != worktreeIsLink) {
      changes[path] = LocalChange::TypeChanged;
    } else if (state->oid != head->oid || state->mode != headMode) {
      changes[path] = LocalChange::Modified;
    }
  }
  return changes;
}

TreeFiles indexAsTreeFiles(const Index& index) {
  TreeFiles files;
  for (const auto& [path, entry] : index.getEntries()) {
    files[path] = TreeEntry{static_cast<int>(entry.mode), fs::path(path).filename().string(), entry.oid};
  }
  return files;
}

std::string formatLocalChanges(const std::map<std::string, LocalChange>& changes) {
  std::string out;
  for (const auto& [path, change] : changes) {
    char letter = 'M';
    switch (change) {
      case LocalChange::Added: letter = 'A'; break;
      case LocalChange::Deleted: letter = 'D'; break;
      case LocalChange::Modified: letter = 'M'; break;
      case LocalChange::TypeChanged: letter = 'T'; break;
    }
    out += std::string(1, letter) + "\t" + path + "\n";
  }
  return out;
}
