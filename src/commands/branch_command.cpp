#include "commands/branch_command.h"
#include "commands/command_option.h"
#include "core/commit.h"
#include "core/database.h"
#include "core/object_parser.h"
#include "core/revision.h"
#include <algorithm>
#include <deque>
#include <fnmatch.h>
#include <iostream>
#include <set>

namespace {
  constexpr const char* kHeadsPrefix = "refs/heads/";
  constexpr const char* kRemotesPrefix = "refs/remotes/";
  constexpr int kFatalExitCode = 128;
  constexpr int kUsageExitCode = 129;

  struct ListItem {
    std::string display;
    std::string oid;
    std::string symbolicTarget;
    bool current;
  };

  std::string stripPrefix(const std::string& text, const std::string& prefix) {
    return text.rfind(prefix, 0) == 0 ? text.substr(prefix.size()) : text;
  }

  bool matchesAny(const std::string& name, const std::vector<std::string>& patterns) {
    if (patterns.empty()) {
      return true;
    }
    return std::any_of(patterns.begin(), patterns.end(),
                       [&](const std::string& pattern) { return fnmatch(pattern.c_str(), name.c_str(), 0) == 0; });
  }
}

BranchCommand::BranchCommand()
  : deleteFlag(false), forceDeleteFlag(false), moveFlag(false), forceMoveFlag(false), copyFlag(false),
    forceCopyFlag(false), forceFlag(false), verboseFlag(false), listFlag(false), showCurrentFlag(false),
    allFlag(false), remotesFlag(false), quietFlag(false) {
  addOption(std::make_unique<BoolOption>("-v", "--verbose", &verboseFlag,
                                         "show hash and subject, give twice for upstream branch"));
  addOption(std::make_unique<BoolOption>("-q", "--quiet", &quietFlag, "suppress informational messages"));
  addOption(std::make_unique<BoolOption>("-r", "--remotes", &remotesFlag, "act on remote-tracking branches"));
  addOption(std::make_unique<BoolOption>("-a", "--all", &allFlag, "list both remote-tracking and local branches"));
  addOption(std::make_unique<BoolOption>("-d", "--delete", &deleteFlag, "delete fully merged branch"));
  addOption(std::make_unique<BoolOption>("-D", "", &forceDeleteFlag, "delete branch (even if not merged)"));
  addOption(std::make_unique<BoolOption>("-m", "--move", &moveFlag, "move/rename a branch and its reflog"));
  addOption(std::make_unique<BoolOption>("-M", "", &forceMoveFlag, "move/rename a branch, even if target exists"));
  addOption(std::make_unique<BoolOption>("-c", "--copy", &copyFlag, "copy a branch and its reflog"));
  addOption(std::make_unique<BoolOption>("-C", "", &forceCopyFlag, "copy a branch, even if target exists"));
  addOption(std::make_unique<BoolOption>("-l", "--list", &listFlag, "list branch names"));
  addOption(std::make_unique<BoolOption>("", "--show-current", &showCurrentFlag, "show current branch name"));
  addOption(std::make_unique<BoolOption>("-f", "--force", &forceFlag, "force creation, move/rename, deletion"));
}

bool BranchCommand::isAncestor(const std::string& ancestor, const std::string& descendant) const {
  if (ancestor.empty() || descendant.empty()) {
    return false;
  }
  Database database(dbPath);
  std::deque<std::string> pending{descendant};
  std::set<std::string> visited;
  while (!pending.empty()) {
    std::string oid = pending.front();
    pending.pop_front();
    if (oid == ancestor) {
      return true;
    }
    if (!visited.insert(oid).second) {
      continue;
    }
    for (const auto& parent : parseCommit(database.readTyped(oid, "commit").content).parents) {
      pending.push_back(parent);
    }
  }
  return false;
}

bool BranchCommand::refSyntaxAdvice() const {
  return !config || config->getBool("advice.refSyntax").value_or(true);
}

void BranchCommand::printInvalidName(const std::string& name) const {
  std::cerr << "fatal: '" << name << "' is not a valid branch name" << std::endl;
  if (refSyntaxAdvice()) {
    std::cerr << "hint: See `man git check-ref-format`\n"
                 "hint: Disable this message with \"git config set advice.refSyntax false\""
              << std::endl;
  }
}

