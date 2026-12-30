#include "commands/branch_command.h"
#include "commands/command_option.h"
#include "core/refs.h"
#include "core/revision.h"
#include <iostream>

namespace {
  constexpr const char* kHeadsPrefix = "refs/heads/";
}

BranchCommand::BranchCommand() : deleteFlag(false) {
  addOption(std::make_unique<BoolOption>(
    "-d", "--delete", &deleteFlag, "Delete a branch"
  ));
}

void BranchCommand::listBranches() {
  Refs refs(gitPath);
  std::string currentBranch = refs.getCurrentBranch();
  size_t prefixLength = std::string(kHeadsPrefix).size();

  for (const auto& ref : refs.list(kHeadsPrefix)) {
    std::string name = ref.name.substr(prefixLength);
    std::cout << (name == currentBranch ? "* " : "  ") << name << std::endl;
  }
}

int BranchCommand::execute() {
  Refs refs(gitPath);

  if (positionalArgs.empty()) {
    listBranches();
    return 0;
  }

  const std::string& branchName = positionalArgs[0];

  if (deleteFlag) {
    if (branchName == refs.getCurrentBranch()) {
      std::cerr << "error: cannot delete branch '" << branchName << "' used by worktree at '"
                << rootPath.string() << "'" << std::endl;
      return 1;
    }
    std::string oid = refs.getBranchCommit(branchName);
    refs.deleteBranch(branchName);
    std::cout << "Deleted branch " << branchName << " (was " << oid.substr(0, 7) << ")." << std::endl;
    return 0;
  }

  if (positionalArgs.size() > 1) {
    refs.createBranch(branchName, RevisionResolver(gitPath).resolveCommit(positionalArgs[1]));
    return 0;
  }

  std::string headCommit = refs.getHeadCommit();
  if (headCommit.empty()) {
    std::cerr << "fatal: not a valid object name: '" << refs.getCurrentBranch() << "'" << std::endl;
    return 128;
  }
  refs.createBranch(branchName, headCommit);
  return 0;
}
