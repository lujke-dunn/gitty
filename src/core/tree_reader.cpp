#include "core/tree_reader.h"

namespace {
  void collectFiles(const Database& database, const std::string& treeOid, const std::string& prefix,
                    std::map<std::string, TreeEntry>& files) {
    for (TreeEntry& entry : parseTree(database.readTyped(treeOid, "tree").content)) {
      std::string fullPath = prefix.empty() ? entry.name : prefix + "/" + entry.name;
      if (entry.isTree()) {
        collectFiles(database, entry.oid, fullPath, files);
      } else {
        files.emplace(std::move(fullPath), std::move(entry));
      }
    }
  }
}

std::map<std::string, TreeEntry> flattenTree(const Database& database, const std::string& treeOid) {
  std::map<std::string, TreeEntry> files;
  collectFiles(database, treeOid, "", files);
  return files;
}

std::map<std::string, TreeEntry> flattenCommitTree(const Database& database, const std::string& commitOid) {
  return flattenTree(database, parseCommit(database.readTyped(commitOid, "commit").content).tree);
}
