#ifndef DIFF_OUTPUT_H
#define DIFF_OUTPUT_H

#include "core/database.h"
#include "core/diff.h"
#include "core/object_parser.h"
#include "core/tree_reader.h"
#include <functional>
#include <map>
#include <ostream>
#include <string>
#include <vector>

namespace diff {

struct FileSide {
  bool present = false;
  std::string oid;
  int mode = 0;
  bool fromWorktree = false;
  std::string worktreePath;
};

struct FilePair {
  std::string oldPath;
  std::string newPath;
  FileSide oldSide;
  FileSide newSide;
  bool renamed = false;
};

using SideMap = std::map<std::string, FileSide>;

SideMap sidesFromTree(const std::map<std::string, TreeEntry>& tree);
std::vector<FilePair> pairUp(const SideMap& oldSides, const SideMap& newSides);
void detectExactRenames(std::vector<FilePair>& pairs);
void sortPairs(std::vector<FilePair>& pairs);
std::vector<FilePair> diffTrees(const Database& database, const std::string& oldTree, const std::string& newTree,
                                bool detectRenames = true);
std::vector<FilePair> filterPairs(const std::vector<FilePair>& pairs, const std::vector<std::string>& pathspecs);

std::string quotePath(const std::string& path);
std::string renameDisplayName(const std::string& from, const std::string& to);

struct OutputOptions {
  DiffOptions diff;
  bool color = false;
  int statWidth = 0;
};

class Writer {
  public:
    using WorktreeReader = std::function<std::string(const FileSide&)>;

    Writer(const Database& database, OutputOptions options, WorktreeReader worktreeReader = nullptr);

    void writePatch(std::ostream& out, const FilePair& pair) const;
    void writeStat(std::ostream& out, const std::vector<FilePair>& pairs, bool withGraph) const;
    void writeNumStat(std::ostream& out, const std::vector<FilePair>& pairs) const;
    void writeNames(std::ostream& out, const std::vector<FilePair>& pairs, bool withStatus) const;
    void writeSummary(std::ostream& out, const std::vector<FilePair>& pairs) const;

  private:
    struct LoadedPair {
      std::string oldContent;
      std::string newContent;
      bool binary = false;
      std::vector<std::string> oldLines;
      std::vector<std::string> newLines;
      std::vector<Change> changes;
      std::size_t added = 0;
      std::size_t deleted = 0;
    };

    const Database& database;
    OutputOptions options;
    WorktreeReader worktreeReader;

    std::string readContent(const FileSide& side) const;
    LoadedPair load(const FilePair& pair) const;
    std::string abbreviate(const std::string& oid) const;
    std::string color(const char* code) const;
    void writeHunks(std::ostream& out, const LoadedPair& loaded) const;
    void writeAddedLine(std::ostream& out, const std::string& line) const;
};

}

#endif
