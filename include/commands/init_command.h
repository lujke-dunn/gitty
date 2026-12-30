#ifndef INIT_COMMAND_H
#define INIT_COMMAND_H

#include "command.h"
#include <optional>
#include <string>

class InitCommand : public Command {
  private:
    std::optional<std::string> defaultDirectory;
    bool quiet = false;
    bool bare = false;
    std::string initialBranch;

    std::string resolveInitialBranch(const fs::path& gitDir, bool& fromDefault) const;

  public:
    InitCommand();
    explicit InitCommand(const std::string& path);

    bool requiresRepository() const override { return false; }
    int execute() override;
};

#endif
