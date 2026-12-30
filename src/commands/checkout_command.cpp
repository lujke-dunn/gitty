#include "commands/checkout_command.h"
#include "commands/command_option.h"
#include "core/database.h"
#include "core/object_parser.h"
#include "core/reflog.h"
#include "core/refs.h"
#include "core/revision.h"
#include "core/tree_reader.h"
#include "core/worktree_update.h"
#include <fnmatch.h>
#include <iostream>
#include <sstream>

namespace {
  constexpr size_t kMinimumAbbrev = 7;
  const std::string kHeadsPrefix = "refs/heads/";

  bool hasGlobCharacters(const std::string& pattern) {
    return pattern.find_first_of("*?[") != std::string::npos;
  }

  bool pathspecMatches(const std::string& spec, const std::string& path) {
    if (spec.empty() || path == spec) {
      return true;
    }
    if (path.size() > spec.size() && path.compare(0, spec.size(), spec) == 0 && path[spec.size()] == '/') {
      return true;
    }
    return hasGlobCharacters(spec) && ::fnmatch(spec.c_str(), path.c_str(), 0) == 0;
  }

  std::string commitSubject(const std::string& message) {
    std::istringstream lines(message);
    std::string line;
    std::string subject;
    while (std::getline(lines, line)) {
      size_t start = line.find_first_not_of(" \t");
      if (start == std::string::npos) {
        if (!subject.empty()) {
          break;
        }
        continue;
      }
      size_t end = line.find_last_not_of(" \t\r");
      if (!subject.empty()) {
        subject += ' ';
      }
      subject += line.substr(start, end - start + 1);
    }
    return subject;
  }

  std::string pluralPaths(size_t count) {
    return count == 1 ? "path" : "paths";
  }
}

CheckoutCommand::CheckoutCommand() : force(false), quiet(false), detach(false), sawSeparator(false) {
  addOption(std::make_unique<StringOption>("-b", "", &newBranch, "Create and checkout a new branch"));
  addOption(std::make_unique<StringOption>("-B", "", &resetBranch, "Create/reset and checkout a branch"));
  addOption(std::make_unique<BoolOption>("-f", "--force", &force, "Force checkout (throw away local modifications)"));
  addOption(std::make_unique<BoolOption>("-q", "--quiet", &quiet, "Suppress progress reporting"));
  addOption(std::make_unique<BoolOption>("", "--detach", &detach, "Detach HEAD at named commit"));
  addOption(std::make_unique<SeparatorOption>(&separatorArgs, &sawSeparator, "Separate revisions from paths"));
}

std::optional<std::string> CheckoutCommand::expandPreviousBranch(const std::string& argument) const {
  size_t n = 0;
  if (argument == "-") {
    n = 1;
  } else if (argument.size() > 4 && argument.compare(0, 3, "@{-") == 0 && argument.back() == '}') {
    std::string digits = argument.substr(3, argument.size() - 4);
    if (digits.empty() || digits.find_first_not_of("0123456789") != std::string::npos) {
      return std::nullopt;
    }
    n = std::stoul(digits);
  } else {
    return argument;
  }
  return Reflog(gitPath).previousCheckout(n);
}

bool CheckoutCommand::isTreeish(const std::string& argument) const {
  auto expanded = expandPreviousBranch(argument);
  if (!expanded) {
    return false;
  }
  try {
    RevisionResolver(gitPath).resolveTree(*expanded);
    return true;
  } catch (const std::exception&) {
    return false;
  }
}

std::string CheckoutCommand::abbreviate(const std::string& oid) const {
  Database database(dbPath);
  for (size_t length = kMinimumAbbrev; length < oid.size(); length++) {
    std::string prefix = oid.substr(0, length);
    if (database.findOidsWithPrefix(prefix).size() <= 1) {
      return prefix;
    }
  }
  return oid;
}

std::string CheckoutCommand::describeCommit(const std::string& commitOid) const {
  Database database(dbPath);
  CommitData commit = parseCommit(database.readTyped(commitOid, "commit").content);
  return abbreviate(commitOid) + " " + commitSubject(commit.message);
}

CheckoutCommand::SwitchTarget CheckoutCommand::resolveSwitchTarget(const std::string& argument) const {
  auto expanded = expandPreviousBranch(argument);
  if (!expanded) {
    throw RevisionError("invalid reference: " + argument);
  }
  SwitchTarget target;
  target.name = *expanded;
  Refs refs(gitPath);
  if (*expanded != "HEAD" && refs.branchExists(*expanded)) {
    target.branch = *expanded;
    target.commitOid = refs.getBranchCommit(*expanded);
    return target;
  }
  RevisionResolver resolver(gitPath);
  resolver.resolveTree(*expanded);
  try {
    target.commitOid = resolver.resolveCommit(*expanded);
  } catch (const RevisionError&) {
    throw std::runtime_error("Cannot switch branch to a non-commit '" + argument + "'");
  }
  return target;
}

