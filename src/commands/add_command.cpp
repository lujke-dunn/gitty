#include "commands/add_command.h"
#include "core/database.h"
#include "core/ignore.h"
#include "core/index.h"
#include "core/pathspec.h"
#include "core/workspace.h"
#include <algorithm>
#include <iostream>
#include <optional>
#include <set>
#include <vector>

namespace {
  constexpr int kFatalExitCode = 128;

  struct TrackedUpdate {
    std::string path;
    bool removal;
  };

  bool isTracked(const Index& index, const std::string& path) {
    if (index.isStaged(path)) {
      return true;
    }
    const auto& unmerged = index.getUnmergedEntries();
    return std::any_of(unmerged.begin(), unmerged.end(),
                       [&](const IndexEntry& entry) { return entry.path == path; });
  }

  bool adviceEnabled(const Config* config, const std::string& name) {
    if (config == nullptr) {
      return true;
    }
    try {
      return config->getBool(name).value_or(true);
    } catch (const std::exception&) {
      return true;
    }
  }

  std::optional<std::string> ignoredPathFor(const std::string& item, const Index& index, IgnoreRules& rules,
                                            const Workspace& workspace) {
    size_t slash = 0;
    while ((slash = item.find('/', slash)) != std::string::npos) {
      std::string ancestor = item.substr(0, slash);
      if (rules.isExcluded(ancestor, true)) {
        return ancestor;
      }
      slash++;
    }
    auto st = workspace.lstatFile(item);
    if (!st) {
      return std::nullopt;
    }
    if (S_ISDIR(st->st_mode)) {
      return rules.isExcluded(item, true) ? std::optional<std::string>(item) : std::nullopt;
    }
    if (!isTracked(index, item) && rules.isExcluded(item, false)) {
      return item;
    }
    return std::nullopt;
  }
}

AddCommand::AddCommand() : all(false), update(false), force(false), dryRun(false), verbose(false) {
  addOption(std::make_unique<BoolOption>("-A", "--all", &all, "Add changes from all tracked and untracked files"));
  addOption(std::make_unique<BoolOption>("-u", "--update", &update, "Update tracked files"));
  addOption(std::make_unique<BoolOption>("-f", "--force", &force, "Allow adding otherwise ignored files"));
  addOption(std::make_unique<BoolOption>("-n", "--dry-run", &dryRun, "Dry run"));
  addOption(std::make_unique<BoolOption>("-v", "--verbose", &verbose, "Be verbose"));
}

