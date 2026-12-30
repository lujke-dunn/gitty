#ifndef DIFF_COMMAND_H
#define DIFF_COMMAND_H

#include "command.h"
#include "core/database.h"
#include "core/diff_output.h"
#include "core/object_parser.h"
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class DiffCommand : public Command {
  public:
    enum class OutputFormat { Patch, Stat, NumStat, ShortStat, NameOnly, NameStatus, Quiet };

    using Side = diff::FileSide;
    using FilePair = diff::FilePair;

  private:
    bool cached = false;
    bool exitCode = false;
    bool detectRenames = true;
    std::optional<ColorWhen> colorWhen;
    OutputFormat format = OutputFormat::Patch;
    diff::DiffOptions diffOptions;
    std::vector<std::string> revisionArgs;
    std::vector<std::string> pathArgs;
    bool sawDashDash = false;

    std::unique_ptr<Database> database;

    std::vector<std::string> pathspecs() const;
    bool matchesPathspec(const std::string& path, const std::vector<std::string>& specs) const;
    void classifyArguments();

    std::map<std::string, TreeEntry> readTree(const std::string& revision) const;
    std::map<std::string, Side> indexSides() const;
    std::optional<Side> worktreeSide(const std::string& path, int indexMode) const;

    std::vector<FilePair> collectPairs();

    std::string readWorktreeContent(const Side& side) const;

  public:
    DiffCommand();
    int execute() override;

    static std::string quotePath(const std::string& path) { return diff::quotePath(path); }
    static std::string renameDisplayName(const std::string& from, const std::string& to) {
      return diff::renameDisplayName(from, to);
    }
};

#endif