int CheckoutCommand::checkoutPaths(const std::optional<std::string>& revision,
                                   const std::vector<std::string>& pathspecs, bool reportCount) {
  WorktreeUpdater updater(rootPath, gitPath);
  TreeFiles source;
  std::string sourceLabel = "the index";

  if (revision) {
    std::string treeOid;
    try {
      auto expanded = expandPreviousBranch(*revision);
      if (!expanded) {
        throw RevisionError(*revision);
      }
      treeOid = RevisionResolver(gitPath).resolveTree(*expanded);
    } catch (const RevisionError&) {
      throw std::runtime_error("invalid reference: " + *revision);
    }
    source = flattenTree(Database(dbPath), treeOid);
    sourceLabel = abbreviate(treeOid);
  } else {
    source = indexAsTreeFiles(updater.getIndex());
  }

  std::vector<std::string> specs;
  for (const auto& pathspec : pathspecs) {
    specs.push_back(hasGlobCharacters(pathspec) ? pathspec : toRepoRelative(pathspec));
  }

  std::vector<bool> matchedSpec(specs.size(), false);
  std::vector<std::string> selected;
  for (const auto& [path, entry] : source) {
    bool selectedPath = false;
    for (size_t i = 0; i < specs.size(); i++) {
      if (pathspecMatches(specs[i], path)) {
        matchedSpec[i] = true;
        selectedPath = true;
      }
    }
    if (selectedPath) {
      selected.push_back(path);
    }
  }

  bool anyUnmatched = false;
  for (size_t i = 0; i < specs.size(); i++) {
    if (!matchedSpec[i]) {
      std::cerr << "error: pathspec '" << pathspecs[i] << "' did not match any file(s) known to git" << std::endl;
      anyUnmatched = true;
    }
  }
  if (anyUnmatched) {
    return 1;
  }

  size_t updated = 0;
  for (const auto& path : selected) {
    if (updater.checkoutEntry(path, source.at(path))) {
      updated++;
    }
  }

  if (reportCount && !quiet) {
    std::cerr << "Updated " << updated << " " << pluralPaths(updated) << " from " << sourceLabel << std::endl;
  }
  return 0;
}

bool CheckoutCommand::mergeWorkingTree(const std::string& newCommit, bool skipMerge) {
  Refs refs(gitPath);
  std::string oldCommit = refs.getHeadCommit();

  if (!skipMerge && !newCommit.empty()) {
    Database database(dbPath);
    TreeFiles current = oldCommit.empty() ? TreeFiles{} : flattenCommitTree(database, oldCommit);
    TreeFiles target = flattenCommitTree(database, newCommit);

    WorktreeUpdater updater(rootPath, gitPath);
    WorktreeUpdateOptions options;
    options.force = force;
    try {
      updater.twoWayMerge(current, target, options);
    } catch (const WorktreeUpdateError& error) {
      std::cerr << error.what();
      return false;
    }
    if (!quiet && !force) {
      std::cout << formatLocalChanges(updater.localChanges(target)) << std::flush;
    }
  }

  if (!quiet && refs.isDetachedHead() && !oldCommit.empty() && newCommit != oldCommit) {
    std::cerr << "Previous HEAD position was " << describeCommit(oldCommit) << std::endl;
  }
  return true;
}

void CheckoutCommand::printDetachedAdvice(const std::string& name) const {
  std::cerr << "Note: switching to '" << name << "'.\n\n"
            << "You are in 'detached HEAD' state. You can look around, make experimental\n"
            << "changes and commit them, and you can discard any commits you make in this\n"
            << "state without impacting any branches by switching back to a branch.\n\n"
            << "If you want to create a new branch to retain commits you create, you may\n"
            << "do so (now or later) by using -c with the switch command. Example:\n\n"
            << "  git switch -c <new-branch-name>\n\n"
            << "Or undo this operation with:\n\n"
            << "  git switch -\n\n"
            << "Turn off this advice by setting config variable advice.detachedHead to false\n\n";
}

void CheckoutCommand::recordCheckout(const std::string& oldName, const std::string& oldCommit,
                                     const std::string& newName, const std::string& newCommit) const {
  if (newCommit.empty()) {
    return;
  }
  Reflog(gitPath).append("HEAD", oldCommit, newCommit, Reflog::identityFor(config.get()),
                         "checkout: moving from " + oldName + " to " + newName);
}

int CheckoutCommand::switchBranches(const SwitchTarget& target) {
  Refs refs(gitPath);
  std::string oldBranch = refs.getCurrentBranch();
  bool oldDetached = refs.isDetachedHead();
  std::string oldCommit = refs.getHeadCommit();
  std::string oldName = oldDetached ? oldCommit : oldBranch;

  if (!mergeWorkingTree(target.commitOid, false)) {
    return 1;
  }

  if (!target.branch.empty() && !detach) {
    refs.setHeadToBranch(target.branch);
    recordCheckout(oldName, oldCommit, target.branch, target.commitOid);
    if (!quiet) {
      if (!oldDetached && oldBranch == target.branch) {
        std::cerr << "Already on '" << target.branch << "'" << std::endl;
      } else {
        std::cerr << "Switched to branch '" << target.branch << "'" << std::endl;
      }
    }
    return 0;
  }

  if (target.name == "HEAD" && !detach) {
    return 0;
  }

  refs.detachHead(target.commitOid);
  recordCheckout(oldName, oldCommit, target.name, target.commitOid);
  if (!quiet) {
    bool adviceEnabled = config ? config->getBool("advice.detachedHead").value_or(true) : true;
    if (!oldDetached && !detach && adviceEnabled) {
      printDetachedAdvice(target.name);
    }
    std::cerr << "HEAD is now at " << describeCommit(target.commitOid) << std::endl;
  }
  return 0;
}

