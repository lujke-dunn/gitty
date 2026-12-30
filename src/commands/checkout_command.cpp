#include "commands/checkout_command.h"
#include "commands/command_option.h"
#include "core/database.h"
#include "core/index.h"
#include "core/refs.h"
#include "core/revision.h"
#include "core/tree_reader.h"
#include "core/workspace.h"
#include <fstream>
#include <iostream>

CheckoutCommand::CheckoutCommand() : createBranch(false) {
  addOption(std::make_unique<BoolOption>(
    "-b", "", &createBranch, "Create a new branch"
  ));
}

void CheckoutCommand::updateWorkspace(const std::map<std::string, TreeEntry>& files) {
  Database database(dbPath);
  for (const auto& [path, entry] : files) {
    RawObject blob = database.readTyped(entry.oid, "blob");
    fs::path filePath = rootPath / path;
    fs::create_directories(filePath.parent_path());
    std::ofstream file(filePath, std::ios::binary | std::ios::trunc);
    file.write(blob.content.data(), static_cast<std::streamsize>(blob.content.size()));
  }

  for (const auto& workspaceFile : Workspace(rootPath).listFiles()) {
    if (files.count(workspaceFile) > 0) {
      continue;
    }
    fs::path filePath = rootPath / workspaceFile;
    fs::remove(filePath);
    for (fs::path parent = filePath.parent_path();
         parent != rootPath && fs::is_directory(parent) && fs::is_empty(parent);
         parent = parent.parent_path()) {
      fs::remove(parent);
    }
  }
}

void CheckoutCommand::updateIndex(const std::map<std::string, TreeEntry>& files) {
  Index index(gitPath);
  index.clear();
  for (const auto& [path, entry] : files) {
    index.add(path, entry.oid, static_cast<mode_t>(entry.mode));
  }
}

void CheckoutCommand::switchTo(const std::string& commitOid) {
  auto files = flattenCommitTree(Database(dbPath), commitOid);
  updateWorkspace(files);
  updateIndex(files);
}

void CheckoutCommand::checkoutBranch(const std::string& branch) {
  Refs refs(gitPath);
  switchTo(refs.getBranchCommit(branch));
  refs.setHeadToBranch(branch);
  std::cout << "Switched to branch '" << branch << "'" << std::endl;
}

void CheckoutCommand::checkoutCommit(const std::string& revision, const std::string& commitOid) {
  switchTo(commitOid);
  Refs(gitPath).detachHead(commitOid);
  std::cout << "Note: switching to '" << revision << "'." << std::endl;
  std::cout << "You are in 'detached HEAD' state." << std::endl;
}

void CheckoutCommand::createAndCheckout(const std::string& branch) {
  Refs refs(gitPath);
  std::string headCommit = refs.getHeadCommit();
  if (headCommit.empty()) {
    throw std::runtime_error("cannot create branch - no commits yet");
  }
  refs.createBranch(branch, headCommit);
  refs.setHeadToBranch(branch);
  std::cout << "Switched to a new branch '" << branch << "'" << std::endl;
}

int CheckoutCommand::execute() {
  if (positionalArgs.empty()) {
    std::cerr << "error: please specify a branch or commit" << std::endl;
    return 1;
  }

  const std::string& target = positionalArgs[0];
  try {
    if (createBranch) {
      createAndCheckout(target);
    } else if (Refs(gitPath).branchExists(target)) {
      checkoutBranch(target);
    } else {
      checkoutCommit(target, RevisionResolver(gitPath).resolveCommit(target));
    }
    return 0;
  } catch (const RevisionError&) {
    std::cerr << "error: pathspec '" << target << "' did not match any file(s) known to git" << std::endl;
    return 1;
  } catch (const std::exception& e) {
    std::cerr << "error: " << e.what() << std::endl;
    return 1;
  }
}
