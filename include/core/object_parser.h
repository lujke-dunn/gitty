#ifndef OBJECT_PARSER_H
#define OBJECT_PARSER_H

#include <cstdint>
#include <string>
#include <vector>

struct TreeEntry {
  int mode;
  std::string name;
  std::string oid;

  bool isTree() const { return mode == 040000; }
  bool isSubmodule() const { return mode == 0160000; }
};

struct Signature {
  std::string name;
  std::string email;
  std::int64_t timestamp;
  std::string timezone;
};

struct CommitData {
  std::string tree;
  std::vector<std::string> parents;
  std::string author;
  std::string committer;
  std::string message;
};

struct TagData {
  std::string object;
  std::string type;
  std::string tag;
  std::string tagger;
  std::string message;
};

std::vector<TreeEntry> parseTree(const std::string& content);
CommitData parseCommit(const std::string& content);
TagData parseTag(const std::string& content);
Signature parseSignature(const std::string& signatureLine);

#endif
