#include "core/workspace.h"
#include "core/ignore.h"
#include "core/index.h"
#include "core/object_util.h"
#include <algorithm>
#include <dirent.h>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <unistd.h>

namespace {
  std::string join(const std::string& directory, const std::string& name) {
    return directory.empty() ? name : directory + "/" + name;
  }

  bool isTrackedFile(const Index& index, const std::string& path) {
    if (index.isStaged(path)) {
      return true;
    }
    const auto& unmerged = index.getUnmergedEntries();
    return std::any_of(unmerged.begin(), unmerged.end(),
                       [&](const IndexEntry& entry) { return entry.path == path; });
  }

  void appendAll(std::vector<std::string>& target, const std::vector<std::string>& source) {
    target.insert(target.end(), source.begin(), source.end());
  }
}

Workspace::Workspace(const fs::path& path) : pathname(path) {}

bool Workspace::isNestedRepository(const fs::path& directory) {
  struct stat st;
  return ::lstat((directory / ".git").c_str(), &st) == 0;
}

std::vector<std::string> Workspace::listDirectory(const fs::path& directory) {
  std::vector<std::string> names;
  DIR* handle = ::opendir(directory.c_str());
  if (handle == nullptr) {
    return names;
  }
  while (struct dirent* entry = ::readdir(handle)) {
    std::string name = entry->d_name;
    if (name != "." && name != "..") {
      names.push_back(std::move(name));
    }
  }
  ::closedir(handle);
  std::sort(names.begin(), names.end());
  return names;
}

void Workspace::collectFiles(const std::string& directory, const ExcludeFilter& exclude,
                             std::vector<std::string>& out) const {
  for (const auto& name : listDirectory(directory.empty() ? pathname : pathname / directory)) {
    if (name == ".git") {
      continue;
    }
    std::string relative = join(directory, name);
    struct stat st;
    if (::lstat((pathname / relative).c_str(), &st) != 0) {
      continue;
    }
    if (S_ISDIR(st.st_mode)) {
      if (isNestedRepository(pathname / relative) || (exclude && exclude(relative, true))) {
        continue;
      }
      collectFiles(relative, exclude, out);
    } else if (S_ISREG(st.st_mode) || S_ISLNK(st.st_mode)) {
      if (!(exclude && exclude(relative, false))) {
        out.push_back(relative);
      }
    }
  }
}

std::vector<std::string> Workspace::listFiles() const {
  return listFiles("");
}

std::vector<std::string> Workspace::listFiles(const std::string& directory, const ExcludeFilter& exclude) const {
  std::vector<std::string> files;
  collectFiles(directory, exclude, files);
  std::sort(files.begin(), files.end());
  return files;
}

std::string Workspace::readFile(const std::string& path) const {
  fs::path filePath = pathname / path;
  struct stat st;
  if (::lstat(filePath.c_str(), &st) == 0 && S_ISLNK(st.st_mode)) {
    std::string target(static_cast<size_t>(st.st_size) + 1, '\0');
    ssize_t length = ::readlink(filePath.c_str(), target.data(), target.size());
    if (length < 0) {
      throw std::runtime_error("readlink(\"" + path + "\"): unable to read symlink");
    }
    target.resize(static_cast<size_t>(length));
    return target;
  }

  std::ifstream file(filePath, std::ios::binary);
  if (!file) {
    throw std::runtime_error("open(\"" + path + "\"): unable to read file");
  }
  std::stringstream buffer;
  buffer << file.rdbuf();
  return buffer.str();
}

std::string Workspace::hashFile(const std::string& path) const {
  return ObjectUtils::hashObject("blob", readFile(path));
}

fs::file_status Workspace::statFile(const std::string& path) const {
  return fs::symlink_status(pathname / path);
}

std::optional<struct stat> Workspace::lstatFile(const std::string& path) const {
  struct stat st;
  if (::lstat((pathname / path).c_str(), &st) != 0) {
    return std::nullopt;
  }
  return st;
}

void Workspace::scanDirectory(const std::string& directory, const Index& index, IgnoreRules& rules,
                              UntrackedMode mode, bool showIgnored, bool insideIgnored, UntrackedScan& out) const {
  for (const auto& name : listDirectory(directory.empty() ? pathname : pathname / directory)) {
    if (name == ".git") {
      continue;
    }
    std::string relative = join(directory, name);
    struct stat st;
    if (::lstat((pathname / relative).c_str(), &st) != 0) {
      continue;
    }

    if (S_ISDIR(st.st_mode)) {
      bool excluded = insideIgnored || rules.isExcluded(relative, true);
      if (index.isTrackedDirectory(relative)) {
        if (!excluded || showIgnored) {
          scanDirectory(relative, index, rules, mode, showIgnored, excluded, out);
        }
        continue;
      }
      if (excluded) {
        if (showIgnored) {
          out.ignored.push_back(relative + "/");
        }
        continue;
      }
      if (isNestedRepository(pathname / relative)) {
        out.untracked.push_back(relative + "/");
        continue;
      }
      UntrackedScan nested;
      scanDirectory(relative, index, rules, mode, showIgnored, false, nested);
      if (mode == UntrackedMode::All) {
        appendAll(out.untracked, nested.untracked);
        appendAll(out.ignored, nested.ignored);
      } else if (!nested.untracked.empty()) {
        out.untracked.push_back(relative + "/");
        appendAll(out.ignored, nested.ignored);
      } else if (!nested.ignored.empty()) {
        out.ignored.push_back(relative + "/");
      }
    } else if (S_ISREG(st.st_mode) || S_ISLNK(st.st_mode)) {
      if (isTrackedFile(index, relative)) {
        continue;
      }
      if (insideIgnored || rules.isExcluded(relative, false)) {
        if (showIgnored) {
          out.ignored.push_back(relative);
        }
      } else {
        out.untracked.push_back(relative);
      }
    }
  }
}

UntrackedScan Workspace::findUntracked(const Index& index, IgnoreRules& rules, UntrackedMode mode,
                                       bool showIgnored) const {
  UntrackedScan scan;
  if (mode == UntrackedMode::No && !showIgnored) {
    return scan;
  }
  scanDirectory("", index, rules, mode, showIgnored, false, scan);
  if (mode == UntrackedMode::No) {
    scan.untracked.clear();
  }
  std::sort(scan.untracked.begin(), scan.untracked.end());
  std::sort(scan.ignored.begin(), scan.ignored.end());
  return scan;
}