std::string BranchCommand::worktreeInUseMessage(const std::string& verb, const std::string& name) const {
  return "cannot " + verb + " branch '" + name + "' used by worktree at '" + rootPath.string() + "'";
}

int BranchCommand::printUsage() const {
  std::cerr << "usage: git branch [<options>] [-r | -a] [--merged] [--no-merged]\n"
               "   or: git branch [<options>] [-f] [--recurse-submodules] <branch-name> [<start-point>]\n"
               "   or: git branch [<options>] [-l] [<pattern>...]\n"
               "   or: git branch [<options>] [-r] (-d | -D) <branch-name>...\n"
               "   or: git branch [<options>] (-m | -M) [<old-branch>] <new-branch>\n"
               "   or: git branch [<options>] (-c | -C) [<old-branch>] <new-branch>\n\n";
  for (const auto& option : options) {
    std::string flags = option->getShortFlag();
    if (!option->getLongFlag().empty()) {
      flags += (flags.empty() ? "" : ", ") + option->getLongFlag();
    }
    std::string line = "    " + flags;
    if (line.size() < 26) {
      line += std::string(26 - line.size(), ' ');
    } else {
      line += " ";
    }
    std::cerr << line << option->getHelp() << "\n";
  }
  std::cerr << std::endl;
  return kUsageExitCode;
}

int BranchCommand::listBranches() {
  Refs refs(gitPath);
  Database database(dbPath);
  std::vector<ListItem> items;
  bool showLocal = !remotesFlag || allFlag;
  bool showRemote = remotesFlag || allFlag;

  if (showLocal && refs.isDetachedHead() && positionalArgs.empty()) {
    std::string head = refs.getHeadCommit();
    items.push_back({"(HEAD detached at " + head.substr(0, 7) + ")", head, "", true});
  }
  if (showLocal) {
    std::string current = refs.isDetachedHead() ? "" : refs.getCurrentBranch();
    for (const auto& ref : refs.list(kHeadsPrefix)) {
      std::string name = stripPrefix(ref.name, kHeadsPrefix);
      if (matchesAny(name, positionalArgs)) {
        items.push_back({name, ref.oid, "", name == current});
      }
    }
  }
  if (showRemote) {
    std::string displayPrefix = allFlag ? "remotes/" : "";
    for (const auto& ref : refs.list(kRemotesPrefix)) {
      std::string name = displayPrefix + stripPrefix(ref.name, kRemotesPrefix);
      if (matchesAny(name, positionalArgs)) {
        items.push_back({name, ref.oid, stripPrefix(ref.symbolicTarget, kRemotesPrefix), false});
      }
    }
  }

  size_t width = 0;
  for (const auto& item : items) {
    if (item.symbolicTarget.empty()) {
      width = std::max(width, item.display.size());
    }
  }

  for (const auto& item : items) {
    std::cout << (item.current ? "* " : "  ");
    if (!item.symbolicTarget.empty()) {
      std::cout << item.display << " -> " << item.symbolicTarget << "\n";
      continue;
    }
    if (!verboseFlag) {
      std::cout << item.display << "\n";
      continue;
    }
    std::string subject = commitSubject(parseCommit(database.readTyped(item.oid, "commit").content).message);
    std::cout << item.display << std::string(width - item.display.size(), ' ') << " " << item.oid.substr(0, 7)
              << " " << subject << "\n";
  }
  std::cout.flush();
  return 0;
}

