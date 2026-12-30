#include "core/object_walker.h"
#include "core/object_parser.h"
#include <vector>

ObjectWalker::ObjectWalker(const fs::path& gitPath) : database(gitPath / "objects") {}

void ObjectWalker::walkCommit(const std::string& commitOid, std::set<std::string>& visited) {
  std::vector<std::string> pending{commitOid};
  while (!pending.empty()) {
    std::string oid = pending.back();
    pending.pop_back();
    if (!visited.insert(oid).second) {
      continue;
    }
    CommitData commit = parseCommit(database.readTyped(oid, "commit").content);
    walkTree(commit.tree, visited);
    pending.insert(pending.end(), commit.parents.begin(), commit.parents.end());
  }
}

void ObjectWalker::walkTree(const std::string& treeOid, std::set<std::string>& visited) {
  if (!visited.insert(treeOid).second) {
    return;
  }
  for (const TreeEntry& entry : parseTree(database.readTyped(treeOid, "tree").content)) {
    if (entry.isTree()) {
      walkTree(entry.oid, visited);
    } else if (!entry.isSubmodule()) {
      visited.insert(entry.oid);
    }
  }
}

std::set<std::string> ObjectWalker::collectReachable(const std::set<std::string>& commitOids) {
  std::set<std::string> reachable;
  for (const auto& oid : commitOids) {
    if (database.exists(oid)) {
      walkCommit(oid, reachable);
    }
  }
  return reachable;
}

std::set<std::string> ObjectWalker::collectObjects(const std::string& want, const std::set<std::string>& have) {
  std::set<std::string> alreadyPresent = collectReachable(have);
  std::set<std::string> visited = alreadyPresent;
  walkCommit(want, visited);

  std::set<std::string> missing;
  for (const auto& oid : visited) {
    if (alreadyPresent.count(oid) == 0) {
      missing.insert(oid);
    }
  }
  return missing;
}
