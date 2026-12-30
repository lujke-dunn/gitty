#ifndef OBJECT_WALKER_H
#define OBJECT_WALKER_H

#include "core/database.h"
#include <filesystem>
#include <set>
#include <string>

namespace fs = std::filesystem;

class ObjectWalker {
  private:
    Database database;

    void walkCommit(const std::string& commitOid, std::set<std::string>& visited);
    void walkTree(const std::string& treeOid, std::set<std::string>& visited);

  public:
    explicit ObjectWalker(const fs::path& gitPath);

    std::set<std::string> collectReachable(const std::set<std::string>& commitOids);
    std::set<std::string> collectObjects(const std::string& want, const std::set<std::string>& have = {});
};

#endif