int BranchCommand::deleteBranches(bool force) {
  if (positionalArgs.empty()) {
    std::cerr << "fatal: branch name required" << std::endl;
    return kFatalExitCode;
  }

  Refs refs(gitPath);
  std::string head = refs.getHeadCommit();
  std::string current = refs.isDetachedHead() ? "" : refs.getCurrentBranch();
  bool forceAdvice = !config || config->getBool("advice.forceDeleteBranch").value_or(true);
  int result = 0;

  for (const auto& name : positionalArgs) {
    if (remotesFlag) {
      std::string refName = kRemotesPrefix + name;
      auto oid = Refs::isValidRefName(refName) ? refs.resolve(refName) : std::nullopt;
      if (!oid) {
        std::cerr << "error: remote-tracking branch '" << name << "' not found" << std::endl;
        result = 1;
        continue;
      }
      refs.deleteRef(refName);
      if (!quietFlag) {
        std::cout << "Deleted remote-tracking branch " << name << " (was " << oid->substr(0, 7) << ")." << std::endl;
      }
      continue;
    }

    if (!current.empty() && name == current) {
      std::cerr << "error: " << worktreeInUseMessage("delete", name) << std::endl;
      result = 1;
      continue;
    }
    if (!Refs::isValidBranchName(name) || !refs.branchExists(name)) {
      std::cerr << "error: branch '" << name << "' not found" << std::endl;
      result = 1;
      continue;
    }

    std::string oid = refs.getBranchCommit(name);
    if (!force) {
      std::string reference = head;
      std::string upstreamRef;
      if (config) {
        auto remote = config->get("branch." + name + ".remote");
        auto merge = config->get("branch." + name + ".merge");
        if (remote && merge) {
          upstreamRef = *remote == "." ? *merge : kRemotesPrefix + *remote + "/" + stripPrefix(*merge, kHeadsPrefix);
          if (auto upstreamOid = refs.resolve(upstreamRef)) {
            reference = *upstreamOid;
          } else {
            upstreamRef.clear();
          }
        }
      }
      if (!isAncestor(oid, reference)) {
        std::cerr << "error: the branch '" << name << "' is not fully merged" << std::endl;
        if (forceAdvice) {
          std::cerr << "hint: If you are sure you want to delete it, run 'git branch -D " << name << "'\n"
                       "hint: Disable this message with \"git config set advice.forceDeleteBranch false\""
                    << std::endl;
        }
        result = 1;
        continue;
      }
      if (!upstreamRef.empty() && !isAncestor(oid, head)) {
        std::cerr << "warning: deleting branch '" << name << "' that has been merged to\n         '" << upstreamRef
                  << "', but not yet merged to HEAD" << std::endl;
      }
    }

    refs.deleteBranch(name);
    if (config) {
      config->removeSection("branch." + name);
    }
    if (!quietFlag) {
      std::cout << "Deleted branch " << name << " (was " << oid.substr(0, 7) << ")." << std::endl;
    }
  }
  return result;
}

int BranchCommand::moveOrCopy(bool copy, bool force) {
  std::string operation = copy ? "copy" : "rename";
  if (positionalArgs.empty()) {
    std::cerr << "fatal: branch name required" << std::endl;
    return kFatalExitCode;
  }
  if (positionalArgs.size() > 2) {
    std::cerr << "fatal: too many arguments for a " << operation << " operation" << std::endl;
    return kFatalExitCode;
  }

  Refs refs(gitPath);
  bool detached = refs.isDetachedHead();
  std::string current = detached ? "" : refs.getCurrentBranch();
  std::string oldName;
  std::string newName;
  if (positionalArgs.size() == 1) {
    if (detached) {
      std::cerr << "fatal: cannot " << operation << " the current branch while not on any" << std::endl;
      return kFatalExitCode;
    }
    oldName = current;
    newName = positionalArgs[0];
  } else {
    oldName = positionalArgs[0];
    newName = positionalArgs[1];
  }

  bool oldExists = Refs::isValidBranchName(oldName) && refs.branchExists(oldName);
  bool unbornCurrent = !oldExists && oldName == current;
  if (!oldExists && !unbornCurrent) {
    std::cerr << "fatal: no branch named '" << oldName << "'" << std::endl;
    return kFatalExitCode;
  }
  if (unbornCurrent && copy) {
    std::cerr << "fatal: no commit on branch '" << oldName << "' yet" << std::endl;
    return kFatalExitCode;
  }
  if (!Refs::isValidBranchName(newName)) {
    printInvalidName(newName);
    return kFatalExitCode;
  }
  if (newName == oldName && !copy) {
    return 0;
  }
  if (refs.branchExists(newName)) {
    if (!force) {
      std::cerr << "fatal: a branch named '" << newName << "' already exists" << std::endl;
      return kFatalExitCode;
    }
    if (newName == current) {
      std::cerr << "fatal: " << worktreeInUseMessage("force update the", newName) << std::endl;
      return kFatalExitCode;
    }
  }

  std::string newRef = kHeadsPrefix + newName;
  if (oldExists) {
    std::string oid = refs.getBranchCommit(oldName);
    if (copy) {
      refs.updateRef(newRef, oid);
    } else {
      refs.deleteRef(kHeadsPrefix + oldName);
      try {
        if (refs.branchExists(newName)) {
          refs.deleteRef(newRef);
        }
        refs.updateRef(newRef, oid);
      } catch (...) {
        refs.updateRef(kHeadsPrefix + oldName, oid);
        throw;
      }
    }
  }

  if (!copy && oldName == current) {
    refs.updateSymbolicRef("HEAD", newRef);
  }
  if (!copy && config) {
    config->renameSection("branch." + oldName, "branch." + newName);
  }
  return 0;
}

