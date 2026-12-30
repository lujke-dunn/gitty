#ifndef CLI_H
#define CLI_H

#include "command.h"
#include <string>
#include <vector>

int runCli(const std::vector<std::string>& arguments);

std::string gittyVersion();
std::string mainUsage();
std::string mainHelp();

int levenshtein(const std::string& first, const std::string& second, int swapCost, int substitutionCost,
                int insertionCost, int deletionCost);
std::vector<std::string> similarCommands(const std::string& unknown);
std::string unknownCommandMessage(const std::string& unknown);

class HelpCommand : public Command {
  private:
    bool all = false;

  public:
    HelpCommand();
    bool requiresRepository() const override { return false; }
    int execute() override;
};

class VersionCommand : public Command {
  public:
    bool requiresRepository() const override { return false; }
    int execute() override;
};

#endif
