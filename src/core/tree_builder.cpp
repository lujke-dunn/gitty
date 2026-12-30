#include "core/tree_builder.h"
#include <algorithm>

std::unique_ptr<Tree> TreeBuilder::build(const std::vector<Entry>& entries) {
  auto root = std::make_unique<Tree>();

  std::vector<Entry> entriesByPath = entries;
  std::sort(entriesByPath.begin(), entriesByPath.end(), [](const Entry& a, const Entry& b) {
    return a.getName() < b.getName();
  });

  for (const Entry& entry : entriesByPath) {
    addEntry(*root, splitDirectories(entry.getName()), 0, entry);
  }
  return root;
}

std::vector<std::string> TreeBuilder::splitDirectories(const std::string& path) const {
  std::vector<std::string> directories;
  size_t start = 0;
  for (size_t slash = path.find('/'); slash != std::string::npos; slash = path.find('/', start)) {
    directories.push_back(path.substr(start, slash - start));
    start = slash + 1;
  }
  return directories;
}

std::string TreeBuilder::getBasename(const std::string& path) const {
  size_t pos = path.find_last_of('/');
  return pos == std::string::npos ? path : path.substr(pos + 1);
}

void TreeBuilder::addEntry(Tree& tree, const std::vector<std::string>& directories, size_t depth, const Entry& entry) {
  if (depth == directories.size()) {
    tree.addBlob(Entry(getBasename(entry.getName()), entry.getOid(), entry.getMode()));
    return;
  }
  addEntry(tree.getOrCreateChildTree(directories[depth]), directories, depth + 1, entry);
}
