#include "core/tree.h"
#include "core/object_util.h"
#include <algorithm>
#include <sstream>
#include <vector>

namespace {
  constexpr int kTreeMode = 040000;
}

std::string Tree::getType() const {
  return "tree";
}

std::string Tree::getContent() const {
  std::vector<Entry> allEntries;
  for (const auto& [name, entry] : blobEntries) {
    allEntries.push_back(entry);
  }
  for (const auto& [name, child] : childTrees) {
    allEntries.emplace_back(name, child->getOid(), kTreeMode);
  }
  std::sort(allEntries.begin(), allEntries.end());

  std::string content;
  for (const auto& entry : allEntries) {
    content += entry.modeString();
    content += ' ';
    content += entry.getName();
    content += '\0';
    content += ObjectUtils::fromHex(entry.getOid());
  }
  return content;
}

void Tree::addBlob(const Entry& entry) {
  blobEntries.insert({entry.getName(), entry});
}

void Tree::addChildTree(const std::string& name, std::unique_ptr<Tree> tree) {
  childTrees[name] = std::move(tree);
}

Tree& Tree::getOrCreateChildTree(const std::string& name) {
  auto& child = childTrees[name];
  if (!child) {
    child = std::make_unique<Tree>();
  }
  return *child;
}

void Tree::traverse(const std::function<void(Tree&)>& callback) {
  for (auto& [name, child] : childTrees) {
    child->traverse(callback);
  }
  callback(*this);
}

std::string Tree::toString() const {
  std::ostringstream oss;
  oss << "Tree (oid:" << getOid() << ")\n";
  for (const auto& [name, entry] : blobEntries) {
    oss << " " << entry.toString() << "\n";
  }
  for (const auto& [name, child] : childTrees) {
    oss << "  040000 tree " << child->getOid() << "\t" << name << "/\n";
  }
  return oss.str();
}
