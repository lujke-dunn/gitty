#include "commands/add_command.h"
#include "core/blob.h"
#include "core/database.h"
#include "core/index.h"
#include "core/workspace.h"
#include <filesystem>
#include <iostream>
#include <set>
#include <vector>

namespace fs = std::filesystem;

namespace {
  bool isWithin(const std::string& path, const std::string& pathspec) {
    if (pathspec.empty() || path == pathspec) {
      return true;
    }
    return path.size() > pathspec.size() && path.compare(0, pathspec.size(), pathspec) == 0
        && path[pathspec.size()] == '/';
  }

  mode_t fileModeOf(const fs::path& path) {
    auto perms = fs::status(path).permissions();
    return (perms & fs::perms::owner_exec) != fs::perms::none ? 0100755 : 0100644;
  }
}

AddCommand::AddCommand() {}

AddCommand::Selection AddCommand::select(const std::string& pathspec, const std::vector<std::string>& workspaceFiles,
                                         const Index& index) const {
  Selection selection;
  fs::path fullPath = rootPath / pathspec;
  if (!pathspec.empty() && fs::is_regular_file(fullPath)) {
    selection.toStage.push_back(pathspec);
    return selection;
  }

  for (const auto& file : workspaceFiles) {
    if (isWithin(file, pathspec)) {
      selection.toStage.push_back(file);
    }
  }
  for (const auto& [path, entry] : index.getEntries()) {
    if (isWithin(path, pathspec) && !fs::exists(rootPath / path)) {
      selection.toRemove.push_back(path);
    }
  }
  return selection;
}

int AddCommand::execute() {
  if (positionalArgs.empty()) {
    std::cerr << "Nothing specified, nothing added." << std::endl;
    return 0;
  }

  Workspace workspace(rootPath);
  Database database(dbPath);
  Index index(gitPath);
  std::vector<std::string> workspaceFiles = workspace.listFiles();

  std::vector<Selection> selections;
  for (const auto& argument : positionalArgs) {
    std::string pathspec = toRepoRelative(argument);
    Selection selection = select(pathspec, workspaceFiles, index);
    bool matchedSomething = !selection.toStage.empty() || !selection.toRemove.empty();
    if (!matchedSomething && !(pathspec.empty() || fs::is_directory(rootPath / pathspec))) {
      std::cerr << "fatal: pathspec '" << argument << "' did not match any files" << std::endl;
      return 128;
    }
    selections.push_back(std::move(selection));
  }

  for (const auto& selection : selections) {
    for (const auto& path : selection.toStage) {
      Blob blob(workspace.readFile(path));
      database.store(blob);
      index.add(path, blob.getOid(), fileModeOf(rootPath / path));
    }
    for (const auto& path : selection.toRemove) {
      index.remove(path);
    }
  }
  return 0;
}