int BranchCommand::createBranch() {
  if (positionalArgs.size() > 2) {
    return printUsage();
  }
  Refs refs(gitPath);
  const std::string& name = positionalArgs[0];
  if (!Refs::isValidBranchName(name)) {
    printInvalidName(name);
    return kFatalExitCode;
  }
  bool exists = refs.branchExists(name);
  if (exists && !forceFlag) {
    std::cerr << "fatal: a branch named '" << name << "' already exists" << std::endl;
    return kFatalExitCode;
  }
  if (exists && !refs.isDetachedHead() && refs.getCurrentBranch() == name) {
    std::cerr << "fatal: " << worktreeInUseMessage("force update the", name) << std::endl;
    return kFatalExitCode;
  }

  std::string startOid;
  std::string startRef;
  if (positionalArgs.size() == 2) {
    const std::string& start = positionalArgs[1];
    RevisionResolver resolver(gitPath);
    try {
      startOid = resolver.resolveCommit(start);
    } catch (const std::exception&) {
      std::cerr << "fatal: not a valid object name: '" << start << "'" << std::endl;
      return kFatalExitCode;
    }
    startRef = resolver.resolveRefName(start).value_or("");
  } else {
    startOid = refs.getHeadCommit();
    if (startOid.empty()) {
      std::cerr << "fatal: not a valid object name: '" << refs.getCurrentBranch() << "'" << std::endl;
      return kFatalExitCode;
    }
  }

  refs.updateRef(kHeadsPrefix + name, startOid);

  bool autoSetup = !config || config->getBool("branch.autoSetupMerge").value_or(true);
  if (config && autoSetup && startRef.rfind(kRemotesPrefix, 0) == 0) {
    std::string remoteRef = stripPrefix(startRef, kRemotesPrefix);
    for (const auto& remote : config->subsections("remote")) {
      std::string prefix = remote + "/";
      if (remoteRef.rfind(prefix, 0) == 0 && remoteRef.size() > prefix.size()) {
        std::string upstreamBranch = remoteRef.substr(prefix.size());
        config->set("branch." + name + ".remote", remote);
        config->set("branch." + name + ".merge", kHeadsPrefix + upstreamBranch);
        if (!quietFlag) {
          std::cout << "branch '" << name << "' set up to track '" << remoteRef << "'." << std::endl;
        }
        break;
      }
    }
  }
  return 0;
}

int BranchCommand::execute() {
  if (showCurrentFlag) {
    Refs refs(gitPath);
    if (!refs.isDetachedHead()) {
      std::cout << refs.getCurrentBranch() << std::endl;
    }
    return 0;
  }
  if (deleteFlag || forceDeleteFlag) {
    return deleteBranches(forceDeleteFlag || forceFlag);
  }
  if (moveFlag || forceMoveFlag) {
    return moveOrCopy(false, forceMoveFlag || forceFlag);
  }
  if (copyFlag || forceCopyFlag) {
    return moveOrCopy(true, forceCopyFlag || forceFlag);
  }
  if (positionalArgs.empty() || listFlag || verboseFlag || allFlag || remotesFlag) {
    return listBranches();
  }
  return createBranch();
}