int CheckoutCommand::createBranchAndSwitch(const std::string& branchName, bool resetExisting,
                                           const std::optional<std::string>& startPoint) {
  Refs refs(gitPath);
  if (!Refs::isValidBranchName(branchName)) {
    throw std::runtime_error("'" + branchName + "' is not a valid branch name");
  }
  bool exists = refs.branchExists(branchName);
  if (exists && !resetExisting) {
    throw std::runtime_error("a branch named '" + branchName + "' already exists");
  }

  std::string startCommit;
  if (startPoint) {
    try {
      auto expanded = expandPreviousBranch(*startPoint);
      if (!expanded) {
        throw RevisionError(*startPoint);
      }
      startCommit = RevisionResolver(gitPath).resolveCommit(*expanded);
    } catch (const RevisionError&) {
      throw std::runtime_error("'" + *startPoint + "' is not a commit and a branch '" + branchName +
                               "' cannot be created from it");
    }
  } else {
    startCommit = refs.getHeadCommit();
  }

  std::string oldBranch = refs.getCurrentBranch();
  bool oldDetached = refs.isDetachedHead();
  std::string oldCommit = refs.getHeadCommit();
  std::string oldName = oldDetached ? oldCommit : oldBranch;

  bool skipMerge = !startPoint && !resetExisting && !force;
  if (!mergeWorkingTree(startCommit, skipMerge)) {
    return 1;
  }

  std::string ref = kHeadsPrefix + branchName;
  std::string identity = Reflog::identityFor(config.get());
  if (!startCommit.empty()) {
    std::string oldBranchCommit = exists ? refs.getBranchCommit(branchName) : "";
    refs.updateRef(ref, startCommit);
    std::string logMessage = exists ? "branch: Reset to " + startPoint.value_or("HEAD")
                                    : "branch: Created from " + startPoint.value_or("HEAD");
    Reflog(gitPath).append(ref, oldBranchCommit, startCommit, identity, logMessage);
  }
  refs.setHeadToBranch(branchName);
  recordCheckout(oldName, oldCommit, branchName, startCommit);

  if (!quiet) {
    if (exists && !oldDetached && oldBranch == branchName) {
      std::cerr << "Reset branch '" << branchName << "'" << std::endl;
    } else if (exists) {
      std::cerr << "Switched to and reset branch '" << branchName << "'" << std::endl;
    } else {
      std::cerr << "Switched to a new branch '" << branchName << "'" << std::endl;
    }
  }
  return 0;
}

int CheckoutCommand::execute() {
  if (!newBranch.empty() && !resetBranch.empty()) {
    throw std::runtime_error("options '-b' and '-B' cannot be used together");
  }
  std::string branchToCreate = newBranch.empty() ? resetBranch : newBranch;
  bool creating = !branchToCreate.empty();

  std::optional<std::string> revision;
  std::vector<std::string> pathspecs;

  if (sawSeparator) {
    if (positionalArgs.size() > 1) {
      throw std::runtime_error("only one reference expected, " + std::to_string(positionalArgs.size()) + " given.");
    }
    if (!positionalArgs.empty()) {
      revision = positionalArgs[0];
    }
    pathspecs = separatorArgs;
  } else if (!positionalArgs.empty()) {
    if (creating || detach || isTreeish(positionalArgs[0])) {
      revision = positionalArgs[0];
      pathspecs.assign(positionalArgs.begin() + 1, positionalArgs.end());
    } else {
      pathspecs = positionalArgs;
    }
  }

  if (creating) {
    if (!revision && !pathspecs.empty()) {
      revision = pathspecs.front();
      pathspecs.erase(pathspecs.begin());
    }
    if (!pathspecs.empty()) {
      throw std::runtime_error("Cannot update paths and switch to branch '" + branchToCreate + "' at the same time.");
    }
    return createBranchAndSwitch(branchToCreate, !resetBranch.empty(), revision);
  }

  if (detach && !pathspecs.empty()) {
    throw std::runtime_error("git checkout: --detach does not take a path argument '" + pathspecs.front() + "'");
  }

  if (!pathspecs.empty()) {
    return checkoutPaths(revision, pathspecs, !sawSeparator);
  }

  std::string targetName = revision.value_or("HEAD");
  SwitchTarget target;
  try {
    target = resolveSwitchTarget(targetName);
  } catch (const RevisionError&) {
    if (sawSeparator) {
      throw std::runtime_error("invalid reference: " + targetName);
    }
    std::cerr << "error: pathspec '" << targetName << "' did not match any file(s) known to git" << std::endl;
    return 1;
  }
  return switchBranches(target);
}
