#ifndef DIFF_COMMAND_H
#define DIFF_COMMAND_H

#include "command.h"
#include "core/database.h"
#include "core/diff.h"
#include "core/object_parser.h"
#include <map>
#include <memory>
#include <optional>
#include <ostream>
#include <string>
#include <vector>

class DiffCommand : public Command {
  public:
    enum class ColorMode { Auto, Always, Never };
    enum class OutputFormat { Patch, Stat, NumStat, ShortStat, NameOnly, NameStatus, Quiet };

    struct Side {
      bool present = false;
      std::string oid;
      int mode = 0;
      bool fromWorktree = false;
      std::string worktreePath;
    };

    struct FilePair {
      std::string oldPath;
      std::string newPath;
      Side oldSide;
      Side newSide;
      bool renamed = false;
    };

  private:
    struct LoadedPair {
      std::string oldContent;
      std::string newContent;
      bool binary = false;
      std::vector<std::string> oldLines;
      std::vector<std::string> newLines;
      std::vector<diff::Change> changes;
      std::size_t added = 0;
      std::size_t deleted = 0;
    };

    bool cached = false;
    bool exitCode = false;
    bool detectRenames = true;
    ColorMode colorMode = ColorMode::Auto;
    OutputFormat format = OutputFormat::Patch;
    diff::DiffOptions diffOptions;
    std::vector<std::string> revisionArgs;
    std::vector<std::string> pathArgs;
    bool sawDashDash = false;

    std::unique_ptr<Database> database;
    bool useColor = false;

    std::vector<std::string> pathspecs() const;
    bool matchesPathspec(const std::string& path, const std::vector<std::string>& specs) const;
    void classifyArguments();

    std::map<std::string, TreeEntry> readTree(const std::string& revision) const;
    std::map<std::string, Side> treeSides(const std::map<std::string, TreeEntry>& tree) const;
    std::map<std::string, Side> indexSides() const;
    std::optional<Side> worktreeSide(const std::string& path, int indexMode) const;

    std::vector<FilePair> collectPairs();
    std::vector<FilePair> pairUp(const std::map<std::string, Side>& oldSides,
                                 const std::map<std::string, Side>& newSides) const;
    void findExactRenames(std::vector<FilePair>& pairs) const;

    std::string readContent(const Side& side) const;
    LoadedPair load(const FilePair& pair) const;
    std::string abbreviate(const std::string& oid) const;
    std::string color(const char* code) const;

    void writePatch(std::ostream& out, const FilePair& pair) const;
    void writeHunks(std::ostream& out, const LoadedPair& loaded) const;
    void writeAddedLine(std::ostream& out, const std::string& line) const;
    void writeStat(std::ostream& out, const std::vector<FilePair>& pairs, bool withGraph) const;
    void writeNumStat(std::ostream& out, const std::vector<FilePair>& pairs) const;
    void writeNames(std::ostream& out, const std::vector<FilePair>& pairs, bool withStatus) const;

    bool resolveColor() const;
    std::string pagerCommand() const;

  public:
    DiffCommand();
    void parseArgs(int argc, char* argv[]) override;
    int execute() override;

    static std::string quotePath(const std::string& path);
    static std::string renameDisplayName(const std::string& from, const std::string& to);
};

#endif
