#ifndef A_GIT_CLONE_LOG_COMMAND_H
#define A_GIT_CLONE_LOG_COMMAND_H

#include "command.h"
#include "core/date.h"
#include "core/output.h"
#include "core/pretty.h"
#include "core/rev_walk.h"
#include <optional>
#include <string>
#include <vector>

class LogCommand : public Command {
  private:
    std::vector<std::string> arguments;

    RevWalkOptions walkOptions;
    std::vector<std::string> revisionArguments;
    std::vector<std::string> pathArguments;
    bool sawDoubleDash = false;
    bool all = false;
    bool graph = false;
    bool noPager = false;
    std::optional<std::string> prettySpec;
    bool oneline = false;
    std::optional<bool> abbrevCommit;
    std::optional<std::string> dateSpec;
    std::optional<std::string> decorateSpec;
    std::optional<ColorWhen> colorWhen;
    std::optional<std::string> sinceSpec;
    std::optional<std::string> untilSpec;

    void parseOption(const std::string& argument, size_t& index);
    std::string requireValue(const std::string& name, const std::string& argument, size_t& index);
    void resolveRevisionsAndPaths(const RevisionResolver& resolver, const Database& database);
    std::optional<bool> decorationMode(bool& fullNames) const;

  public:
    LogCommand();
    void parseArgs(int argc, char* argv[]) override;
    int execute() override;
};

#endif