int AddCommand::execute() {
  if (all && update) {
    std::cerr << "fatal: options '-A' and '-u' cannot be used together" << std::endl;
    return kFatalExitCode;
  }
  if (positionalArgs.empty() && !all && !update) {
    std::cerr << "Nothing specified, nothing added." << std::endl;
    if (adviceEnabled(config.get(), "advice.addEmptyPathspec")) {
      std::cerr << "hint: Maybe you wanted to say 'git add .'?" << std::endl;
      std::cerr << "hint: Disable this message with \"git config set advice.addEmptyPathspec false\"" << std::endl;
    }
    return 0;
  }

  std::vector<std::string> items;
  for (const auto& argument : positionalArgs) {
    items.push_back(toRepoRelative(argument));
  }
  if (items.empty()) {
    items.push_back("");
  }
  Pathspec pathspec(items);

  Workspace workspace(rootPath);
  Index index(gitPath, rootPath);
  if (!dryRun) {
    index.lockForUpdate();
  }
  IgnoreRules rules(rootPath, gitPath, config.get());
  std::vector<bool> seen(items.size(), false);

  std::vector<TrackedUpdate> trackedUpdates;
  std::set<std::string> visitedTracked;
  auto considerTracked = [&](const std::string& path, const IndexEntry* entry) {
    if (!visitedTracked.insert(path).second) {
      return;
    }
    auto matched = pathspec.matchingItems(path);
    if (matched.empty()) {
      return;
    }
    for (size_t i : matched) seen[i] = true;

    auto st = workspace.lstatFile(path);
    if (!st || (S_ISDIR(st->st_mode) && (entry == nullptr || entry->mode != 0160000))) {
      trackedUpdates.push_back({path, true});
      return;
    }
    if (S_ISDIR(st->st_mode)) {
      return;
    }
    if (entry != nullptr) {
      if (entry->matchesStat(*st) && !index.isRacy(*entry)) {
        return;
      }
      if (workspace.hashFile(path) == entry->oid && IndexEntry::modeFromStat(*st) == entry->mode) {
        index.refreshStat(path, *st);
        return;
      }
    }
    trackedUpdates.push_back({path, false});
  };

  for (const auto& [path, entry] : index.getEntries()) {
    considerTracked(path, &entry);
  }
  for (const auto& entry : index.getUnmergedEntries()) {
    considerTracked(entry.path, nullptr);
  }

  std::set<std::string> untracked;
  std::vector<std::string> ignoredReport;
  if (!update) {
    Workspace::ExcludeFilter exclude = nullptr;
    if (!force) {
      exclude = [&](const std::string& path, bool isDirectory) { return rules.isExcluded(path, isDirectory); };
    }
    std::optional<std::vector<std::string>> wholeTree;
    auto collect = [&](size_t i, const std::vector<std::string>& files) {
      for (const auto& file : files) {
        if (Pathspec::itemMatches(items[i], file) && !isTracked(index, file)) {
          untracked.insert(file);
          seen[i] = true;
        }
      }
    };

    for (size_t i = 0; i < items.size(); i++) {
      const std::string& item = items[i];
      bool glob = Pathspec::isGlob(item);
      if (!force && !item.empty() && !glob) {
        if (auto ignored = ignoredPathFor(item, index, rules, workspace)) {
          seen[i] = true;
          if (std::find(ignoredReport.begin(), ignoredReport.end(), *ignored) == ignoredReport.end()) {
            ignoredReport.push_back(*ignored);
          }
          continue;
        }
      }
      if (item.empty() || glob) {
        if (!wholeTree) wholeTree = workspace.listFiles("", exclude);
        collect(i, *wholeTree);
        continue;
      }
      auto st = workspace.lstatFile(item);
      if (!st) {
        continue;
      }
      if (S_ISDIR(st->st_mode)) {
        if (!Workspace::isNestedRepository(rootPath / item)) {
          collect(i, workspace.listFiles(item, exclude));
        }
      } else if (S_ISREG(st->st_mode) || S_ISLNK(st->st_mode)) {
        collect(i, {item});
      }
    }
  }

  for (size_t i = 0; i < items.size(); i++) {
    if (seen[i] || items[i].empty()) continue;
    bool exists = workspace.lstatFile(items[i]).has_value();
    if (Pathspec::isGlob(items[i]) || !exists) {
      std::cerr << "fatal: pathspec '" << positionalArgs[i] << "' did not match any files" << std::endl;
      return kFatalExitCode;
    }
  }

  int exitCode = 0;
  for (size_t i = 0; i < items.size() && update; i++) {
    if (seen[i] || items[i].empty()) continue;
    std::cerr << "error: pathspec '" << positionalArgs[i] << "' did not match any file(s) known to git" << std::endl;
    exitCode = kFatalExitCode;
  }

  if (!ignoredReport.empty()) {
    std::cerr << "The following paths are ignored by one of your .gitignore files:" << std::endl;
    for (const auto& path : ignoredReport) {
      std::cerr << path << std::endl;
    }
    if (adviceEnabled(config.get(), "advice.addIgnoredFile")) {
      std::cerr << "hint: Use -f if you really want to add them." << std::endl;
      std::cerr << "hint: Disable this message with \"git config set advice.addIgnoredFile false\"" << std::endl;
    }
    if (exitCode == 0) exitCode = 1;
  }

  Database database(dbPath);
  auto stage = [&](const std::string& path) {
    if (verbose || dryRun) {
      std::cout << "add '" << path << "'" << std::endl;
    }
    if (dryRun) {
      return;
    }
    auto st = workspace.lstatFile(path);
    if (!st) {
      throw std::runtime_error("unable to stat '" + path + "'");
    }
    std::string oid = database.writeObject("blob", workspace.readFile(path));
    index.add(IndexEntry::fromStat(path, oid, *st));
  };

  for (const auto& updateEntry : trackedUpdates) {
    if (updateEntry.removal) {
      if (verbose || dryRun) {
        std::cout << "remove '" << updateEntry.path << "'" << std::endl;
      }
      if (!dryRun) {
        index.remove(updateEntry.path);
      }
    } else {
      stage(updateEntry.path);
    }
  }
  for (const auto& path : untracked) {
    stage(path);
  }

  if (!dryRun) {
    index.writeUpdates();
  }
  return exitCode;
}
