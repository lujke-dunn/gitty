#ifndef TREE_READER_H
#define TREE_READER_H

#include "core/database.h"
#include "core/object_parser.h"
#include <map>
#include <string>

std::map<std::string, TreeEntry> flattenTree(const Database& database, const std::string& treeOid);
std::map<std::string, TreeEntry> flattenCommitTree(const Database& database, const std::string& commitOid);

#endif
