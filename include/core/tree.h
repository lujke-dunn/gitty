#ifndef TREE_H
#define TREE_H

#include "core/git_object.h"
#include "core/entry.h"
#include <functional>
#include <map>
#include <memory>
#include <string>

class Tree : public GitObject {
  private:
    std::map<std::string, Entry> blobEntries;
    std::map<std::string, std::unique_ptr<Tree>> childTrees;

  public:
    std::string getType() const override;
    std::string getContent() const override;

    void addBlob(const Entry& entry);
    void addChildTree(const std::string& name, std::unique_ptr<Tree> tree);
    Tree& getOrCreateChildTree(const std::string& name);

    void traverse(const std::function<void(Tree&)>& callback);

    bool isEmpty() const { return blobEntries.empty() && childTrees.empty(); }

    std::string toString() const;
};

#endif
