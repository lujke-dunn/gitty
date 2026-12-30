#ifndef A_GIT_CLONE_LOG_COMMAND_H
#define A_GIT_CLONE_LOG_COMMAND_H

#include "command.h"
#include "core/date.h"
#include "core/diff.h"
#include "core/output.h"
#include "core/pretty.h"
#include "core/rev_walk.h"
#include <functional>
#include <optional>
#include <string>
#include <vector>

class LogCommand : public Command {
  private:
    RevWalkOptions walkOptions;
    std::vector<std::string> revisionArguments;
    std::vector<std::string> pathArguments;
    bool sawDoubleDash = false;
    bool all = false;
    bool graph = false;
    std::optional<std::string> prettySpec;
    bool oneline = false;
    std::optional<bool> abbrevCommit;
    std::optional<std::string> dateSpec;
    std::optional<std::string> decorateSpec;
    std::optional<ColorWhen> colorWhen;
    std::optional<std::string> sinceSpec;
    std::optional<std::string> untilSpec;
    bool showPatch = false;
    bool showStat = false;
    bool showShortStat = false;
    bool showNumStat = false;
    bool showNameOnly = false;
    bool showNameStatus = false;
    diff::DiffOptions diffOptions;

    void addFlag(const std::string& shortFlag, const std::string& longFlag, const std::string& help,
                 std::function<void()> enable, std::function<void()> disable = nullptr);
    void addValue(const std::string& shortFlag, const std::string& longFlag, const std::string& help,
                  std::function<void(const std::string&)> handler, const std::string& valueName);
    void resolveRevisionsAndPaths(const RevisionResolver& resolver, const Database& database);
    std::optional<bool> decorationMode(bool& fullNames) const;
    bool diffRequested() const;
    std::string commitDiff(const Database& database, const CommitData& commit, bool color) const;

  public:
    LogCommand();
    int execute() override;

  protected:
    bool unknownOptionIsFatal() const override { return true; }
};

#endif
