#ifndef TREE_BUILDER_H
#define TREE_BUILDER_H

#include "core/tree.h"
#include "core/entry.h"
#include <memory>
#include <string>
#include <vector>

class TreeBuilder {
  public:
    std::unique_ptr<Tree> build(const std::vector<Entry>& entries);

  private:
    std::vector<std::string> splitDirectories(const std::string& path) const;
    std::string getBasename(const std::string& path) const;
    void addEntry(Tree& tree, const std::vector<std::string>& directories, size_t depth, const Entry& entry);
};

#endif
